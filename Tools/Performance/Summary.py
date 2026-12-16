"""Keep a compact, portable milestone record with the exact comparison policy."""
import argparse
from pathlib import Path
from measurements import compare, identity, load, save


def compact(data):
    records = []
    for trial in data.get("firstUse", []) + data["runs"]:
        fields = trial.get("details", {})
        records.append(dict(side=trial["side"], metrics=trial.get("metrics"),
            misses={k: v for k, v in fields.get("steadyIntervalMs", {}).items() if k.startswith("over")},
            cacheBytes=fields.get("cacheBytes"), pipelineHits=fields.get("pipelineHits")))
    return {"seriesId": data["id"], "startedUtc": data.get("startedUtc"),
            "privateCachePreparations": len(data.get("firstUse", [])), "observations": records}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("milestone")
    parser.add_argument("series", type=Path)
    parser.add_argument("policy", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--repeat", type=Path)
    args = parser.parse_args()
    policy, data = load(args.policy), load(args.series)
    repeat = load(args.repeat) if args.repeat else None
    verdict = compare(data, policy, repeat)
    if verdict["status"] != "within":
        parser.error(f"No verified milestone for {verdict['status']} measurements")
    record = {"schema": 1, "milestone": args.milestone, "builds": data["builds"],
              "policy": policy, "comparison": verdict, "measurements": [compact(data)]}
    if repeat:
        record["measurements"].append(compact(repeat))
    save(args.output, record)
    print("Saved", args.output, identity(record))


if __name__ == "__main__":
    main()
