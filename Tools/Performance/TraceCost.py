"""Measure the incremental cost of full tracing on the same verified 720p Starline Player."""
import argparse
import csv
import os
from pathlib import Path
import platform
import re
import shutil
import statistics
import sys
import time

from measurements import digest, identity, load, order, require, save, summarize
from Starline import REPLAY, ROOT, payload, run_player, sample

sys.path.insert(0, str(ROOT / "Tests"))
from TelemetryPlay import verify

REFERENCE = ROOT / "Samples/Starline/Checks/Reference.json"


def observe(folder, traced):
    text = (folder / "Player.log").read_text(encoding="utf-8-sig", errors="replace")
    for marker in ("Starline frames=1605 ticks=6420 retries=0 droppedTicks=0 world=855d044b8be0ca72",
                   "Game UI tick=6420 hash=4973812069183f4c", "Audio ticks=6420 hash=0721557e73ea6d14",
                   "Headless replay matched all 315 world matrices at tick 6420", "Managed fixed callback bytes=0",
                   "Tracing: Vulkan ray queries", "Viewport: 1280 x 720", "droppedEvents=0"):
        require(marker in text, f"Missing {marker}")
    require("VUID-" not in text and "Validation errors:" not in text, "Unexpected validation")
    require(digest(folder / "Finish.png") == load(REFERENCE)["player"]["direct"].lower(), "Different image")
    trace = folder / "Trace.json"
    require(trace.is_file() == traced, "Unexpected trace mode")
    checks = verify(folder, REFERENCE, validation=False) if traced else None
    with (folder / "Frames.csv").open(newline="", encoding="utf-8-sig") as file:
        frames = list(csv.DictReader(file))
    require([int(r["Frame"]) for r in frames] == list(range(1, 1606)), "Incomplete timeline")
    steady = [float(r["IntervalMs"]) for r in frames if r["Phase"] == "steady"]
    require(len(steady) == 1596, "Unexpected steady frame count")
    intervals = summarize(steady, deadlines=(60, 120))
    process = load(folder / "Process.json")
    metrics = dict(intervalMedianMs=intervals["median"], intervalP99Ms=intervals["p99"],
                   processMs=process["seconds"] * 1000, peakWorkingSetBytes=process["peakWorkingSetBytes"],
                   peakCommitBytes=process["peakCommitBytes"])
    return dict(traced=traced, metrics=metrics, steadyIntervalMs=intervals, traceBytes=trace.stat().st_size if traced else 0,
                passChecks=checks["passChecks"] if checks else 0, events=checks["records"] if checks else 0,
                gpu=sample(text, r"Vulkan: ([^\r\n]+)"), driver=sample(text, r"Benchmark driver: ([^\r\n]+)"),
                cacheBytes=int(sample(text, r"Pipeline cache (\d+) bytes loaded")),
                hits=int(sample(text, r"(\d+) application hits across")), frames=digest(folder / "Frames.csv"),
                trace=digest(trace) if traced else None)


def measure(player, revision, name):
    area = ROOT / "out" / "Benchmarks"
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,62}", name), "Use a simple new run name")
    require(not any(p.is_symlink() or p.is_junction() for p in (area, area.parent)), "Redirected output")
    require(shutil.disk_usage(ROOT).free > (1 << 30), "Allow 1 GiB free for this operation")
    dest = area / name
    player = player.resolve(strict=True)
    build, inputs = payload(player)
    data = dict(schema=1, revision=revision, build=build, inputs=identity(inputs), harness=digest(__file__),
                startedUtc=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), cpu=platform.processor(),
                logicalCpus=os.cpu_count(), os=platform.platform(), configuration="Release", resolution="1280x720",
                presentation="offscreen", quality="ray-query", validation=False, verification=True,
                referenceImage=load(REFERENCE)["player"]["direct"], firstUse=[], runs=[])
    dest.mkdir(parents=True, exist_ok=False)
    save(dest / "Plan.json", data)
    env = dict(os.environ, SDL_VIDEO_DRIVER="invalid-driver", SDL_AUDIO_DRIVER="cosmic-missing-driver")
    for i, side in enumerate(["reference", "candidate", *order(4)]):
        traced = side == "candidate"
        folder = dest / f"{i:02}-{side}"
        folder.mkdir()
        flags = [player / "Play.exe", "--size", data["resolution"], "--no-checkpoints", "--verify",
                 "--diagnostics", "--replay", REPLAY, "--benchmark-csv", folder / "Frames.csv",
                 "--capture", folder / "Finish.png", "--pipeline-cache", dest / (side + "-cache")]
        if traced:
            flags += ["--trace", folder / "Trace.json"]
        with (folder / "Player.log").open("xb") as log:
            code = run_player(flags, output=log, cwd=folder, env=env, usage=folder / "Process.json")
        require(code == 0, f"Player exited with {code} at {folder.name}")
        row = observe(folder, traced)
        if i == 0:
            data.update(gpu=row["gpu"], driver=row["driver"])
        require(row["gpu"] == data["gpu"] and row["driver"] == data["driver"], "Device changed")
        require((row["cacheBytes"] == 0) == (i < 2), "Unexpected application cache state")
        save(folder / "Observation.json", row)
        data["firstUse" if i < 2 else "runs"].append(row)
        print(folder.name, row["metrics"], flush=True)
    require(payload(player)[0] == build and digest(REPLAY) == inputs["replay"], "Inputs changed")
    data["paired"] = {}
    for key in data["runs"][0]["metrics"]:
        off, on = ([r["metrics"][key] for r in data["runs"] if r["traced"] == mode] for mode in (False, True))
        changes = [b-a for a, b in zip(off, on, strict=True)]
        data["paired"][key] = dict(counters=statistics.median(off), detailed=statistics.median(on),
                                   changes=changes, medianChange=statistics.median(changes))
    save(dest / "Summary.json", data)
    for k, v in data["paired"].items():
        print(k, v["medianChange"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--player", required=True, type=Path, help="Trusted Release export of Starline")
    parser.add_argument("--revision", required=True)
    parser.add_argument("--name", required=True)
    args = parser.parse_args()
    measure(args.player, args.revision, args.name)
