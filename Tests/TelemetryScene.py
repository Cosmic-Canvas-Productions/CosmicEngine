"""Correlate a 365-frame native graphics tour with the engine capture."""
import argparse
from collections import Counter, defaultdict
import csv
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
from measurements import digest, load, require, save
from Scenes import read_tour
from Trace import summary


def verify(folder, scene):
    data = load(folder / "Trace.json")
    report = summary(data)
    require(report["completeHistory"] and not report["failedEvents"] and not data["enabled"], "Invalid trace")
    metrics, detail = read_tour(folder, scene)
    with (folder / "Frames.csv").open(newline="", encoding="utf-8-sig") as file:
        frames = list(csv.DictReader(file))
    by_kind = defaultdict(list)
    passes = defaultdict(Counter)
    for event in data["events"]:
        kind = event["kind"]
        by_kind[kind].append(event)
        if kind in ("gpuFrame", "gpuPass", "frame", "render"):
            frame = int(event["frame"])
            require(1 <= frame <= len(frames) and int(event["tick"]) == (frame * 4 if scene == "Lightwell" else 0),
                    "Misassigned frame or tick")
            if kind.startswith("gpu"):
                require(event["submission"] == event["frame"], "Wrong submission")
                if kind == "gpuPass":
                    passes[frame][event["label"]] += event["value"]
                else:
                    require(abs(round(float(frames[frame - 1]["GpuMs"]) * 1e6) - event["value"]) <= 1,
                            "Incorrect device total")
    for kind in ("frame", "render", "gpuFrame"):
        require(sorted(int(e["frame"]) for e in by_kind[kind]) == list(range(1, 366)), f"Invalid {kind}")
    require(len(by_kind["fixed"]) == (1460 if scene == "Lightwell" else 0), "Simulation changed")
    for kind in ("allocatorActive", "allocatorReserved", "workingSet", "privateCommit"):
        require([int(e["submission"]) for e in by_kind[kind]] == [1, 121, 241, 361] and
                all(e["value"] > 0 for e in by_kind[kind]), f"Memory cadence for {kind}")
    require(len(by_kind["driverLocal"]) == len(by_kind["driverBudget"]), "Incomplete driver metadata")
    errors = []
    for frame, row in enumerate(frames, 1):
        intervals = {k: round(float(v) * 1e6) for k, v in row.items() if k.startswith("cosmic.") and v}
        require(intervals and intervals.keys() == passes[frame].keys(), f"Missing GPU pass for frame {frame}")
        errors.extend(abs(passes[frame][name] - value) for name, value in intervals.items())
    require(max(errors) <= 1, "GPU pass differs by more than 1 ns")
    require(len(by_kind["pipeline"]) == len(by_kind["rendererSetup"]) == 1, "Unexpected startup count")
    resources = {e["label"]: e["value"] for e in by_kind["resourceBytes"]}
    require(len(resources) == len(by_kind["resourceBytes"]) and resources["displayTables"] >= 2 * 97**3 * 4
            and resources["vertices"] and resources["indices"], "Unexpected renderer allocations")
    jobs = [e["label"] for e in by_kind["pipelineJob"]]
    require(jobs and not set(jobs).intersection({"compute", "graphics", ""}), "Unnamed pipeline jobs")
    return dict(schema=1, scene=scene, traceSha256=digest(folder / "Trace.json"), records=report["records"],
                allocations=resources, pipelineJobs=jobs,
                passChecks=len(errors), worstErrorNs=max(errors), pipelineNs=by_kind["pipeline"][0]["durationNs"],
                rendererSetupNs=by_kind["rendererSetup"][0]["durationNs"], frameHash=detail["frameHash"],
                steady=detail["steady"], cuts=detail["cuts"], metrics=metrics)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--scene", required=True, choices=("Lightwell", "Sponza"))
    args = parser.parse_args()
    result = verify(args.folder, args.scene)
    save(args.folder / "Verified.json", result)
    print(args.folder.name, result["passChecks"], "comparisons, worst error", result["worstErrorNs"], "ns")
