"""Verify the east Sunspire route and Moonwake against the preserved Windows fixtures."""
import argparse
from collections import defaultdict
import csv
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
from measurements import digest, load, require, save
from Trace import summary


def rows(log, prefix):
    return [dict(re.findall(r"(\w+)=(\S+)", line)) for line in log.splitlines() if line.startswith(prefix)]


def inside(outer, inner):
    return (outer["thread"] == inner["thread"] and outer["atNs"] <= inner["atNs"] and
            inner["atNs"] + inner["durationNs"] <= outer["atNs"] + outer["durationNs"])


def check(folder, history, validation):
    moon = folder.name == "Moon"
    preload = folder.name == "Preload"
    ticks, world, poses = (1848, "4c5c911ff4fa9bce", 60) if moon else (1592, "520f8bc36e6a83d7", 63)
    count = ticks // 4
    reference = history / ("Windows-284/StudioKit/Moonwake/Playback.png" if moon else
                           f"core273/Stream{11 if preload else 2}/End.png")
    image = digest(folder / "Finish.png")
    require(image == digest(reference), f"Reference image changed for {folder.name}")
    log = (folder / "Player.log").read_text(encoding="utf-8-sig")
    for marker in (f"frames={count} ticks={ticks} retries=0 droppedTicks=0 world={world}",
                   "Managed fixed callback bytes=0", f"Headless replay matched all {poses} world matrices at tick {ticks}",
                   f"fixedTicks={ticks} droppedTicks=0 droppedEvents=0"):
        require(marker in log, f"Missing {marker}")
    require(("Validation errors: 0" in log) == validation and not re.search("Validation Error|VUID-", log),
            "Wrong validation or error")
    with (folder / "Frames.csv").open(newline="", encoding="utf-8-sig") as file:
        frames = list(csv.DictReader(file))
    require([int(r["Frame"]) for r in frames] == list(range(1, count + 1)), "Incomplete frame CSV")
    x = load(folder / "Trace.json")
    report = summary(x)
    require(report["completeHistory"] and not report["failedEvents"] and not x["enabled"], "Invalid trace")
    events = defaultdict(list)
    for e in x["events"]:
        events[e["kind"]].append(e)
    for c in x["counters"]:
        require(int(c["count"]) == len(events[c["kind"]]), f"Lifetime count for {c['kind']}")
    for kind in ("frame", "render", "gpuFrame"):
        require(sorted(int(e["frame"]) for e in events[kind]) == list(range(1, count + 1)), f"Invalid {kind}")
    for e in events["gpuFrame"]:
        row = frames[int(e["frame"]) - 1]
        require(e["frame"] == e["submission"] and int(e["world"]) and
                abs(round(float(row["GpuMs"]) * 1e6) - e["value"]) <= 1, "Late GPU sample misattributed")
    require(len(events["fixed"]) == len(events["managedAllocation"]) == len(events["gameplay"]) == ticks and
            not any(e["value"] for e in events["managedAllocation"]), "Managed or fixed work changed")
    result = dict(world=world, image=image, ticks=ticks, frames=count, trace=digest(folder / "Trace.json"),
                  events=len(x["events"]), validation=validation)
    if moon:
        require(not events["assetOpen"] and not events["uploadBytes"], "Non-indexed player emitted streaming values")
        return result

    assets, visits, loads = (rows(log, label) for label in ("Level assets ", "Game level ", "Level loading "))
    require(len(assets) == 5 and len(visits) == len(loads) == 4, "Missing crossing")
    require([int(row["id"]) for row in visits] == [2, 0, 1, 0] and
            [int(row["tick"]) for row in visits] == [226, 685, 900, 1346], "Wrong east route")
    require(len(events["assetOpen"]) == 1 and len(events["assetRead"]) == (1 if preload else 5) and
            inside(events["assetOpen"][0], events["assetRead"][0]), "Initial load is missing")
    for kind, field in (("assetBytes", "read"), ("uploadBytes", "upload"), ("retainedAssets", "resident"),
                        ("assetPeak", "peak"), ("assetReuse", "reused")):
        require([e["value"] for e in events[kind]] == [int(a[field]) for a in assets], f"Wrong {field} bytes")
    for a in assets:
        require(int(a["preload"]) == int(preload) and int(a["peak"]) <= int(a["payloadLimit"])
                and int(a["upload"]) <= int(a["uploadLimit"]) and int(a["gpu"]) <= int(a["gpuLimit"]),
                "Bad mode or budget")
    require(len(events["levelActivate"]) == len(events["levelPrepare"]) == 4 and
            len(events["graphicsInstall"]) == (0 if preload else 4), "Wrong crossing count")
    result.update(initialReadNs=events["assetRead"][0]["durationNs"],
                  peakBytes=max(int(a["peak"]) for a in assets),
                  maxUploadBytes=max(int(a["upload"]) for a in assets),
                  maxGraphicsBytes=max(int(a["gpu"]) for a in assets), visits=[])
    previous_tick = 0
    for i, (visit, load_info, asset) in enumerate(zip(visits, loads, assets[1:], strict=True)):
        start, commit = (events[k][i] for k in ("levelPrepare", "levelActivate"))
        frame = (int(visit["tick"]) + 3) // 4
        # Player reports a cumulative tick. The native world has its own clock
        # and a new identity on each successful level publication.
        world_tick = int(visit["tick"]) - previous_tick
        previous_tick = int(visit["tick"])
        require(int(commit["tick"]) == world_tick and
                int(commit["frame"]) == frame and start["world"] == commit["world"] != "0"
                and int(start["frame"]) <= frame and start["thread"] != commit["thread"]
                and start["atNs"] + start["durationNs"] <= commit["atNs"], "Invalid preparation ordering")
        require(visit["result"] == "Entered" and load_info["workerRan"] == "True", "Missing worker or commit")
        if preload:
            require(not int(asset["read"]) and not int(asset["upload"]), "Unexpected traffic after preload")
        else:
            require(inside(start, events["assetRead"][i + 1]) and inside(commit, events["graphicsInstall"][i]),
                    "Wrong read or graphics span")
        result["visits"].append(dict(id=int(visit["id"]), frame=frame, tick=int(visit["tick"]),
                                    worldTick=world_tick, worldId=commit["world"], prepareNs=start["durationNs"], waitMs=float(visit["waitMs"]),
                                    activateNs=commit["durationNs"], totalActivationMs=float(visit["activateMs"]),
                                    installNs=0 if preload else events["graphicsInstall"][i]["durationNs"],
                                    readBytes=int(asset["read"]), uploadBytes=int(asset["upload"])))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--history", type=Path, required=True)
    parser.add_argument("--no-validation", action="store_true")
    parser.add_argument("--sunspire-only", action="store_true")
    args = parser.parse_args()
    cases = ["Demand", "Preload"] + ([] if args.sunspire_only else ["Moon"])
    data = {name: check(args.folder / name, args.history, not args.no_validation) for name in cases}
    save(args.folder / "Verified.json", {"schema": 1, "workloads": data})
    for name in cases:
        print(name, data[name]["ticks"], "ticks", data[name]["events"], "events")
