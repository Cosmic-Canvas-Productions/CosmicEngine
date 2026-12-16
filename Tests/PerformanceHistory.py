"""Read the preserved 1C results and the first 2A calibration. Never edit either."""
from pathlib import Path
import argparse
import copy
import statistics
import sys
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
from measurements import compare, digest, identity, load, require, save


def historical(logs, benchmarks):
    launches = load(benchmarks / "StarlineLaunch/Summary.json")
    scene = load(logs / "ComparisonMetrics.json")["candidate"]
    first = [r for r in launches if r["tag"] == "1C" and r["mode"] == "speed" and r["hits"] == 0]
    require(len(first) == 2 and len({r["finalImage"] for r in first}) == 1, "Missing first-use controls")
    values = [r["firstFrameMs"] for r in first]
    require(max(values) > 5 * min(values), "Historical first-use spread missing")
    summary = {"Starline": {"firstUseMs": values, "result": "same-build startup variation"}}
    for key, display in [("Lightwell", "Lightwell"), ("Sandbox", "Sponza")]:
        result = scene[key]["after"]
        summary[display] = {"steady60Misses": result["SteadyOver60Hz"], "p99Ms": result["Frame99"],
                            "p99Within120Hz": result["Frame99"] <= 1000/120,
                            "cuts": result["Cuts"], "cutsOver60Hz": result["CutsOver60Hz"],
                            "slowestCutMs": result["CutMax"]}
    require(summary["Sponza"]["cutsOver60Hz"] == summary["Sponza"]["cuts"] == 6 and
            summary["Sponza"]["steady60Misses"] == 0 and not summary["Sponza"]["p99Within120Hz"] and
            summary["Lightwell"]["p99Within120Hz"] and summary["Lightwell"]["slowestCutMs"] > 1000/120,
            "Historical deadline classifications changed")
    return summary


def controls(real, policy):
    results = {}
    original = identity(real)
    def synthetic(delta):
        example = copy.deepcopy(real)
        example["id"] = uuid.uuid4().hex
        for row in example["runs"]:
            row["id"] = uuid.uuid4().hex
            if row["side"] == "candidate":
                row["metrics"]["intervalP99Ms"] += delta
        return example
    slow = synthetic(5)
    results["unchanged"] = compare(real, policy)["status"]
    results["slow"] = compare(slow, policy)["status"]
    results["reusedSeries"] = compare(slow, policy, slow)["status"]
    results["persistent"] = compare(slow, policy, synthetic(5))["status"]
    results["transient"] = compare(slow, policy, synthetic(0))["status"]
    slow["context"]["driver"] = "different"
    results["wrongDriver"] = compare(slow, policy)["status"]
    changed = synthetic(0)
    changed["runs"].pop()
    results["partial"] = compare(changed, policy)["status"]
    changed["runs"][2]["outcome"] = {"world": "bad"}
    results["wrongWorld"] = compare(changed, policy)["status"]
    require(results == dict(unchanged="within", slow="repeat", reusedSeries="inconclusive",
            persistent="blocked", transient="within", wrongDriver="inconclusive",
            partial="inconclusive", wrongWorld="failed") and identity(real) == original, str(results))
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("calibration", type=Path)
    parser.add_argument("policy", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--out", type=Path, default=Path("out"))
    args = parser.parse_args()
    base = args.calibration.parent
    evidence = load(args.calibration)
    policy = load(args.policy)
    require(identity(evidence) == policy["calibration"], "Policy calibrated on other observations")
    for item in evidence["firstUse"] + evidence["runs"]:
        desc = item["details"]
        path = base / desc["path"]
        require(path.resolve().parent == base.resolve() and digest(path / "Frames.csv") == desc["frameHash"]
                and digest(path / "Player.log") == desc["logHash"] and digest(path / "Finish.png") == item["outcome"]["image"]
                and load(path / "Process.json") == desc["process"], "Source observations changed")
    report = {"historical": historical(args.out / "Logs", args.out / "Benchmarks"),
              "syntheticControls": controls(evidence, policy), "policy": identity(policy),
              "warmMedians": {key: statistics.median(r["metrics"][key] for r in evidence["runs"])
                              for key in policy["metrics"]}}
    save(args.output, report)
    print(report)


if __name__ == "__main__":
    main()
