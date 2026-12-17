"""Compare the packed-slot WorkBatch and JobScheduler control in alternating pairs."""
import argparse
import csv
from pathlib import Path
from statistics import median

from measurements import digest, require, save, summarize

ROUNDS = 8
TICKS = 128
HASH = "4998783142752506661"
FLOORS = {"median": 15_000, "p99": 50_000}


def differences(pairs, metric):
    deltas = [row["pool"][metric] - row["batch"][metric] for row in pairs]
    center = median(deltas)
    mad = median(abs(n - center) for n in deltas)
    baseline = median(row["batch"][metric] for row in pairs)
    limit = max(FLOORS[metric], 0.1 * baseline, 2 * mad)
    return dict(referenceNs=baseline, deltaNs=center, madNs=mad, limitNs=limit, slower=center > limit)


def compare(path):
    report = dict(schema=1, slots=65536, finalHash=HASH, source=digest(path),
                  ticks=ROUNDS * TICKS * 4, workers={}, review=False)
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = csv.DictReader(stream)
        require(rows.fieldnames == ["Round", "Workers", "Mode", "Tick", "ElapsedNs", "Hash"], "Wrong fields")
        for workers in (1, 4):
            pairs = []
            for index in range(ROUNDS):
                pair = {}
                for mode in (("batch", "pool") if index % 2 == 0 else ("pool", "batch")):
                    ns = []
                    for tick in range(1, TICKS + 1):
                        r = next(rows, None)
                        require(r and None not in r and [r[k] for k in ("Round", "Workers", "Mode", "Tick", "Hash")] ==
                                [str(index), str(workers), mode, str(tick), HASH], "Missing, different or reordered tick")
                        require(r["ElapsedNs"] and r["ElapsedNs"].isdecimal(), "Missing or invalid timing")
                        ns.append(int(r["ElapsedNs"]))
                    pair[mode] = summarize(ns)
                    pair[mode]["misses"] = sum(n * 120 > 10**9 for n in ns)
                pairs.append(pair)
            metrics = {m: differences(pairs, m) for m in FLOORS}
            misses = sum(p[mode]["misses"] for p in pairs for mode in ("batch", "pool"))
            review = misses > 0 or any(m["slower"] for m in metrics.values())
            report["review"] |= review
            report["workers"][str(workers)] = dict(pairs=pairs, metrics=metrics, misses=misses)
        require(next(rows, None) is None, "Extra timing rows")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = compare(args.input)
    save(args.output, result)
    for count, group in result["workers"].items():
        print(count, "workers,", group["misses"], "misses,", group["metrics"])
    if result["review"]:
        raise SystemExit("Review paired changes or deadline misses")
