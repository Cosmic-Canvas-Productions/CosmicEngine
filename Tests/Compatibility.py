"""Protocol and preservation checks using a trusted Studio package and fresh private projects."""
import argparse
from contextlib import nullcontext
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import uuid


def require(value, message):
    if not value:
        raise AssertionError(message)


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, value):
    path.write_text(json.dumps(value), encoding="utf-8")


def inventory(root):
    result = {}
    for item in root.rglob("*"):
        with item.open("rb") if item.is_file() else nullcontext() as src:
            result[item.relative_to(root).as_posix()] = (
                item.stat().st_mtime_ns, hashlib.file_digest(src, "sha256").hexdigest() if src else None)
    return result


def cli(kit):
    return kit/"bin/Cosmic.Tools/release/Cosmic.Tools.dll"


def run(arguments, expected=0, log=None, *, env=None):
    command = [str(arg) for arg in arguments]
    p = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True, timeout=300, env=env,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if log:
        log.write_bytes(p.stdout + p.stderr)
    require(p.returncode == expected, f"{command} returned {p.returncode}\n{(p.stdout+p.stderr)[-2000:]!r}")
    return p.stdout


def query(tool, *args, status=None, error=False):
    data = json.loads(run(["dotnet", tool, *args], 2 if error else 0))
    require(data["protocol"] == 1 and (status is None or data["status"] == status),
            f"Unexpected response for {args}, {str(data)[:320]}")
    return data


def check_pins(tool, kit, work, options):
    info = query(tool, "--engine-info", status="verified")["installation"]
    profile = info["engine"]
    require(profile["hubProtocol"] == 1 and "launch-status" in profile["capabilities"], "Missing Hub support")
    descriptor = read(kit/"CosmicStudio.json")
    require(info["contentId"] == descriptor["contentId"], "Inconsistent kit identity")
    files = {item["path"] for item in descriptor["files"]}
    studio = "bin/Cosmic.Studio/release/"
    require("studio-avalonia" in profile["capabilities"] and
            {path for path in files if path.lower().endswith(("/cosmic.studio.exe", "/cosmic.studio.dll"))}
            == {studio+"Cosmic.Studio.exe", studio+"Cosmic.Studio.dll"} and
            all(studio+item in files for item in ("Avalonia.Controls.dll", "Avalonia.Win32.dll", "CosmicGuard.dll")) and
            not any(path.startswith("bin/Cosmic.Orbit/") or path.endswith("ICSharpCode.AvalonEdit.dll") for path in files),
            "Expected one Avalonia editor")
    runtime = read(kit/studio/"Cosmic.Studio.runtimeconfig.json")["runtimeOptions"]
    require(runtime["framework"]["name"] == "Microsoft.NETCore.App" and "frameworks" not in runtime,
            "Unexpected editor runtime dependency")
    for archive in options.archive:
        old = query(tool, "--engine-info", "--kit", archive, status="archived")["installation"]
        print("Verified archived", old["label"], old["files"], old["contentId"], flush=True)
    for template in info["templates"]:
        game = work/("Generated & Ω " + template["id"])
        run(["dotnet", tool, "--create-project", game, "--name", "Test & Ω", "--template", template["id"]])
        before = inventory(game)
        inspection = query(tool, "--inspect-project", game/"Game.cosmicproject", status="versioned")["project"]
        pin = inspection["version"]
        require(pin["policy"] == "same-engine" and pin["projectId"] == read(game/"Game.cosmicproject")["id"]
                and pin["preferredEngine"]["engineId"] == info["engineId"]
                and pin["createdWith"] == pin["preferredEngine"]
                and pin["preferredEngine"]["contentId"] == info["contentId"], "Incorrect creation pin")
        exact = query(tool, "--check-compatibility", game, "--kit", kit, "--operation", "mcp", status="exact")
        require(exact["result"]["canOpen"] and inventory(game) == before, "Discovery modified a project")
        print("Pinned", template["id"], inspection["content"], flush=True)

    source = work/"Generated & Ω desk-fan"
    game = work/"Metadata"
    shutil.copytree(source, game)
    pin_path = game/"Game.cosmicversion"
    pin = read(pin_path)

    def rejected(path, payload, expected="review-required"):
        original = path.read_bytes()
        try:
            path.write_bytes(payload)
            query(tool, "--inspect-project", game, error=True, status=expected)
        finally:
            path.write_bytes(original)

    for patch in ({"projectId": str(uuid.uuid4())}, {"cosmicVersion": 2}, {"policy": "latest"},
                  {"preferredEngine": None}, {"unexpected": True},
                  {"preferredEngine": dict(pin["preferredEngine"], version="1.0.0-01")}):
        rejected(pin_path, json.dumps(pin | patch).encode())
    rejected(pin_path, b'{"cosmicVersion":1,' + pin_path.read_bytes()[1:])
    rejected(pin_path, b" " * 16385)
    manifest = game/"Game.cosmicproject"
    rejected(manifest, json.dumps(read(manifest) | {"cosmicProject": 2}).encode(), "unsupported")
    rejected(manifest, json.dumps(read(manifest) | {"engine": "future"}).encode())
    rejected(game/"Assets/Game.scene.json", b'{"cosmicScene":99}', "unsupported")
    query(tool, "--inspect-project", work/"Missing"/"Game.cosmicproject", error=True, status="missing-dependency")
    req = pin["requirements"]
    for change, expected in (({"optional": ["future-feature"]}, "exact"),
                             ({"required": req["required"] + ["future-feature"]}, "unsupported"),
                             ({"sceneFormat": 99}, "unsupported"), ({"apiHash": "F"*64}, "review-required")):
        write(pin_path, pin | {"requirements": req | change})
        result = query(tool, "--check-compatibility", game, "--kit", kit, status=expected)["result"]
        require(result["canOpen"] == (expected == "exact"), "Incorrect capability decision")
        if "optional" in change:
            require(result["optionalMissing"] == ["future-feature"], "Lost optional capability")
    for policy in ("pinned", "compatible-patches"):
        write(pin_path, pin | {"preferredEngine": dict(pin["preferredEngine"], contentId="0"*64), "policy": policy})
        query(tool, "--check-compatibility", game, "--kit", kit, status="migration-required")
        run(["dotnet", tool, "--export-project", game, "--destination", work/"Wrong pin"], expected=1)
        require(not (work/"Wrong pin").exists(), "Export ignored a different pin")
    if options.development:
        query(options.development, "--check-compatibility", game, "--development", status="review-required")
        write(pin_path, pin | {"policy": "development"})
        query(options.development, "--check-compatibility", game, "--development", status="compatible")
    print("Metadata, pin enforcement, operation selection and malformed inputs passed", flush=True)
    return source, info


def check_previous_pin(tool, kit, work, previous, *, dual=False):
    """Exercise exact pins even when the previous and current kits share an API."""
    if dual:
        prior = query(tool, "--engine-info", "--kit", previous, status="verified")["installation"]
        require("studio-avalonia" not in prior["engine"]["capabilities"] and
                (previous/"bin/Cosmic.Orbit/release/Cosmic.Studio.exe").is_file(), "Expected an earlier dual editor kit")
    earlier = cli(previous)
    source = work / "Original pin Ω"
    dest = work / "Migrated pin Ω"
    run(["dotnet", earlier, "--create-project", source, "--name", "Pin check", "--template", "desk-fan"])
    # Newly created projects may permit packaging-only changes. Exercise
    # the user's explicit exact-build choice independent of that default.
    pin_path = source/"Game.cosmicversion"
    pin = read(pin_path)
    if pin["policy"] != "pinned":
        write(pin_path, pin | {"policy": "pinned"})
    before = inventory(source)
    original = read(source / "Game.cosmicversion")
    old = original["preferredEngine"]
    new = query(tool, "--engine-info", status="verified")["installation"]
    require(old["version"] == new["engine"]["version"] and old["contentId"] != new["contentId"],
            "Expected two different kits with the same display label")
    query(earlier, "--check-compatibility", source, "--kit", previous, status="exact")
    for operation in ("edit", "play", "export", "record", "mcp"):
        decision = query(tool, "--check-compatibility", source, "--kit", kit, "--operation", operation,
                         status="migration-required")["result"]
        require(not decision["canOpen"] and decision["mayUpgrade"], "A matching label bypassed an exact pin")
    args = [source, "--kit", kit, "--destination", dest]
    review = query(tool, "--plan-upgrade", *args, status="planned")
    plan = review["plan"]
    require(plan["projectId"] == original["projectId"] and plan["contentId"] == new["contentId"] and
            plan["oldApi"] == original["requirements"]["apiHash"] and (plan["oldApi"] == plan["newApi"]) == dual and
            not dest.exists() and inventory(source) == before, "Incorrect copy plan or altered original")
    write(work / "PinReview.json", review)
    receipt = query(tool, "--upgrade-copy", *args, "--confirm", review["planId"],
                    "--trust-project", status="published")["result"]
    migrated = read(dest / "Game.cosmicversion")
    require(read(Path(receipt["evidence"]) / "Validated.json") == receipt and
            receipt["planId"] == review["planId"] and receipt["contentId"] == new["contentId"] and
            migrated["preferredEngine"]["contentId"] == new["contentId"] and migrated["policy"] == "pinned" and
            migrated["requirements"]["apiHash"] == plan["newApi"] and
            migrated["createdWith"] == original["createdWith"] == old and
            migrated["projectId"] == receipt["projectId"] == original["projectId"], "Broken pin lineage")
    query(tool, "--check-compatibility", dest, "--kit", kit, status="exact")
    query(earlier, "--check-compatibility", source, "--kit", previous, status="exact")
    # An external launcher knows only the public protocol and the two
    # installations. It must choose by content after a reviewed migration.
    for project, preferred in ((source, previous), (dest, kit)):
        for installs in ((kit, previous), (previous, kit)):
            eligible = []
            for candidate in installs:
                decision = query(tool, "--check-compatibility", project, "--kit", candidate, "--operation", "edit")
                if decision["status"] == "exact" and decision["result"]["canOpen"]:
                    eligible.append(candidate)
            require(eligible == [preferred], f"Wrong installed editor for {project}: {eligible}")
    require(inventory(source) == before, "Migrating a separate copy changed the pinned original")
    print("Verified same-label migration", old["version"], old["contentId"], new["contentId"], flush=True)


def check_library(tool, kit, work):
    # Reproduce valid input accepted by the native importer. Stay on private
    # copies while testing metadata-only discovery of malformed dependencies.
    source = work/"Relative source"
    source.mkdir()
    model = source/"Wing.gltf"
    (source/"Wing.bin").write_bytes(struct.pack("<9f", 0, 0, 0, 2, 0, 0, 0, 1, 0))
    gltf = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0}], "materials": [{"name": "Lacquer"}],
        "meshes": [{"name": "Wing", "primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
        "buffers": [{"uri": "./Wing.bin", "byteLength": 36}],
        "bufferViews": [{"buffer": 0, "byteLength": 36}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                       "type": "VEC3", "min": [0, 0, 0], "max": [2, 1, 0]}],
    }
    write(model, gltf)
    game = work/"Relative model Ω"
    run(["dotnet", tool, "--create-project", game, "--name", "Relative & Ω",
         "--source", model, "--size", 32, "--density", 1])
    before = inventory(game)
    inspection = query(tool, "--inspect-project", game, status="versioned")["project"]
    require(inspection["content"] == "library", "Unrecognized imported project")
    query(tool, "--check-compatibility", game, "--kit", kit, status="exact")
    require(before == inventory(game), "Discovery changed the imported game")
    model = game/"Assets/Source/Wing.gltf"

    def check(uri, status):
        gltf["buffers"][0]["uri"] = uri
        if model.suffix == ".glb":
            chunk = json.dumps(gltf).encode("utf-8")
            chunk += b" " * (-len(chunk) % 4)
            model.write_bytes(struct.pack("<4sIIII", b"glTF", 2, 20+len(chunk), len(chunk), 0x4e4f534a) + chunk)
        else:
            write(model, gltf)
        query(tool, "--inspect-project", game, status=status, error=status != "versioned")

    for uri in ("%2e/Wing.bin", "././Wing.bin", "Wing%2Ebin"):
        check(uri, "versioned")
    for uri in ("../Wing.bin", "%2e%2e/Wing.bin", ".%2fWing.bin", "%5cWing.bin",
                "%xx.bin", "%00", "%FF", "C:/bad", "NUL.bin", "https://example.invalid/a", "x?y", "x#y"):
        check(uri, "review-required")
    check("./absent.bin", "missing-dependency")
    check("./Wing.bin", "versioned")
    library = game/"Assets/Game.library.json"
    recipe = read(library)
    recipe["sources"][0]["file"] = "Source/Wing.glb"
    write(library, recipe)
    model = model.with_suffix(".glb")
    check("./Wing.bin", "versioned")
    check("missing.bin", "missing-dependency")
    check("./Wing.bin", "versioned")
    model.write_bytes(model.read_bytes()[:-1])
    query(tool, "--inspect-project", game, error=True, status="review-required")
    check("./Wing.bin", "versioned")
    recipe["sources"][0]["model"]["project"] = uuid.uuid4().hex
    write(library, recipe)
    query(tool, "--inspect-project", game, error=True, status="review-required")
    print("Imported library, relative glTF and GLB dependencies and unsafe paths passed", flush=True)


def compare_plan(development, kit, work, source, destination, reviewed):
    """Compare the development CLI with the reviewed target without running game code."""
    before = inventory(source)
    review = query(development, "--plan-upgrade", source, "--kit", kit, "--destination", destination,
                   status="planned")
    require(review == reviewed, "Loose and installed planners disagreed on the same inputs")
    original = query(development, "--inspect-project", source, status="legacy")["project"]
    plan = reviewed["plan"]
    require(original["id"] == plan["projectId"] and original["apiHash"] == plan["oldApi"],
            "A reviewed upgrade lost the project or API identity")
    # Work only on fresh fixtures. These malformed files must never reach
    # compilation, migration or the caller's original project.
    cases = (
        ("future", "Assets/Game.scene.json", b'{"cosmicScene":99}', "unsupported"),
        ("duplicate", "Assets/Game.scene.json", b'{"cosmicScene":1,"cosmicScene":2}', "review-required"),
        ("missing", "Assets/Game.scene.json", None, "missing-dependency"),
        ("level", "Assets/Levels/7.scene.json", b'{"cosmicScene":99}', "unsupported"),
    )
    for label, relative, replacement, status in cases:
        fixture = work / ("Rejected " + label)
        shutil.copytree(source, fixture, ignore=None if replacement is not None else
                        lambda folder, names: [Path(relative).name] if Path(folder) == source / Path(relative).parent else [])
        if replacement is not None:
            (fixture / relative).write_bytes(replacement)
        state = inventory(fixture)
        query(development, "--inspect-project", fixture, status=status, error=True)
        query(development, "--plan-upgrade", fixture, "--kit", kit, "--destination", destination,
              status=status, error=True)
        require(not destination.exists() and inventory(fixture) == state, "Rejected upgrade touched project data")
    require(inventory(source) == before and not destination.exists(), "Plan verification changed the source")
    print("Both planners agreed. Rejected future, duplicate, missing and unsupported level files", flush=True)


def upgrade(tool, kit, work, source, options):
    legacy = work/"Legacy Ω"
    if options.trusted_224:
        archive = options.trusted_224
        verified = query(tool, "--engine-info", "--kit", archive, status="archived")["installation"]
        require(verified["label"] == "224", "Supply the original trusted 224 installation")
        run(["dotnet", cli(archive), "--create-project", legacy, "--name", "Legacy Ω", "--template", "desk-fan"])
    else:
        shutil.copytree(source, legacy, ignore=shutil.ignore_patterns("Game.cosmicversion"))
    require(not (legacy/"Game.cosmicversion").exists(), "Expected an unpinned project")
    legacy_id = read(legacy/"Game.cosmicproject")["id"]
    if options.trusted_224:
        query(tool, "--check-compatibility", legacy, "--kit", archive, status="compatible")
        query(tool, "--check-compatibility", legacy, "--kit", archive, "--operation", "record", status="unsupported")
    for folder in ("UserData", "Builds", "Scenes/.cosmic-recovery"):
        (legacy/folder).mkdir(exist_ok=True)
        (legacy/folder/"Preserve").write_bytes(b"untouched")
    (legacy/"Prefabs").mkdir(exist_ok=True)
    (legacy/"Assets/Levels").mkdir(exist_ok=True)
    write(legacy/"Assets/Game.levels.json", {"cosmicLevels": 1, "levels": [{"id": 7, "name": "Second"}]})
    shutil.copyfile(legacy/"Assets/Game.scene.json", legacy/"Assets/Levels/7.scene.json")
    prefab = {"cosmicPrefab": 1, "project": uuid.UUID(legacy_id).hex, "id": uuid.uuid4().hex,
              "name": "Fixture", "inputs": [], "objects": [{"id": "1", "parent": "0", "name": "Fixture",
              "local": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]}]}
    write(legacy/"Prefabs/Fixture.cosmicprefab", prefab)
    extra = legacy/"Custom & Ω.txt"
    extra.write_bytes(b"unchanged")
    before = inventory(legacy)
    inspected = query(tool, "--inspect-project", legacy, status="legacy")["project"]
    require(inspected["levels"] == inspected["prefabs"] == 1, "Missed a level or prefab")
    dest = work/"Reviewed copy & Ω"
    for blocked in (legacy, legacy/"Child", kit/"Child", source):
        query(tool, "--plan-upgrade", legacy, "--kit", kit, "--destination", blocked, error=True)
    args = [legacy, "--kit", kit, "--destination", dest]
    review = query(tool, "--plan-upgrade", *args, status="planned")
    write(work/"Review.json", review)
    if options.development:
        compare_plan(options.development, kit, work, legacy, dest, review)
    confirm = ["--confirm", review["planId"]]
    require(not dest.exists() and inventory(legacy) == before, "Planning touched source or destination")
    query(tool, "--upgrade-copy", *args, *confirm, error=True)
    query(tool, "--upgrade-copy", *args, "--confirm", "0"*64, "--trust-project", error=True)
    stat = extra.stat()
    extra.write_bytes(b"CHANGED!!")
    os.utime(extra, ns=(stat.st_atime_ns, stat.st_mtime_ns))
    reject = query(tool, "--upgrade-copy", *args, *confirm, "--trust-project", error=True)
    require("Stale" in reject["message"] and not dest.exists(), "Accepted a same-size timestamp-preserving edit")
    extra.write_bytes(b"unchanged")
    os.utime(extra, ns=(stat.st_atime_ns, stat.st_mtime_ns))
    require(before == inventory(legacy), "Fixture restoration changed source")
    receipt = query(tool, "--upgrade-copy", *args, *confirm, "--trust-project", status="published")["result"]
    evidence = Path(receipt["evidence"])
    require(before == inventory(legacy) and receipt["projectId"] == legacy_id and
            receipt["planId"] == review["planId"] and read(evidence/"Validated.json") == receipt,
            "Upgrade changed the source, project identity or plan")
    require(receipt["prefabs"] == receipt["levels"] == 1, "Upgrade lost project data")
    require((dest/extra.name).read_bytes() == extra.read_bytes(), "Lost a custom file")
    for retained in review["plan"]["retainedAtSource"]:
        require(not (dest/retained).exists(), "Copied private machine state")
    query(tool, "--check-compatibility", dest, "--kit", kit, status="exact")
    query(tool, "--upgrade-copy", *args, *confirm, "--trust-project", error=True)
    run([evidence/"Validation/Play.exe", "--no-checkpoints", "--verify", "--frames", 20,
         "--size", "480x270", "--raster", "--validation", "--pipeline-cache", work/"Player cache"],
        log=work/"Player.log")
    print("Validated and played upgrade", legacy_id, review["planId"], flush=True)

    broken = work/"Broken scripts"
    shutil.copytree(legacy, broken)
    (broken/"Scripts/Broken.cs").write_text("#error Check deliberate script repair\n", encoding="utf-8")
    rejected = work/"Do not publish"
    bad_args = [broken, "--kit", kit, "--destination", rejected]
    bad_plan = query(tool, "--plan-upgrade", *bad_args, status="planned")
    original = inventory(broken)
    failure = query(tool, "--upgrade-copy", *bad_args, "--confirm", bad_plan["planId"], "--trust-project", error=True)
    attempts = list(work.glob(".cosmic-upgrade-*/Failure.json"))
    require(not rejected.exists() and len(attempts) == 1 and inventory(broken) == original and
            "repair" in str(failure).lower(), f"Missing failure record or altered project {failure}")
    print("Failed validation preserved source and private evidence", flush=True)
    return dest, broken


def launch(kit, work, dest, broken, info):
    studio = kit/"bin/Cosmic.Studio/release/Cosmic.Studio.dll"
    for state, project in (("ready", dest), ("repair", broken), ("failed", dest)):
        request = str(uuid.uuid4())
        path = work/(state + ".jsonl")
        args = ["dotnet", studio, "--project", project/"Game.cosmicproject", "--check", work/state,
                "--cache", work/"Studio cache", "--raster", "--validation",
                "--launch-id", request, "--launch-status", path]
        if state != "failed":
            args.append("--trust-project")
        run(args, int(state == "failed"), work/(state + ".log"))
        events = [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines()]
        expected = ["starting", "failed"] if state == "failed" else ["starting", "opening", state]
        require([event["state"] for event in events] == expected, f"Unexpected launch outcome {events}")
        for seq, event in enumerate(events, 1):
            require(event["protocol"] == 1 and event["launchId"] == request and event["pid"] == events[0]["pid"]
                    and event["sequence"] == seq, "Mixed launch identities")
        if state != "failed":
            require(events[-1]["projectId"] == read(project/"Game.cosmicproject")["id"]
                    and events[-1]["contentId"] == info["contentId"] and (work/state/"Studio.png").is_file(),
                    "Incomplete startup evidence")
        require(events[-1]["code"] == {"ready": None, "repair": "scripts", "failed": "arguments"}[state],
                f"Wrong result code {events}")
        saved = path.read_bytes()
        run(args, expected=1)
        require(path.read_bytes() == saved, "A second request overwrote existing startup feedback")
    for path in (dest/"internal.jsonl", kit/"internal.jsonl", work/"wrong.txt"):
        run(["dotnet", studio, "--project", dest, "--launch-id", str(uuid.uuid4()), "--launch-status", path], 1)
        require(not path.exists(), "Invalid launch status location accepted")
    print("Launch correlation, first frame, repair, declined trust and collisions passed", flush=True)


def check_recovery(tool, kit, work, game, info):
    """An external caller must wait for a presented frame before recording success."""
    studio = kit/"bin/Cosmic.Studio/release/Cosmic.Studio.dll"
    project = read(game/"Game.cosmicproject")["id"]
    old_feedback = None
    for attempt in ("Unavailable graphics", "Retry"):
        failed = old_feedback is None
        launch_id = str(uuid.uuid4())
        path = work/(attempt+".jsonl")
        args = ["dotnet", studio, "--project", game, "--trust-project", "--raster",
                "--launch-id", launch_id, "--launch-status", path,
                "--check", work/attempt, "--cache", work/"Independent launch cache"]
        # Limit the missing Vulkan device to one child process. The retry
        # gets the host's unmodified graphics environment.
        env = None
        if failed:
            absent = str(work/"No such graphics driver.json")
            env = dict(os.environ, VK_DRIVER_FILES=absent, VK_ICD_FILENAMES=absent)
        run(args, int(failed), work/(attempt+".log"), env=env)
        rows = [json.loads(row) for row in path.read_text(encoding="utf-8").splitlines()]
        expected = "failed" if failed else "ready"
        require([row["state"] for row in rows] == ["starting", "opening", expected] and
                rows[-1]["projectId"] == project and rows[-1]["contentId"] == info["contentId"] and
                all(row["launchId"] == launch_id and row["sequence"] == i and row["pid"] == rows[0]["pid"]
                    for i, row in enumerate(rows, 1)), f"Invalid first-frame evidence {rows}")
        if failed:
            require(rows[-1]["code"] == "graphics" and not (work/attempt/"Studio.png").exists(),
                    f"Did not catch the graphics failure {rows}")
            old_feedback = path, path.read_bytes()
        else:
            require(old_feedback[0].read_bytes() == old_feedback[1] and (work/attempt/"Studio.png").is_file(),
                    "Retry lost the original diagnostic or did not render a frame")
            query(tool, "--check-compatibility", game, "--kit", kit, status="exact")
    print("Recovered on the next launch after a failed first frame", flush=True)


def check_patches(tool, metadata, descriptor, work):
    # Reuse the private damage-test copy. This exercises the selection
    # policy as data only. No code ever runs from a simulated release.
    game = work/"Patch project"
    shutil.copytree(work/"Generated & Ω desk-fan", game)
    pin_file = game/"Game.cosmicversion"
    pin = read(pin_file)
    base_id = pin["preferredEngine"]["contentId"]
    engine = read(metadata)
    kit = read(descriptor)
    entry, = [item for item in kit["files"] if item["path"] == "bin/Cosmic.Engine.json"]

    def evaluate(current, candidate, status, *, policy="compatible-patches", validated=True, channel="stable"):
        write(pin_file, pin | {"preferredEngine": {"contentId": base_id, "version": current}, "policy": policy})
        profile = engine | {"version": candidate, "channel": channel,
                            "validatedPatchBases": [base_id] if validated else []}
        write(metadata, profile)
        data = metadata.read_bytes()
        entry.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest().upper())
        lines = "".join(f'{item["sha256"]}  {item["path"]}\n' for item in kit["files"])
        kit["contentId"] = hashlib.sha256(lines.encode()).hexdigest().upper()
        write(descriptor, kit)
        result = query(tool, "--check-compatibility", game, "--kit", descriptor.parent, status=status)["result"]
        require(result["canOpen"] == (status == "compatible"), f"Wrong patch decision for {current}, {candidate}")

    evaluate("1.2.3", "1.2.4", "compatible")
    evaluate("1.2.3", "1.2.4", "migration-required", policy="pinned")
    evaluate("1.2.3", "1.2.4", "migration-required", validated=False)
    evaluate("1.2.3", "1.2.4-beta.1", "migration-required", channel="beta")
    for previous, candidate in (("0.2.3", "0.2.4"), ("1.2.3", "1.2.2"), ("1.2.3", "1.2.3"),
                                ("1.2.3", "1.3.0"), ("1.2.3", "2.2.4"), ("1.2.3-rc.2", "1.2.4")):
        evaluate(previous, candidate, "migration-required")
    evaluate("1.2.3+windows.8", "1.2.4+windows.10", "compatible")
    evaluate("1.2.9", "1.2.10", "compatible")
    evaluate("1.2.10", "1.2.9", "migration-required")
    evaluate("1.2.10+old-build", "1.2.10+new-build", "migration-required")
    print("Explicit patch opt-in, stable version ordering and validation history passed", flush=True)


def damaged(tool, kit, work):
    # No execution from this intentionally incomplete installation.
    probe = work/"Damaged kit"
    probe.mkdir()
    for name in ("Project.ps1", "ExportGame.ps1", "NewGame.ps1", "OpenStudio.cmd", "CosmicStudio.json"):
        shutil.copyfile(kit/name, probe/name)
    shutil.copytree(kit/"bin", probe/"bin")
    if "checked-distribution" in read(kit/"bin/Cosmic.Engine.json")["capabilities"]:
        shutil.copyfile(kit/"ImportAudio.ps1", probe/"ImportAudio.ps1")
        shutil.copytree(kit/"licenses", probe/"licenses")
        notice = probe/"licenses/ufbx.txt"
        before = notice.read_bytes()
        notice.write_bytes(b"edited")
        query(tool, "--engine-info", "--kit", probe, error=True, status="invalid")
        notice.write_bytes(before)
    query(tool, "--engine-info", "--kit", probe, status="verified")
    descriptor = probe/"CosmicStudio.json"
    original = descriptor.read_bytes()
    descriptor.write_bytes(b'{"cosmicStudio":1,"cosmicStudio":2}')
    query(tool, "--engine-info", "--kit", probe, error=True, status="invalid")
    descriptor.write_bytes(original)
    metadata = probe/"bin/Cosmic.Engine.json"
    data = metadata.read_bytes()
    metadata.write_bytes(data.replace(b"development", b"Development", 1))
    query(tool, "--engine-info", "--kit", probe, error=True, status="invalid")
    metadata.write_bytes(data)
    check_patches(tool, metadata, descriptor, work)
    metadata.write_bytes(data)
    descriptor.write_bytes(original)
    # Recompute the catalog for malformed layouts. The product requirements
    # should reject these even when every individual digest is correct.
    def recatalog(items):
        files = sorted(items, key=lambda item: item["path"])
        lines = "".join(f'{item["sha256"]}  {item["path"]}\n' for item in files)
        write(descriptor, json.loads(original) | {"files": files,
              "contentId": hashlib.sha256(lines.encode()).hexdigest().upper()})
        query(tool, "--engine-info", "--kit", probe, error=True, status="invalid")

    files = read(descriptor)["files"]
    missing = "bin/Cosmic.Studio/release/CosmicGuard.dll"
    held = probe/"Held.dll"
    (probe/missing).rename(held)
    try:
        recatalog(item for item in files if item["path"] != missing)
    finally:
        held.rename(probe/missing)
    host, = (item for item in files if item["path"].endswith("/Cosmic.Studio.exe"))
    extra = "bin/Cosmic.Orbit/release/Cosmic.Studio.exe"
    (probe/extra).parent.mkdir(parents=True)
    shutil.copyfile(probe/host["path"], probe/extra)
    try:
        recatalog(files + [host | {"path": extra}])
    finally:
        (probe/extra).unlink()
        descriptor.write_bytes(original)
    query(tool, "--engine-info", "--kit", probe, status="verified")
    (probe/"bin/Unexpected.txt").write_bytes(b"unexpected")
    query(tool, "--engine-info", "--kit", probe, error=True, status="invalid")
    print("Rejected damaged descriptor, changed payload, missing worker guard, duplicate editor and unexpected file", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trusted-kit", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--archive", action="append", default=[], type=Path, help="Read-only historical kit check")
    parser.add_argument("--trusted-224", type=Path, help="Use verified 224 to create the legacy fixture")
    earlier = parser.add_mutually_exclusive_group()
    earlier.add_argument("--trusted-dual", type=Path, help="Trusted earlier dual editor kit with the same script API")
    earlier.add_argument("--trusted-previous", type=Path,
                        help="Also test an earlier trusted kit with the same label and a different API")
    parser.add_argument("--development", type=Path, help="Trusted loose Cosmic.Tools.dll")
    options = parser.parse_args()
    kit = options.trusted_kit.resolve(strict=True)
    work = options.output.resolve()
    require(not work.is_relative_to(kit), "Keep test data outside the installation")
    if options.trusted_previous or options.trusted_dual:
        previous = (options.trusted_previous or options.trusted_dual).resolve(strict=True)
        require(not work.is_relative_to(previous), "Keep test data outside the previous installation")
    work.mkdir(parents=True)
    tool = cli(kit)
    source, info = check_pins(tool, kit, work, options)
    if options.trusted_previous or options.trusted_dual:
        check_previous_pin(tool, kit, work, previous, dual=bool(options.trusted_dual))
    check_library(tool, kit, work)
    dest, broken = upgrade(tool, kit, work, source, options)
    launch(kit, work, dest, broken, info)
    check_recovery(tool, kit, work, dest, info)
    damaged(tool, kit, work)
    write(work/"Passed.json", {"protocol": 1, "contentId": info["contentId"], "project": str(dest)})
    print("Compatibility and Hub protocol checks passed", flush=True)


if __name__ == "__main__":
    main()
