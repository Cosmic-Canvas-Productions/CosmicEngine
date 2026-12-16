"""Compare two trusted, completed Starline runs without starting either game."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
from statistics import median
import zipfile

from MigrationEvidence import child, digest, read, require, rows


def data(path):
    return json.loads(read(path))


def stage_times(root):
    stages = {}
    for entry in rows(root/"Stages.csv"):
        key, seconds = entry["Stage"], float(entry["Seconds"])
        require(key not in stages and math.isfinite(seconds) and seconds >= 0, f"Bad stage {key}")
        child(root/"Logs", entry["Log"])
        stages[key] = seconds
    require(len(stages) == 23 and list(stages)[-1] == "FilmAudit", "Incomplete Starline verification")
    return stages


def editable(root):
    files = {}
    with zipfile.ZipFile(root/"Starline-Editable.zip") as archive:
        for name in archive.namelist():
            require(name.startswith("Starline/") and name not in files, f"Bad archive entry {name}")
            path = child(root/"Editable", name)
            with archive.open(name) as stream:
                sha = hashlib.file_digest(stream, "sha256").hexdigest().upper()
            require(digest(path) == sha, f"Extracted input differs {name}")
            files[name] = sha
    return files


def game(root):
    folder = root/"Candidate/Starline"
    manifest = data(folder/"Game.cosmicbuild")
    files = {"Game.cosmicbuild": digest(folder/"Game.cosmicbuild")}
    for entry in manifest["files"]:
        name = entry["path"]
        path = child(folder, name)
        sha = digest(path)
        require(name not in files and path.stat().st_size == entry["bytes"] and
                sha == entry["sha256"].upper(), f"Export identity changed {name}")
        files[name] = sha
    contents = {p.relative_to(folder).as_posix() for p in folder.rglob("*") if p.is_file()}
    require(len(files) == 24 and set(files) == contents, "Incomplete or unexpected exported files")
    return files


def inventory(before, after, kit, reference):
    first, second = editable(before), editable(after)
    require(len(first) == 61 and set(second) == set(first) | {"Starline/Game.cosmicversion"},
            "Unexpected editable membership")
    changed = sorted(name for name, value in first.items() if second[name] != value)
    allowed = {"Starline/API/Cosmic.dll", "Starline/Checks/PackageProject.py", "Starline/Prepare.ps1"}
    require(set(changed) <= allowed, f"Starline source or assets changed {changed}")
    pin = data(after/"Editable/Starline/Game.cosmicversion")
    profile = data(kit/"CosmicStudio.json")
    api = digest(kit/"bin/Cosmic.Tools/release/Cosmic.dll")
    require(pin["projectId"] == reference["id"] and pin["policy"] == "pinned" and
            pin["preferredEngine"]["contentId"] == profile["contentId"] and
            pin["requirements"]["apiHash"] == api == second["Starline/API/Cosmic.dll"] and
            pin["requirements"]["sceneFormat"] == 2 and
            {"game-ui", "audio", "character"} <= set(pin["requirements"]["required"]),
            "Wrong Starline project, API or selected engine")
    a, b = game(before), game(after)
    require(a.keys() == b.keys(), "Export membership changed")
    different = sorted(file for file in a if a[file] != b[file])
    require(set(different) <= {"Cosmic.dll", "Cosmic.Player.dll", "CosmicNative.dll", "CosmicPhysics.dll",
                               "Game.cosmicbuild", "Play.exe", "Scripts/Game.dll"},
            f"Export changed outside binary and manifest files {different}")
    require(b["Cosmic.dll"] == api and data(after/"Candidate/Starline/Game.cosmicbuild")["id"] == reference["id"],
            "Exported game or engine identity changed")
    return dict(editable=len(second), modified=changed, pinned=pin["preferredEngine"],
                exported=len(b), different=different)


def timings(steps):
    ordered = sorted(steps)
    return dict(medianUs=median(ordered), p95Us=ordered[math.ceil(0.95*len(ordered))-1],
                p99Us=ordered[math.ceil(0.99*len(ordered))-1], maximumUs=ordered[-1],
                over120Hz=sum(value > 1e6/120 for value in ordered))


def compare_route(first, second, count):
    route = first.name
    old, new = [], []
    with (first/"Trace.csv").open(encoding="utf-8-sig", newline="") as a, \
            (second/"Trace.csv").open(encoding="utf-8-sig", newline="") as b:
        pairs = zip(csv.DictReader(a), csv.DictReader(b), strict=True)
        for index, (lhs, rhs) in enumerate(pairs, 1):
            for row, samples in ((lhs, old), (rhs, new)):
                us = float(row.pop("stepUs"))
                require(math.isfinite(us) and us >= 0 and row["callbackBytes"] == "0",
                        f"Timing or allocation problem in {route} at update {index}")
                samples.append(us)
            require(lhs == rhs, f"Changed state in {route} at update {index}")
    require(len(new) == count > 1, f"Missing updates in {route}")
    def other(folder):
        return {p.name: digest(p) for p in folder.iterdir() if p.is_file() and p.name != "Trace.csv"}
    files = other(first)
    require(files and files == other(second), f"Replay, contacts or inputs changed in {route}")
    # Separate initialization from steady gameplay.
    return dict(updates=count, otherFiles=len(files), firstUs=[old[0], new[0]],
                baseline=timings(old[1:]), candidate=timings(new[1:]))


def editor(first, second):
    observations = images = 0
    for route in ("clean", "miss", "pause", "practice"):
        a, b = first/"Studio"/route, second/"Studio"/route
        original = data(a/"Review.json")
        require(data(b/"Review.json") == original, f"Different Studio observations in {route}")
        observations += len(original)
        before = {path.name: digest(path) for path in a.glob("*.png")}
        require(before == {path.name: digest(path) for path in b.glob("*.png")}, f"Studio image changed in {route}")
        images += len(before)
    require(images == 44 and observations == 40, "Incomplete Studio evidence")
    return dict(observations=observations, images=images)


def film(before, after, label, reference=None):
    take = after/label
    master = before/label/"Film.json"
    manifest = take/"Film.json"
    identity = digest(master)
    summary = data(after/(label+".json"))
    require(digest(manifest) == identity == summary["manifest"].upper(), f"{label} manifest changed")
    if reference:
        require(summary["matchesReferenceImages"] and all(summary[k] == v for k, v in reference.items()),
                "Film differs from the checked-in Starline reference")
    info = data(manifest)
    frames = info["frames"]
    expected = 3210 if label == "Film" else 24
    require(len(frames) == expected == info["frameCount"] == summary["frameCount"] and
            len(list((take/"Frames").iterdir())) == expected, f"Incomplete {label} frames")
    size = 0
    for index, frame in enumerate(frames, 1):
        require(frame["file"] == f"Frames/Frame-{index:06d}.png", f"Unexpected {label} frame {index}")
        file = child(take, frame["file"])
        size += file.stat().st_size
        require(file.stat().st_size == frame["bytes"] and digest(file) == frame["sha256"].upper(),
                f"Different {label} frame {index}")
    audio = info["audio"]
    require(size == info["imageBytes"] == summary["imageBytes"] and
            digest(child(take, info["controls"])) == info["controlsSha256"].upper() and
            audio["frames"] == summary["audioFrames"] and
            digest(child(take, audio["file"])) == audio["sha256"].upper() == summary["audioSha256"].upper(),
            f"Different controls, audio or storage total for {label}")
    return dict(manifest=identity, frames=len(frames), bytes=size, stereoFrames=audio["frames"],
                audioHash=audio["hash"], audioSha256=audio["sha256"],
                baseline=data(before/(label+".usage.json")), candidate=data(after/(label+".usage.json")))


def script_profile(folder):
    # The 2048-entry ring captures every local tick on each of the five launches.
    times = []
    for tag, end in (("Jump", 1200), ("Bridge", 2620), ("Morning", 4204),
                     ("Approach", 6120), ("Result", 6420)):
        records = rows(child(folder, tag+"/Scripts.csv"))
        require(len(records) == end-len(times), f"Incomplete profile at {folder}/{tag}")
        for tick, record in enumerate(records, 1):
            elapsed = int(record["TotalNs"])
            require(record["CosmicTickProfile"] == "1" and record["Mode"] == "Scripts" and
                    int(record["Sequence"]) == int(record["Tick"]) == tick and record["Measured"] == "1" and
                    record["Bindings"] == record["Rows"] == "57" and record["FailedStage"] == "Complete" and
                    int(record["ManagedBytes"]) == int(record["HeapBytes"]) == 0 and elapsed >= 0,
                    f"Unexpected script work, failure or allocation at {folder}/{tag} tick {tick}")
            times.append(elapsed/1000)
    return dict(ticks=len(times), bindings=57, callbackBytes=0, **timings(times))


def standalone(before, after):
    profiles = {}
    shots = tracks = 0
    for name, count in (("Runs", 12), ("Again", 5)):
        left, right = before/name, after/name
        reports = data(left/"Review.json")
        require(len(reports) == count and reports == data(right/"Review.json"),
                f"Different player states, audio or captures in {name}")
        for row in reports:
            tag = row["tag"]
            require(row["path"] == tag, f"Unexpected player output {tag}")
            pointer = tag == "Pointer"
            images = {"Window.png": "image", "Replay.png": "replay"} if pointer else {"Player.png": "image"}
            for file, field in images.items():
                path = tag+"/"+file
                require(digest(child(left, path)) == digest(child(right, path)) == row[field].upper(),
                        f"Different player image in {name}/{path}")
                shots += 1
            wav = tag+("/Replay.wav" if pointer else "/Stereo.wav")
            require(digest(child(left, wav)) == digest(child(right, wav)), f"Different mix in {name}/{wav}")
            tracks += 1
        profiles[name] = dict(baseline=script_profile(left), candidate=script_profile(right))
    return dict(images=shots, stereoTracks=tracks, profiles=profiles)


def gameplay(before, after):
    previous, current = (data(root/"Course.json") for root in (before, after))
    for key in ("fixedUpdates", "totalUpdates", "diskRestores", "comparisons", "posePairs",
                "contactFrames", "lowestPerPhaseMm", "mcp", "splitImage", "matchesReference"):
        require(current[key] == previous[key], f"Different course field {key}")
    require(current["totalUpdates"] == sum(current["fixedUpdates"].values()) == 58895 and
            current["diskRestores"] == 668 and current["matchesReference"] == dict(direct=True, resumed=True),
            "Incomplete Starline runs")
    routes = {route: compare_route(before/"Proof"/route, after/"Proof"/route, count)
              for route, count in current["fixedUpdates"].items()}
    require(len(current["frames"]) == 5 and current["frames"].keys() == previous["frames"].keys(),
            "Profile list changed")
    performance = {}
    for key, candidate in current["frames"].items():
        original = previous["frames"][key]
        performance[key] = dict(baseline=original, candidate=candidate,
                                sameDevice=original["device"] == candidate["device"])
    return dict(routes=routes, frames=performance, studio=editor(before, after), mcp=current["mcp"],
                standalone=standalone(before, after),
                updates=current["totalUpdates"], restores=current["diskRestores"],
                comparisons=current["comparisons"], posePairs=current["posePairs"])


def compare(before, after, kit):
    reference = data(Path(__file__).resolve().parents[1]/"Samples/Starline/Checks/Reference.json")
    original, stages = stage_times(before), stage_times(after)
    require(list(stages) == list(original), "Different Starline stages")
    return dict(stages=stages, inputs=inventory(before, after, kit, reference),
                gameplay=gameplay(before, after), station=film(before, after, "StationFilm"),
                film=film(before, after, "Film", reference["film"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path, required=True, help="Trusted Phase 1B Starline evidence")
    parser.add_argument("--starline", type=Path, required=True, help="Completed Phase 1C Starline verification")
    parser.add_argument("--kit", type=Path, required=True, help="Extracted Studio kit used in this verification")
    args = parser.parse_args()
    print(json.dumps(compare(args.baseline.resolve(strict=True), args.starline.resolve(strict=True),
                             args.kit.resolve(strict=True)), indent=2))
