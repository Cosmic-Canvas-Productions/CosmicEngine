"""Check Starline's fixed-library optimization. Never infer cold-cache speedup from launch order."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
from measurements import identity, load, require, save
from Startup import inspect


def verify(folder):
    data = load(folder / "Summary.json")
    require(data["schema"] == 1 and data["order"] == ["A", "B", "B", "A", "A", "B"], "Wrong launch order")
    results = []
    for i, (side, row) in enumerate(zip(data["order"], data["observations"], strict=True)):
        require(inspect(folder / f"{i:02}-{side}") == row, "Unverified observation")
        require((row["cacheBytes"] == 0) == (i < 2), "Wrong cache state")
        record = {k: row[k] for k in ("firstSubmitMs", "initializationMs", "pipelineWallMs", "driverTotalMs",
                                      "cacheBytes", "hits", "total", "reported")}
        record["jobMs"] = {job["job"]: job["elapsedMs"] for job in row["batchJobs"]}
        require(len(record["jobMs"]) == len(row["batchJobs"]), "Unexpected duplicate job")
        results.append(record)
    return data, dict(revision=data["revision"], build=data["sha256"], evidence=identity(data),
                      startedUtc=data["startedUtc"], warm=data["warm"], launches=results)


def compare(first, second):
    before, initial = verify(first)
    after, candidate = verify(second)
    keys = ("inputs", "cpu", "os", "logicalCpus", "configuration", "harness", "order", "flags",
            "instrumentation", "systemCaches", "presentation", "validation")
    context = {k: before[k] for k in keys}
    require(all(after[k] == context[k] for k in keys), "Incompatible startup probes")
    require(before["sha256"] != after["sha256"], "Same build on both sides")
    baseline = before["observations"][0]
    context.update({k: baseline[k] for k in ("gpu", "driver", "world", "audio", "ui", "image")})
    jobs = {j["job"]: j["shaderBytes"] for j in baseline["batchJobs"]}
    require("pathTrace" in jobs and {"overlay", "lighting", "visibility", "skin"} <= jobs.keys(),
            "Use the full Starline control on a device with reference pipeline support")
    remaining = {k: v for k, v in jobs.items() if k != "pathTrace"}
    for series, expected in ((before, jobs), (after, remaining)):
        for row in series["observations"]:
            require(all(row[k] == context[k] for k in ("gpu", "driver", "world", "audio", "ui", "image")),
                    "Mismatched hardware, output or game activity")
            require({j["job"]: j["shaderBytes"] for j in row["batchJobs"]} == expected,
                    "Unexpected change to compiled pipeline jobs")
            require(row["total"] == baseline["total"] - int(series is after), "Unexpected pipeline count")
    return dict(schema=1, context=context, controlJobs=jobs, candidateJobs=remaining, control=initial,
                candidate=candidate, removed="pathTrace",
                interpretation="Equivalent idle frames and one fewer pipeline. The OS and driver caches were untouched. "
                               "Empty application caches alone cannot verify a cold-start time improvement.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("control", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    evidence = compare(args.control, args.candidate)
    save(args.output, evidence)
    print("Verified", len(evidence["controlJobs"]), "->", len(evidence["candidateJobs"]), "jobs", args.output)
