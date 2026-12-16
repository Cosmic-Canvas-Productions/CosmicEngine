"""Paired, offscreen Starline trials on Windows. Run only trusted, verified exports."""
from __future__ import annotations

import argparse
import csv
import os
from pathlib import Path
import platform
import re
import shutil
import sys
import time

from measurements import digest, identity, load, order, record, require, save, series, summarize

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Samples/Starline/Checks"))
from PlayerProcess import run_player

REPLAY = ROOT / "Samples/Starline/Starline.creplay"
EXPECTED = {"world": "855d044b8be0ca72", "audio": "0721557e73ea6d14", "ui": "4973812069183f4c"}


def payload(folder):
    """Check all immutable export files, including managed and native player code."""
    folder = folder.resolve(strict=True)
    manifest = load(folder / "Game.cosmicbuild")
    require(manifest["name"] == "Starline" and manifest["cosmicBuild"] == 5, "Select a Starline export")
    entries = {item["path"]: item["sha256"].lower() for item in manifest["files"]}
    require(len(entries) == len(manifest["files"]) and "Play.exe" in entries, "Invalid payload")
    entries["Game.cosmicbuild"] = digest(folder / "Game.cosmicbuild")
    actual = {}
    for path in folder.rglob("*"):
        require(not path.is_symlink() and not path.is_junction(), f"Redirected input {path.name}")
        if path.is_file():
            actual[path.relative_to(folder).as_posix()] = digest(path)
    require(entries == actual, "Use a pristine export that matches its manifest")
    inputs = {k: v for k, v in actual.items() if k.startswith("Assets/")}
    inputs["scripts"] = manifest["scripts"]
    inputs["replay"] = digest(REPLAY)
    return identity(entries), inputs


def sample(text, pattern):
    m = re.search(pattern, text)
    require(m, f"Missing measurement {pattern}")
    return m[1]


def launch(player, dest, cache, resolution, raster):
    dest.mkdir()
    flags = ["--size", resolution, "--no-checkpoints", "--replay", REPLAY, "--diagnostics",
             "--pipeline-cache", cache, "--capture", dest / "Finish.png", "--benchmark-csv", dest / "Frames.csv"]
    if raster:
        flags.append("--raster")
    env = dict(os.environ, SDL_VIDEO_DRIVER="invalid-driver", SDL_AUDIO_DRIVER="cosmic-missing-driver")
    log = dest / "Player.log"
    with log.open("xb") as stream:
        code = run_player([str(player), *map(str, flags)], output=stream, cwd=dest,
                          env=env, usage=dest / "Process.json")
    require(code == 0, f"Player exited {code}, see {log}")
    text = log.read_text(encoding="utf-8-sig", errors="replace")
    for marker in ("Starline frames=1605 ticks=6420 retries=0 droppedTicks=0", "Managed fixed callback bytes=0",
                   "clipped=0 ignored=0", "stolen=0 refused=0", "droppedEvents=0"):
        require(marker in text, f"Missing {marker} in {log}")
    require(("Tracing: Vulkan ray queries" in text) != raster, "Unexpected graphics path")
    outcome = {"world": sample(text, r"Starline frames=.* world=([0-9a-f]+)"),
               "audio": sample(text, r"Audio ticks=6420 hash=([0-9a-f]+)"),
               "ui": sample(text, r"Game UI tick=6420 hash=([0-9a-f]+)"), "image": digest(dest / "Finish.png")}
    with (dest / "Frames.csv").open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    require([int(r["Frame"]) for r in rows] == list(range(1, 1606)), "Incomplete frame sequence")
    frames = [r for r in rows if r["Phase"] == "steady"]
    require(len(frames) == 1596, "Unexpected steady frame count")
    intervals = summarize([float(r["IntervalMs"]) for r in frames], deadlines=(60, 120))
    gpu = summarize([float(r["GpuMs"]) for r in frames], deadlines=(60, 120))
    process = load(dest / "Process.json")
    metrics = {"intervalP99Ms": intervals["p99"], "intervalMedianMs": intervals["median"],
               "gpuP99Ms": gpu["p99"], "peakWorkingSetBytes": process["peakWorkingSetBytes"],
               "firstSubmitMs": float(sample(text, r"First frame submitted elapsedMs=([0-9.]+)"))}
    details = {"gpu": sample(text, r"Vulkan: ([^\r\n]+)"), "driver": sample(text, r"Benchmark driver: ([^\r\n]+)"),
               "cacheBytes": int(sample(text, r"Pipeline cache (\d+) bytes loaded")),
               "pipelineHits": int(sample(text, r"(\d+) application hits across")),
               "driverTotalMs": float(sample(text, r"([0-9.]+) ms driver time")), "process": process,
               "steadyIntervalMs": intervals, "steadyGpuMs": gpu,
               "frameHash": digest(dest / "Frames.csv"), "logHash": digest(log), "path": dest.name}
    print(dest.name, outcome["image"][:12], metrics, details["pipelineHits"], "hits", flush=True)
    return metrics, outcome, details


def run(args):
    area = ROOT / "out" / "Benchmarks"
    require(args.name and re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,62}", args.name), "Use a new simple run name")
    require(not any(path.is_symlink() or path.is_junction() for path in (area, area.parent)), "Redirected output")
    require(shutil.disk_usage(ROOT).free > (1 << 30), "Allow 1 GiB free for this operation")
    dest = area / args.name
    require(not dest.exists(), "Use a fresh benchmark folder")
    games = {"reference": args.reference.resolve(strict=True),
             "candidate": (args.candidate or args.reference).resolve(strict=True)}
    builds, sources = {}, {}
    for side, game in games.items():
        binary, sources[side] = payload(game)
        revision = (args.candidate_revision if args.candidate else args.reference_revision) if side == "candidate" else args.reference_revision
        require(revision, f"Supply a source revision for {side}")
        builds[side] = {"revision": revision, "sha256": binary}
    require(sources["reference"] == sources["candidate"], "Game assets or script inputs differ")
    context = {"hardware": {"cpu": platform.processor(), "logicalCpus": os.cpu_count(), "os": platform.platform()},
               "inputs": sources["reference"], "configuration": "Release", "workers": "Player defaults",
               "presentation": "offscreen", "cache": "primed per side", "resolution": args.size,
               "quality": "raster" if args.raster else "ray-query", "instrumentation": "diagnostics+benchmark-csv",
               "validation": False, "harness": identity([digest(__file__), digest(REPLAY),
                    digest(ROOT / "Samples/Starline/Checks/PlayerProcess.py")])}
    expected = dict(EXPECTED)
    result = series("Starline", args.pairs, context, builds, expected)
    result["firstUse"] = []
    result["startedUtc"] = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
    dest.mkdir(parents=True)
    save(dest / "Plan.json", result)
    try:
        # Keep the first use of each private application cache out of steady/warm comparisons.
        for index, side in enumerate([*games, *order(args.pairs)]):
            folder = dest / f"{index:02}-{side}"
            metrics, outcome, details = launch(games[side] / "Play.exe", folder, dest / (side + "-cache"),
                                              args.size, args.raster)
            if index == 0:
                context["hardware"]["gpu"] = details["gpu"]
                context["driver"] = details["driver"]
                expected["image"] = outcome["image"]
            require((details["driver"], details["gpu"]) == (context["driver"], context["hardware"]["gpu"]),
                    "Graphics device or driver changed")
            require(outcome == expected, f"Incorrect game result in {folder}")
            if index < 2:
                require(details["cacheBytes"] == 0, "Expected an empty private cache")
                result["firstUse"].append(dict(side=side, metrics=metrics, outcome=outcome, details=details))
            else:
                require(details["cacheBytes"] > 0, "No private cache read. Repeat under matched conditions.")
                record(result, side, metrics, outcome, details)
            save(folder / "Observation.json", result["firstUse"][-1] if index < 2 else result["runs"][-1])
        for side, game in games.items():
            require(payload(game)[0] == builds[side]["sha256"], "Game changed during measurement")
    except Exception as exc:
        result["failure"] = str(exc)
        save(dest / "Failure.json", result)
        raise
    save(dest / "Series.json", result)
    print(f"Completed {dest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, required=True, help="Trusted, clean Release Starline folder")
    parser.add_argument("--reference-revision", required=True)
    parser.add_argument("--candidate", type=Path, help="Trusted candidate. Omit for repeatability trials.")
    parser.add_argument("--candidate-revision")
    parser.add_argument("--raster", action="store_true")
    parser.add_argument("--size", choices=("1280x720", "1920x1080"), default="1920x1080")
    parser.add_argument("--pairs", type=int, default=4)
    parser.add_argument("--name", required=True, help="New folder name under out/Benchmarks")
    run(parser.parse_args())
