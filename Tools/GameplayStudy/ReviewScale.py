"""Reconstruct resource, timing, tick and identity evidence from a scale run."""
import argparse
import csv
from collections import defaultdict
from pathlib import Path
from statistics import median

from Scale import COLUMNS, cases, inspect
from measurements import load, require, save, summarize


def review(folder):
    data = load(folder / "Results.json")
    plan = load(folder / "Plan.json")
    require(plan == {k: v for k, v in data.items() if k != "runs"}, "Study plan changed")
    observations = iter(data["runs"])
    measurements = defaultdict(list)
    memory = defaultdict(list)
    expected_files = set()
    for count, mode, configurations in cases(plan["suite"]):
        expected = None
        for r in range(plan["repeats"]):
            for backend, graph in (reversed(configurations) if r % 2 else configurations):
                key = f"{count}-{mode}-{backend}-{graph}"
                path = folder / f"{key}-{r}.csv"
                expected_files.add(path.name)
                obs = inspect(path, count, plan["warmup"], plan["ticks"])
                obs.update(backend=backend, graph=graph, count=count, mode=mode, trial=r)
                require(obs == next(observations, None), f"Incorrect observation for {path.name}")
                outcome = (obs["outcome"], obs["changesHash"])
                if expected is None:
                    expected = outcome
                require(expected == outcome, f"Changed state at {key}")
                memory[key].append(obs)
                with path.open(encoding="utf-8-sig", newline="") as stream:
                    rows = csv.reader(stream)
                    next(rows)
                    measurements[key].extend(tuple(map(float, row[1:6])) for row in rows)
    require(next(observations, None) is None and expected_files == {p.name for p in folder.glob("*.csv")},
            "Missing or unexpected runs")
    result = {}
    for key, ticks in measurements.items():
        stats = {k: summarize(list(v), deadlines=(60, 120) if k == "total" else ())
                 for k, v in zip(COLUMNS, zip(*ticks), strict=True)}
        mem = memory[key]
        result[key] = dict(timingMs=stats, processMedians=[m["timingMs"]["total"]["median"] for m in mem],
                           cppCalls=sum(m["cppCalls"] for m in mem), flecsCalls=sum(m["flecsCalls"] for m in mem),
                           medianPrivateBytes=median(m["privateBytes"] for m in mem),
                           maxGrowthBytes=max(m["growthBytes"] for m in mem))
    return dict(plan=plan, cases=result, trials=len(expected_files),
                ticks=len(expected_files) * plan["ticks"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    summary = review(args.folder)
    save(args.output, summary)
    print("Verified", summary["trials"], "isolated runs and", summary["ticks"], "measured ticks")
