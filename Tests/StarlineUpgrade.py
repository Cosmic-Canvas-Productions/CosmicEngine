"""Exercise a real pre-pin Starline upgrade in fresh private storage. Trusted inputs only."""
import argparse
import json
from pathlib import Path
import shutil
import uuid

from Compatibility import cli, inventory, query, read, require, run, write
from MigrationEvidence import child, digest
from StarlineEvidence import editable


def fixture(baseline, folder):
    # Compare against every member of the archived editable project. Skip
    # later caches and local settings in the historical extraction.
    files = editable(baseline)
    require(len(files) == 61 and "Starline/Game.cosmicversion" not in files,
            "Expected the original Phase 1B editable archive")
    for name, sha in files.items():
        source = child(baseline/"Editable", name)
        dest = folder/source.relative_to(baseline/"Editable/Starline")
        dest.parent.mkdir(parents=True, exist_ok=True)
        with source.open("rb") as src, dest.open("xb") as dst:
            shutil.copyfileobj(src, dst)
        require(digest(dest) == sha, f"Failed copy {name}")
    return files


def verify_copy(files, folder, api):
    for name, sha in files.items():
        relative = name.removeprefix("Starline/")
        expected = api if relative == "API/Cosmic.dll" else sha
        require(digest(child(folder, relative)) == expected, f"Changed input {name}")


def upgrade(kit, work, source, dest, files, reference):
    tool = cli(kit)
    engine = query(tool, "--engine-info", status="verified")["installation"]
    identity = engine["contentId"]
    api = digest(tool.with_name("Cosmic.dll"))
    status = query(tool, "--check-compatibility", source, "--kit", kit, status="rebuild-required")
    project = status["project"]
    require(project["id"] == reference["id"] and project["name"] == "Starline" and
            project["sceneFormat"] == 2 and project["version"] is None and
            {"audio", "character"} <= set(project["required"]) and
            status["result"]["mayUpgrade"] and not status["result"]["canOpen"],
            "Unexpected legacy compatibility decision")
    args = [source, "--kit", kit, "--destination", dest]
    review = query(tool, "--plan-upgrade", *args, status="planned")
    plan = review["plan"]
    write(work/"Review.json", review)
    require(plan["projectId"] == project["id"] and plan["contentId"] == identity and
            Path(plan["source"]) == source and Path(plan["destination"]) == dest and Path(plan["kit"]) == kit and
            plan["oldApi"] == files["Starline/API/Cosmic.dll"] and plan["newApi"] == api and
            not plan["retainedAtSource"] and plan["requiresTrustedProject"] and not dest.exists(),
            "Plan differs from the private project, installation or intended change")
    # Confirmation is scoped to this verified fixture and exact plan.
    receipt = query(tool, "--upgrade-copy", *args, "--confirm", review["planId"], "--trust-project",
                    status="published")["result"]
    evidence = Path(receipt["evidence"]).resolve(strict=True)
    require(evidence.parent == work and receipt == read(evidence/"Validated.json") and
            receipt["contentId"] == identity and receipt["projectId"] == reference["id"] and
            receipt["planId"] == review["planId"], "Mismatched copy or validation evidence")
    verify_copy(files, dest, api)
    authored = {p.relative_to(dest).as_posix() for p in dest.rglob("*")
                if p.is_file() and p.relative_to(dest).parts[0] not in {"bin", "obj", "Library"}}
    require(authored == {key.removeprefix("Starline/") for key in files} | {"Game.cosmicversion"},
            "Upgrade added unexpected files")
    pin = read(dest/"Game.cosmicversion")
    require(pin["policy"] == "pinned" and pin["preferredEngine"]["contentId"] == identity and
            pin["createdWith"] is None and pin["requirements"]["apiHash"] == api,
            "Upgrade identity or project origin changed")
    for operation in ("edit", "play", "export", "record", "mcp"):
        response = query(tool, "--check-compatibility", dest, "--kit", kit, "--operation", operation, status="exact")
        require(response["result"]["canOpen"], f"Cannot use migrated project for {operation}")
    print("Validated separate project", receipt["projectId"], "pinned to", identity, flush=True)
    return receipt, api


def exercise(kit, work, dest, receipt, ref):
    request = str(uuid.uuid4())
    path = work/"Launch.jsonl"
    run(["dotnet", kit/"bin/Cosmic.Studio/release/Cosmic.Studio.dll",
         "--project", dest/"Game.cosmicproject", "--trust-project", "--check", work/"Studio",
         "--cache", work/"StudioCache", "--raster", "--validation", "--launch-id", request,
         "--launch-status", path], log=work/"Studio.log")
    events = [json.loads(row) for row in path.read_text(encoding="utf-8").splitlines()]
    require([e["state"] for e in events] == ["starting", "opening", "ready"] and
            all(e["launchId"] == request for e in events) and events[-1]["projectId"] == receipt["projectId"] and
            events[-1]["contentId"] == receipt["contentId"] and (work/"Studio/Studio.png").is_file(),
            "Studio did not reach a verified first frame")
    player = Path(receipt["evidence"])/"Validation/Play.exe"
    log = work/"Player.log"
    run([player, "--no-checkpoints", "--verify", "--validation", "--diagnostics", "--raster", "--size", "480x270",
         "--pipeline-cache", work/"PlayerCache", "--replay", dest/"Starline.creplay",
         "--capture", work/"Last.png", "--audio-out", work/"Audio.wav"], log=log)
    body = log.read_text(encoding="utf-8-sig")
    for result in (f"ticks={ref['ticks']} retries=0 droppedTicks=0 world={ref['world']}",
                   f"Game UI tick={ref['ticks']} hash={ref['ui']}",
                   f"Headless audio matched through tick {ref['ticks']} hash={ref['audioHash']}",
                   f"Headless replay matched all 315 world matrices at tick {ref['ticks']}",
                   "Validation errors: 0", "Managed fixed callback bytes=0"):
        require(result in body, f"Missing replay result {result}")
    require((work/"Last.png").is_file() and digest(work/"Audio.wav") == ref["audioSha256"].upper(),
            "Missing player capture or different stereo mix")
    print("Studio ready, 6,420 ticks, 315 matrices, game UI and stereo playback matched", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trusted-baseline", type=Path, required=True, help="Trusted Phase 1B Starline run")
    parser.add_argument("--trusted-kit", type=Path, required=True, help="Trusted Phase 1C Studio kit")
    parser.add_argument("--output", type=Path, required=True, help="A fresh private work folder")
    args = parser.parse_args()
    baseline = args.trusted_baseline.resolve(strict=True)
    kit = args.trusted_kit.resolve(strict=True)
    work = args.output.resolve()
    require(not work.is_relative_to(baseline) and not work.is_relative_to(kit), "Use private output")
    work.mkdir(parents=True)
    reference = read(Path(__file__).resolve().parents[1]/"Samples/Starline/Checks/Reference.json")
    source, dest = work/"Old Starline", work/"New Starline Ω"
    files = fixture(baseline, source)
    before = inventory(source)
    try:
        receipt, api = upgrade(kit, work, source, dest, files, reference)
        exercise(kit, work, dest, receipt, reference["film"])
        verify_copy(files, dest, api)
    finally:
        require(before == inventory(source), "The original fixture changed")
    write(work/"Passed.json", receipt)
    print("All 61 original files preserved. Only the API changed and the engine pin was added.", flush=True)


if __name__ == "__main__":
    main()
