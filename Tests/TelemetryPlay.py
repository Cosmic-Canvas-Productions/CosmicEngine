"""Verify a completed Starline trace against replay output and the existing renderer CSV."""
import argparse
from collections import Counter, defaultdict
import csv
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
from measurements import digest, load, require, save
from Trace import summary


def verify(folder, reference, validation=True):
    trace = load(folder / "Trace.json")
    report = summary(trace)
    require(report["completeHistory"] and not report["failedEvents"] and not trace["enabled"], "Incomplete session")
    log = (folder / "Player.log").read_text(encoding="utf-8-sig", errors="replace")
    for marker in ("Starline frames=1605 ticks=6420 retries=0 droppedTicks=0 world=855d044b8be0ca72",
                   "Game UI tick=6420 hash=4973812069183f4c", "Audio ticks=6420 hash=0721557e73ea6d14",
                   "Managed fixed callback bytes=0", "Headless replay matched all 315 world matrices at tick 6420"):
        require(marker in log, f"Missing {marker}")
    require(("Validation errors: 0" in log) == validation and "VUID-" not in log and "Validation Error" not in log,
            "Unexpected validation result")
    image = digest(folder / "Finish.png")
    if reference:
        require(image == load(reference)["player"]["direct"].lower(), "Reference image mismatch")
    with (folder / "Frames.csv").open(newline="", encoding="utf-8-sig") as file:
        frames = list(csv.DictReader(file))
    require(len(frames) == 1605, "Incorrect reference frame count")
    kinds = defaultdict(list)
    for event in trace["events"]:
        kinds[event["kind"]].append(event)
    counts = {c["kind"]: int(c["count"]) for c in trace["counters"]}
    for kind, samples in kinds.items():
        require(counts[kind] == len(samples), f"Lifetime count differs for {kind}")
    for kind in ("fixed", "gameplay", "managedAllocation"):
        samples = kinds[kind]
        require(len(samples) == 6420, f"{kind} has {len(samples)} events")
        for tick, sample in enumerate(samples, 1):
            require(int(sample["tick"]) == tick and int(sample["frame"]) == (tick + 3) // 4,
                    f"Unexpected association for {kind} at tick {tick}")
            if kind == "managedAllocation":
                require(not sample["value"], f"Managed allocation at {tick}")
            if kind == "gameplay":
                require(int(sample["world"]) > 0, "Missing game generation")
    for kind in ("frame", "render", "gpuFrame"):
        samples = kinds[kind]
        require(sorted(int(e["frame"]) for e in samples) == list(range(1, 1606)), f"Invalid {kind} frames")
        require(all(int(e["frame"]) * 4 == int(e["tick"]) for e in samples), f"Invalid {kind} tick")
    require(len(kinds["playerRun"]) == 1, "Missing native Player lifetime")
    durations = {}
    observed = defaultdict(Counter)
    for event in kinds["gpuFrame"] + kinds["gpuPass"]:
        frame = int(event["frame"])
        require(int(event["submission"]) == frame and int(event["tick"]) == frame * 4
                and int(event["world"]) > 0, f"Delayed sample assigned to wrong frame {frame}")
        if event["kind"] == "gpuFrame":
            durations[frame] = event["value"]
        else:
            observed[frame][event["label"]] += event["value"]
    discrepancies = []
    for frame, row in enumerate(frames, 1):
        require(int(row["Frame"]) == frame, "Discontinuous frame CSV")
        delta = abs(durations[frame] - round(float(row["GpuMs"]) * 1e6))
        require(delta <= 1, f"GPU total mismatch at {frame} by {delta} ns")
        expected = {key: round(float(value) * 1e6) for key, value in row.items()
                    if key.startswith("cosmic.") and value != ""}
        require(expected and observed[frame].keys() == expected.keys(), f"Pass names differ at {frame}")
        for key, elapsed in expected.items():
            error = abs(observed[frame][key] - elapsed)
            require(error <= 1, f"GPU pass {key} differs at {frame} by {error} ns")
            discrepancies.append(error)
    for kind in ("workingSet", "privateCommit", "allocatorActive", "allocatorReserved"):
        require(kinds[kind] and all(s["value"] > 0 for s in kinds[kind]), f"Missing {kind}")
    require(len(kinds["driverLocal"]) == len(kinds["driverBudget"]), "Partial driver measurement")
    allocations = {e["label"]: e["value"] for e in kinds["resourceBytes"]}
    require(len(allocations) == len(kinds["resourceBytes"]) and allocations["displayTables"] >= 2 * 97**3 * 4
            and allocations["vertices"] and allocations["indices"], "Unexpected renderer allocations")
    jobs = [e["label"] for e in kinds["pipelineJob"]]
    require(jobs and not set(jobs).intersection({"compute", "graphics", ""}), "Unnamed pipeline jobs")
    require("pathTrace" not in jobs, "Player created an unused reference integrator")
    return {"schema": 1, "traceSha256": digest(folder / "Trace.json"), "image": image,
            "records": report["records"], "counts": counts, "passChecks": len(discrepancies),
            "worstPassErrorNs": max(discrepancies), "frames": len(frames), "ticks": 6420,
            "driverHeapTelemetry": bool(kinds["driverBudget"]), "allocations": allocations, "pipelineJobs": jobs}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--reference", type=Path, help="Reference.json for the matching hardware and driver")
    args = parser.parse_args()
    result = verify(args.folder, args.reference)
    save(args.folder / "Verified.json", result)
    print(result)
