"""Verify the synthetic workload and compare rotated modes without pooling worker counts."""
import argparse
import csv
from pathlib import Path
import statistics

from measurements import digest, require, save, summarize


def compare(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    modes = ["unbound", "counters", "detailed"]
    require(len(rows) == 6 * 2 * 3 * 128 and len({r["Hash"] for r in rows}) == 1, "Incomplete or different simulation")
    require(all(int(r["Slots"]) == 65536 for r in rows), "Different slot population")
    report = {"schema": 1, "slots": 65536, "finalHash": rows[0]["Hash"], "source": digest(path),
              "tickCount": len(rows), "workers": {}}
    for workers in ("1", "4"):
        groups = {}
        for mode in modes:
            timings = [r for r in rows if r["Workers"] == workers and r["Capture"] == mode]
            require([(int(r["Round"]), int(r["Tick"])) for r in timings] ==
                    [(i, t) for i in range(6) for t in range(17, 145)], "Incomplete timing rounds")
            durations = [int(r["ElapsedNs"]) for r in timings]
            rounds = [statistics.median(durations[i:i + 128]) for i in range(0, len(durations), 128)]
            stats = summarize(durations)
            stats.update(over120Hz=sum(n * 120 > 10**9 for n in durations), mediansNs=rounds)
            if mode != "unbound":
                stats["pairedDeltaNs"] = statistics.median(a - b for a, b in zip(rounds, groups["unbound"]["mediansNs"]))
            groups[mode] = stats
            print(f"{workers} workers {mode:8} {stats['median']} ns median, {stats['p99']} ns p99, "
                  f"{stats['over120Hz']} missed, {stats.get('pairedDeltaNs', 0):+} ns vs unbound")
        report["workers"][workers] = groups
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    save(args.output, compare(args.input))
