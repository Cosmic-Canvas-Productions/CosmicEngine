"""Run isolated gameplay comparisons. Keep the executable, inputs and raw timing rows identifiable."""
import argparse
import hashlib
from pathlib import Path
import platform
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools/Performance"))
from measurements import digest, require, save, summarize

MODES = ("dense", "sparse", "variants", "churn")
COLUMNS = ("changes", "systems", "extraction", "hierarchy", "total")
PROBE = ROOT / "out/Build/win-x64/GameplayStudy/Release/CosmicGameplayStudy.exe"


def cases(suite):
    if suite == "hierarchy":
        for count in (10000, 100000):
            for mode in MODES:
                configs = [("pools4", "cosmic"), ("indexed4", "cosmic"), ("indexed4", "flecs")]
                if mode == "variants":
                    configs += [("shared4", "cosmic"), ("shared4", "flecs")]
                yield count, mode, configs
    elif suite == "binding":
        for count in (10000, 100000):
            for mode in MODES:
                yield count, mode, [(store, graph) for store in ("pools4", "indexed4")
                                    for graph in ("cosmic", "bound")]
    elif suite == "simulation":
        for count in (10000, 100000, 1000000):
            for mode in MODES:
                backends = ["pools", "indexed", "pools4", "indexed4"]
                if mode == "variants":
                    backends += ["shared", "shared4"]
                yield count, mode, [(s, "none") for s in backends]
    else:
        for count in (10000, 100000):
            for mode in MODES:
                yield count, mode, [("pools", "cosmic"), ("indexed", "cosmic"), ("indexed", "flecs")]


def inspect(path, count, warmup, ticks):
    rows = [line.split(",") for line in path.read_text(encoding="utf-8-sig").splitlines()]
    require(len(rows) == ticks + 1 and rows[0][0] == "verified" and len(rows[0]) == 9, "No verified result")
    require(all(row[0] == "tick" and len(row) == 10 for row in rows[1:]), "Missing tick evidence")
    _, signature, last, tick, setup, initial, warm, finish, tables = rows[0]
    require(int(tick) == warmup + ticks and int(last) > (1 << 53) + count, "ID or tick mismatch")
    values = {}
    for i, key in enumerate(COLUMNS, 1):
        col = [float(row[i]) for row in rows[1:]]
        values[key] = summarize(col, deadlines=(60, 120) if key == "total" else ())
    for row in rows[1:]:
        require(abs(sum(map(float, row[1:5])) - float(row[5])) < 0.000004, "Time accounting mismatch")
    changed = [int(row[6]) for row in rows[1:]]
    require(all(0 <= n <= count for n in changed), "Invalid change count")
    return dict(raw=path.name, sha256=digest(path), outcome=[signature, last, tick],
                changesHash=hashlib.sha256(str(changed).encode()).hexdigest(),
                setupMs=float(setup), privateBytes=int(warm)-int(initial), growthBytes=int(finish)-int(warm),
                tables=int(tables), timingMs=values, cppCalls=sum(int(row[8]) for row in rows[1:]),
                cppBytes=sum(int(row[9]) for row in rows[1:]), flecsCalls=sum(int(row[7]) for row in rows[1:]))


def main(args):
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,62}", args.name), "Use a simple new run name")
    require(1 <= args.repeats <= 8 and 1 <= args.warmup <= 100 and 1 <= args.ticks <= 500, "Bad repetitions")
    area = ROOT / "out/Benchmarks"
    require(not any(p.is_symlink() or p.is_junction() for p in (area, area.parent)), "Redirected output")
    dest = area / args.name
    exe = args.program.resolve(strict=True)
    require(exe.is_file(), "Missing study executable")
    dest.mkdir(parents=True, exist_ok=False)
    plan = dict(schema=1, suite=args.suite, cpu=platform.processor(), machine=platform.machine(),
                warmup=args.warmup, ticks=args.ticks, repeats=args.repeats,
                binary=digest(exe), harness=digest(__file__), compiler=args.compiler, revision=args.revision)
    save(dest / "Plan.json", plan)
    results = []
    for count, mode, configs in cases(args.suite):
        expected = None
        for r in range(args.repeats):
            for backend, graph in (reversed(configs) if r % 2 else configs):
                name = f"{count}-{mode}-{backend}-{graph}-{r}"
                path = dest / (name + ".csv")
                cmd = [exe, backend, "--scale", mode, str(count), str(args.warmup), str(args.ticks), graph]
                with path.open("xb") as output:
                    run = subprocess.run(cmd, stdout=output, stderr=subprocess.PIPE, timeout=300, cwd=dest)
                if run.returncode:
                    print(run.stderr.decode("utf-8", errors="replace")[-2000:], file=sys.stderr)
                    raise RuntimeError(f"Study failed {name} with {run.returncode}")
                observation = inspect(path, count, args.warmup, args.ticks)
                outcome = (observation["outcome"], observation["changesHash"])
                if expected is None:
                    expected = outcome
                require(expected == outcome, "Different state, lifetime or changed rows across implementations")
                observation.update(backend=backend, graph=graph, count=count, mode=mode, trial=r)
                results.append(observation)
                print(f"{name} {observation['timingMs']['total']['median']:.4f} ms, "
                      f"{observation['privateBytes'] / 1048576:.1f} MiB", flush=True)
    require(digest(exe) == plan["binary"], "Study executable changed")
    save(dest / "Results.json", dict(**plan, runs=results))
    print("Verified", len(results), "independent processes", len(results)*args.ticks, "measured ticks")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--program", type=Path, default=PROBE)
    parser.add_argument("--name", required=True)
    parser.add_argument("--revision", required=True)
    parser.add_argument("--compiler", default="MSVC Release")
    parser.add_argument("--suite", choices=["hierarchy", "simulation", "single", "binding"], required=True)
    parser.add_argument("--repeats", type=int, default=2)
    parser.add_argument("--warmup", type=int, default=10)
    parser.add_argument("--ticks", type=int, default=100)
    main(parser.parse_args())
