"""Compare matched component runs, including replay, identity and changed-row history."""

import argparse
import json
from collections import defaultdict
from pathlib import Path
from statistics import median

from Review import digest, require, rows, summarize

IDENTITY = ("Scene", "World", "Payload", "Mode", "Store", "Workers", "Actors", "Warmup", "Ticks")
WORLD = ("Source", "Destination", "Scripts", "Objects", "Warmup", "Ticks", "Frequency",
         "Edit", "Mid", "End", "Payload", "SaveBytes", "Audit")


def check_pair(left, right):
    a, b = (json.loads((p / "Report.json").read_bytes()) for p in (left, right))
    require(a["Audit"] and b["Audit"] and all(a[k] == b[k] for k in WORLD), f"State mismatch in {right}")
    require(digest(left / "Yard.scene.json") == digest(right / "Yard.scene.json"), f"Scene mismatch in {right}")
    require(len(a["History"]) == len(b["History"]), "Mismatched profile length")
    for x, y in zip(a["History"], b["History"], strict=True):
        require(all(x[k] == y[k] for k in ("Tick", "Bindings", "Rows", "Changes")), f"Profile mismatch in {right}")
    for item in (a, b):
        require(all(item[k] == 0 for k in ("CallerBytes", "CallbackBytes", "RepeatCallbackBytes")),
                f"Managed allocation in {left} or {right}")
        require(len(item["Samples"]) == item["Warmup"] + item["Ticks"] and
                len(item["Repeat"]) == item["Ticks"] // 2, "Missing steps")
    return a, b


def compare_single(pairs, *, profiled=True):
    """Review pairs for the same large case across fresh processes."""
    groups = {"control": [], "candidate": []}
    expected = None
    used = set()
    for before, after in pairs:
        for folder in (before, after):
            require(folder.resolve() not in used, "Repeated comparison directory")
            used.add(folder.resolve())
        pair = check_pair(before, after)
        for key, report in zip(groups, pair, strict=True):
            state = [report[k] for k in WORLD]
            if expected is None:
                expected = state
            require(expected == state, "Changed case or outcome across matched pairs")
            warm, ticks = report["Warmup"], report["Ticks"]
            measured, history = report["Samples"][warm:], report["History"]
            require(len(history) == (ticks if profiled else 0) and all(
                h["Tick"] == warm + 1 + i and h["Rows"] == h["Bindings"] == report["Scripts"] and
                0 <= h["Changes"] <= report["Scripts"] for i, h in enumerate(history)), "Incomplete history")
            require(all(x["Total"] > 0 and min(x["Native"].values()) >= 0 and x["Bytes"] == 0
                        for seq in (measured, report["Repeat"]) for x in seq), "Invalid tick or allocation")
            ms = [x["Total"] * 1000 / report["Frequency"] for x in measured]
            i = ms.index(max(ms))
            worst = dict(tick=warm+i+1, ms=ms[i], native=measured[i]["Native"])
            if profiled:
                worst["profile"] = history[i]
            groups[key].append(dict(median=median(ms), first=median(ms[:ticks//2]), second=median(ms[ticks//2:]),
                                    save=report["SaveMs"], restore=report["RestoreMs"],
                                    gen0=report["MeasuredCollections"], ms=ms, worst=worst,
                                    replayMaxMs=max(x["Total"] for x in report["Repeat"]) * 1000 / report["Frequency"],
                                    **{k[:-2]: median(t[k] for t in history) / 1e6
                                       for k in ("PrepareNs", "DispatchNs", "CommitNs") if profiled}))
    result = {}
    for key, processes in groups.items():
        values = sorted(t for p in processes for t in p.pop("ms"))
        result[key] = dict(processes=processes, medianMs=median(p["median"] for p in processes),
                           ticks=len(values), p99Ms=values[(99*len(values)-1)//100], maxMs=values[-1],
                           over60Hz=sum(t*60 > 1000 for t in values), over120Hz=sum(t*120 > 1000 for t in values),
                           gen0=sum(p["gen0"] for p in processes))
    return dict(schema=1, pairs=[[str(a), str(b)] for a, b in pairs], plan=dict(zip(WORLD, expected)), cases=result)


def compare(pairs):
    groups = defaultdict(list)
    plan = None
    used = set()
    for before, after in pairs:
        for folder in (before, after):
            require(folder.resolve() not in used, "Repeated comparison directory")
            used.add(folder.resolve())
        controls, candidates = (summarize(path) for path in (before, after))
        source, target = (rows(path / "Runs.csv") for path in (before, after))
        for a, b in zip(source, target, strict=True):
            require(all(a[k] == b[k] for k in IDENTITY), f"Plan or state mismatch in {after}")
            original, _ = check_pair(before / ("Run" + a["Run"]), after / ("Run" + b["Run"]))
            setup = (original["Warmup"], original["Ticks"], original["Frequency"], bool(original["History"]),
                     original["Source"]["Count"], len(source))
            if plan is None:
                plan = setup
            require(plan == setup, "Mismatched comparison parameters")
        for a, b in zip(controls, candidates, strict=True):
            key = "-".join(str(a[k]) for k in ("Mode", "Store", "Workers"))
            groups[key].append((a, b))
    result = {}
    for key, group in sorted(groups.items()):
        stats = {}
        for name, idx in (("control", 0), ("candidate", 1)):
            samples = [pair[idx] for pair in group]
            stats[name] = dict(medians={k: median(r[k] for r in samples) for k in samples[0]
                                         if k.endswith("Ms") or k == "PrivateMiB"},
                               totals={k: sum(r[k] for r in samples)
                                       for k in ("Ticks", "Runs", "Over120Hz", "Gen0", "CppCalls", "FlecsCalls")})
        result[key] = stats
    return dict(schema=1, pairs=[[str(a), str(b)] for a, b in pairs], plan=plan, cases=result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pair", type=Path, nargs=2, action="append", required=True, metavar=("BEFORE", "AFTER"))
    parser.add_argument("--output", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--single", action="store_true", help="Compare profiled case directories directly")
    mode.add_argument("--audit", action="store_true", help="Compare unprofiled audited cases directly")
    args = parser.parse_args()
    single = args.single or args.audit
    summary = compare_single(args.pair, profiled=args.single) if single else compare(args.pair)
    with args.output.open("x", encoding="utf-8") as file:
        json.dump(summary, file, indent=2, allow_nan=False)
        file.write("\n")
    print("Verified", 1 if single else len(summary["cases"]), "configurations with", len(args.pair), "matched blocks")
