"""Cross-check an exported game's startup, replay and journal with and without supervision."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
import Monitor
from measurements import digest, load, require


def exercise(exe, replay, area):
    exe, replay = exe.resolve(strict=True), replay.resolve(strict=True)
    area.mkdir(parents=True, exist_ok=False)
    env = os.environ.copy()
    env.pop("COSMIC_REPORT_TOKEN", None)

    def run(name, args, expected):
        plain = subprocess.run([exe, *args], env=env, check=False, timeout=120)
        require(plain.returncode == expected, "Unexpected exit without monitor")
        path, report = Monitor.monitor(exe, args, name, area=area)
        require(report == load(path) and report["exitCode"] == expected, "Monitor altered process result")
        data = report["journal"]
        require(data.get("available") and data.get("managedEntry") and not data["invalidSlots"],
                "Missing managed startup evidence")
        require(str(area) not in path.read_text(encoding="ascii"), "Private path in report")
        return data

    layout = run("layout", ["--check-layout"], 0)
    require(not layout["submitted"], "Layout check reported a rendered frame")
    failure = run("startup", ["--max-catch-up", "0"], 1)
    require(not failure["submitted"] and not failure["renderer"] and
            any(e["phase"] == "managedEntry" for e in failure["recent"]), "Startup failure not identified")
    args = ["--replay", str(replay), "--no-checkpoints", "--verify", "--mute", "--validation", "--raster",
            "--size", "384x216", "--pipeline-cache", str(area / "Cache")]
    frames, traces = [], []
    for monitored in (False, True):
        label = "observed" if monitored else "plain"
        capture, trace = area / (label + ".png"), area / (label + ".json")
        command = args + ["--capture", str(capture), "--trace", str(trace)]
        if monitored:
            path, report = Monitor.monitor(exe, command, "replay", area=area)
            require(report == load(path) and report["outcome"] == "completed", "Monitored replay failed")
            journal = report["journal"]
            require(journal["managedEntry"] and journal["submitted"] and journal["renderer"] and
                    journal["skippedGpuPass"] is not None and not journal["invalidSlots"],
                    "No distinct rendering evidence for replay")
            print("Replay journal", journal["published"], "published,", journal["skippedBusy"], "busy,",
                  journal["skippedGpuPass"], "per-pass observations intentionally excluded")
        else:
            subprocess.run([exe, *command], env=env, timeout=120, check=True)
        frames.append(digest(capture))
        traces.append(load(trace)["measurements"]["framesSubmitted"])
    require(frames[0] == frames[1] and traces[0] == traces[1] > 0, "Monitor altered replay rendering")
    print("Identical exported replay and startup outcomes with and without the supervisor")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("player", type=Path)
    parser.add_argument("replay", type=Path)
    parser.add_argument("area", type=Path)
    args = parser.parse_args()
    exercise(args.player, args.replay, args.area.resolve())
