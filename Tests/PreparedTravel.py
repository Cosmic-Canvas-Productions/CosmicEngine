"""Recheck on-demand GPU retirement, preserved outcomes and complete crossing times."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
from measurements import columns, compare, digest, identity, load, require, save, summarize
from TelemetryTravel import check
from Travel import stages


def examine(path, run, history):
    observed = check(path, history, False)
    visits = observed["visits"]
    require(stages(path, visits) == run["metrics"] and
            all(run["details"].get(key) == value for key, value in observed.items()) and
            run["details"]["logHash"] == digest(path / "Player.log"),
            "Raw replay differs from saved observation")
    events = load(path / "Trace.json")["events"]
    frames = {int(e["frame"]): e["durationNs"] for e in events if e["kind"] == "frame"}
    require(len(frames) == observed["frames"], "Incomplete frame trace")
    labels = lambda name: [e for e in events if e.get("label") == name]
    complete = [v for v in visits if v["prepared"] == 2]
    retire = labels("retireBinding")
    require(len(retire) == len(complete), "A prepared level did not release its predecessor")
    for event, v in zip(retire, complete, strict=True):
        require(int(event["frame"]) in (v["frame"], v["frame"] + 1) and event["value"] <= 2 and
                event["world"] != v["worldId"], "Old frames survived beyond one successor")
    if run["side"] == "reference":
        require(not labels("streamStep") and not labels("preparedBinding"), "Baseline contains staged work")
    else:
        require(labels("streamStep") and len(labels("prepareSurface")) == len(visits) and
                len(labels("preparedSurface")) == len(visits), "Missing surface work or reuse")
        require(all(e["value"] <= 75 << 20 for e in labels("prepareSurface")), "Preparation exceeded allowance")
        for v in visits:
            require(sum(s["bytes"] for s in v["transferSteps"]) <= v["uploadBytes"] + (8 << 20),
                    "Repeated copy or oversized acceleration data")
        for stage in labels("prepareSurface"):
            scratch = [e for e in labels("layerScratch") if e["world"] == stage["world"]]
            require(len(scratch) <= 1 and sum(e["value"] for e in scratch) + stage["value"] <= 75 << 20,
                    "Surface tables and temporary pages exceeded the independent limit")
    return dict(visits=visits, frames=frames,
                release=[e["durationNs"] / 1e6 for e in retire],
                step=[e["durationNs"] / 1e6 for e in labels("streamStep")],
                stepBytes=[e["value"] for e in labels("streamStep")],
                scratch=[e["value"] for e in labels("layerScratch")])


def aggregate(trials):
    visits = [v for t in trials for v in t["visits"]]
    result = dict(crossings=len(visits), full=sum(v["prepared"] == 2 for v in visits),
                  partial=sum(v["prepared"] == 1 for v in visits),
                  overlapBytes=max(v["overlapBytes"] for v in visits),
                  stepMaxBytes=max((b for t in trials for b in t["stepBytes"]), default=0),
                  scratchMaxBytes=max((b for t in trials for b in t["scratch"]), default=0))
    def duration(key, values):
        if values:
            result[key] = summarize(values, deadlines=(60, 120))

    duration("activationMs", [v["activateNs"] / 1e6 for v in visits])
    duration("preparedActivationMs", [v["activateNs"] / 1e6 for v in visits if v["prepared"] == 2])
    duration("waitMs", [v["waitMs"] for v in visits])
    duration("blockingMs", [v["totalActivationMs"] + v["waitMs"] for v in visits])
    duration("preparationMs", [v["prepareNs"] / 1e6 for v in visits])
    duration("frameMs", [n / 1e6 for t in trials for n in t["frames"].values()])
    duration("crossingFrameMs", [t["frames"][v["frame"]] / 1e6 for t in trials for v in t["visits"]])
    duration("successorFrameMs", [t["frames"][v["frame"] + 1] / 1e6 for t in trials for v in t["visits"]])
    duration("stepMs", [ms for t in trials for ms in t["step"]])
    duration("retireMs", [ms for t in trials for ms in t["release"]])
    return result


def verify(folder, policy, history):
    evidence = load(folder / "Series.json")
    list(columns(evidence))
    verdict = compare(evidence, load(policy))
    require(verdict["status"] == "within", "Performance policy is unresolved")
    result = dict(schema=1, comparison=identity(verdict), series=identity(evidence))
    groups = {}
    require([r["side"] for r in evidence["firstUse"]] == ["reference", "candidate"], "Bad initial runs")
    for i, run in enumerate(evidence["firstUse"] + evidence["runs"]):
        side = run["side"]
        require(run["outcome"] == evidence["expected"], "Replay changed")
        sample = examine(folder / f"{i:02}-{side}", run, history)
        groups.setdefault(("cold" if i < 2 else "warm") + side.title(), []).append(sample)
    for name, samples in groups.items():
        result[name] = aggregate(samples)
        summary = result[name]
        print(name, "ready", summary["full"], "/", summary["crossings"],
              "activation ms", round(summary["activationMs"]["median"], 3),
              "blocking ms", round(summary["blockingMs"]["median"], 3),
              "frame p99 ms", round(summary["frameMs"]["p99"], 3))
    require(result["warmCandidate"]["full"] > 0, "No full retirement observed")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("policy", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--history", type=Path, default=Path("build"))
    args = parser.parse_args()
    save(args.output, verify(args.folder, args.policy, args.history))
