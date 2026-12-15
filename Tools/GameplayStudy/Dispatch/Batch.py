"""Time complete Switchyard batches and verify all native module rotations."""
from __future__ import annotations

import argparse
from collections import defaultdict
import csv
import hashlib
from itertools import permutations
from pathlib import Path
from statistics import median
import subprocess

MODULES = ("Systems", "Query", "Slots")
STEPS = 14672


def check(ok, what):
    if not ok:
        raise ValueError(what)


def digest(module):
    with module.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest().upper()


def collect(directory, trials):
    batches = defaultdict(list)
    per_trial = defaultdict(list)
    for trial in range(trials):
        with (directory/f"Batch{trial}.csv").open(encoding="utf-8-sig", newline="") as stream:
            rows = list(csv.DictReader(stream))
        check(len(rows)==216, "Missing batches")
        for group in range(12):
            for order, names in enumerate(permutations(MODULES)):
                for position, name in enumerate(names):
                    row = rows[group*18+order*3+position]
                    signature = tuple(int(row[x]) for x in ("Group","Order","Position","Ticks"))
                    check(signature == (group+1,order,position,STEPS) and row["Variant"]==name,
                          f"Unexpected rotation in trial {trial}")
                    elapsed = int(row["Nanoseconds"])
                    check(elapsed>0, "Invalid duration")
                    batches[name].append(elapsed/STEPS)
        for name in MODULES:
            per_trial[name].append(median(batches[name][-72:]))
    result = []
    for name in MODULES:
        values = sorted(batches[name])
        runs = per_trial[name]
        result.append(dict(Variant=name, Trials=len(runs), Batches=len(values), Ticks=len(values)*STEPS,
                           MedianNs=round(median(runs),3), FastestTrialNs=round(min(runs),3),
                           SlowestTrialNs=round(max(runs),3), MedianBatchNs=round(median(values),3),
                           P99BatchNs=round(values[(len(values)*99-1)//100],3)))
    return result


def write(path, rows):
    with path.open("x", encoding="utf-8", newline="") as stream:
        output = csv.DictWriter(stream, fieldnames=rows[0].keys())
        output.writeheader()
        output.writerows(rows)


def run(build, directory, trials):
    tool = build/"Release/CrossDispatch.exe"
    modules = [build/"shipping/Release/Switchyard.dll", build/"Release/SwitchyardQuery.dll",
               build/"Release/SwitchyardSlots.dll"]
    stamps = {module:digest(module) for module in [tool]+modules}
    directory.mkdir()
    write(directory/"Modules.csv",[dict(File=str(path),SHA256=value) for path,value in stamps.items()])
    for trial in range(trials):
        with (directory/f"Batch{trial}.csv").open("xb") as stream:
            subprocess.run([tool,*modules,"--batch"],check=True,stdout=stream,timeout=300)
    check(all(digest(file)==value for file,value in stamps.items()), "Module changed during timing")


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("summary", type=Path)
    parser.add_argument("--build", type=Path, help="Omit to review completed batches")
    parser.add_argument("--trials", type=int, default=6)
    args=parser.parse_args()
    check(1<=args.trials<=96, "Choose 1 to 96 trials")
    if args.build:
        run(args.build.resolve(),args.folder,args.trials)
    results=collect(args.folder,args.trials)
    write(args.summary,results)
    print("Validated",sum(r["Ticks"] for r in results),"timed ticks")
    for record in results:
        print(record["Variant"],record["MedianNs"],"ns per update")
