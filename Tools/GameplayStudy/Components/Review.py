"""Verify the component study's raw observations before summarizing a run."""

from __future__ import annotations

import argparse
import csv
import hashlib
import json
import statistics
from collections import Counter, defaultdict
from pathlib import Path

MODES = ("dense", "sparse", "variants", "churn")
STORES = ("pools", "indexed", "inherited")
ORDERS = ("012", "120", "201", "210", "102", "021")
PHASES = ("Change", "Update", "Publish")
HOST = ("PrepareNs", "DispatchNs", "CommitNs")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def rows(file):
    with file.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def digest(file):
    with file.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest().upper()


def summarize(base):
    records = rows(base / "Runs.csv")
    require(records and len(records) % 24 == 0, "Incomplete block")
    expected = {}
    groups = defaultdict(list)
    positions = Counter()
    plan = None
    for index, row in enumerate(records):
        require(int(row["Run"]) == index, "Missing or reordered process")
        folder = base / f"Run{index}"
        report = json.loads((folder / "Report.json").read_bytes())
        mode, store = int(row["Mode"]), int(row["Store"])
        workers = 1 + 3 * (store // 3)
        count, warm, ticks = (int(row[k]) for k in ("Actors", "Warmup", "Ticks"))
        order, block = row["Order"], int(row["Block"])
        require(0 <= mode < 4 and 0 <= store < 6 and order in ORDERS, f"Bad case {index}")
        require(int(order[index % 3]) == store % 3, f"Wrong rotation {index}")
        positions[block, order, mode, store] += 1
        history = report["History"]
        signature = (count, warm, ticks, bool(history), report["Frequency"])
        if plan is None:
            plan = signature
        require(plan == signature, "Different plans or timers in the same experiment")
        require(report["Source"] == {"Mode": mode, "Variant": store, "Count": count} and
                report["Destination"] == 3 * (store // 3) + (store + 1) % 3 and
                report["Objects"] == count * 2 + 1 and report["Scripts"] == count // (1, 64, 2, 1)[mode] + 1 and
                (report["Warmup"], report["Ticks"]) == (warm, ticks) and
                workers == int(row["Workers"]) and report["Audit"], f"Wrong game configuration {index}")
        require(row["World"] == report["End"] and row["Payload"] == report["Payload"] and
                digest(folder / "Yard.scene.json") == row["Scene"], f"Result mismatch {index}")
        state = (row["Scene"], report["Edit"], report["Mid"], report["End"], report["Payload"], report["SaveBytes"])
        require(expected.setdefault(mode, state) == state, f"Changed world or game state {index}")
        measured = report["Samples"][warm:]
        require(len(measured) == ticks and len(report["Repeat"]) == ticks // 2, "Missing samples")
        require(all(not report[k] for k in ("CallerBytes", "CallbackBytes", "RepeatCallbackBytes")) and
                all(x["Bytes"] == 0 for x in measured), f"Managed allocation {index}")
        require(all(t["Total"] > 0 and min(t["Native"].values()) >= 0 for t in measured), f"Invalid timer {index}")
        if history:
            require(len(history) == ticks and all(
                h["Tick"] == warm + 1 + i and h["Rows"] == h["Bindings"] == report["Scripts"] and
                0 <= h["Changes"] <= report["Scripts"] for i, h in enumerate(history)), f"Invalid profile {index}")
            changes = [h["Changes"] for h in history]
            require(expected.setdefault((mode, "changes"), changes) == changes, f"Changed write pattern {index}")
        groups[mode, workers, store % 3].append(report)

    blocks = 1 + max(k[0] for k in positions)
    orders = 1 + max(ORDERS.index(k[1]) for k in positions)
    require(orders in (1, 3, 6) and blocks * orders * 24 == len(records), "Incomplete rotation")
    for block in range(blocks):
        for order in ORDERS[:orders]:
            for mode in range(4):
                for store in range(6):
                    require(positions[block, order, mode, store] == 1, "Duplicate or missing observation")
    result = []
    for (mode, workers, store), reports in sorted(groups.items()):
        # Use the median of process medians as the typical tick. The tail
        # and over-budget count include every measured tick, including the
        # first one after a save. Warmup and the restore replay are separate.
        per_process = [r["Samples"][warm:] for r in reports]
        step = 1000 / reports[0]["Frequency"]
        medians = [statistics.median(x["Total"] for x in seq) * step for seq in per_process]
        samples = [x for seq in per_process for x in seq]
        raw = sorted(x["Total"] for x in samples)
        native = [x["Native"] for x in samples]
        median = statistics.median
        summary = dict(Mode=MODES[mode], Store=STORES[store], Workers=workers, Actors=count, Runs=len(reports),
                       Ticks=len(samples), TypicalMs=median(medians), FastestMedianMs=min(medians),
                       SlowestMedianMs=max(medians), P99Ms=raw[(99 * len(raw) - 1) // 100] * step,
                       MaxMs=raw[-1] * step, Over120Hz=sum(x * 120 > reports[0]["Frequency"] for x in raw),
                       NativeMs=median(sum(x[k] for k in PHASES) for x in native) / 1e6,
                       FlecsCalls=sum(x["Flecs"] for x in native), CppCalls=sum(x["Calls"] for x in native),
                       CppBytes=sum(x["Allocated"] for x in native),
                       Gen0=sum(r["MeasuredCollections"] for r in reports),
                       PrivateMiB=median(r["PrivateBytes"] for r in reports) / 2**20)
        for key in ("StartMs", "SaveMs", "StopMs"):
            summary[key] = median(r[key] for r in reports)
        # Restore time belongs to the destination store, not this source.
        sources = groups[mode, workers, (store + 2) % 3]
        summary["RestoreMs"] = median(r["RestoreMs"] for r in sources)
        for key in PHASES:
            summary[key + "Ms"] = median(x[key] for x in native) / 1e6
        if reports[0]["History"]:
            for key in HOST:
                summary[key[:-2] + "Ms"] = median(t[key] for r in reports for t in r["History"]) / 1e6
        result.append({k: round(v, 6) if isinstance(v, float) else v for k, v in summary.items()})
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    data = summarize(args.folder)
    with args.output.open("x", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=data[0].keys())
        writer.writeheader()
        writer.writerows(data)
    print(f"Checked {sum(r['Runs'] for r in data)} processes and {sum(r['Ticks'] for r in data)} measured ticks.")
