"""Run bounded, serial renderer checks in private directories with flushed pipeline records."""

import argparse
from collections import Counter
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def inspect_jobs(path, workers):
    """Check original job IDs, matched thread exits, worker limits and shader sets."""
    gpu = None
    batches = jobs = peak = size = 0
    active, completed, sets = {}, {}, []
    kinds = Counter()

    def finish():
        require(not active, f"Unfinished pipeline jobs {active} in {path}")
        require(len(completed) == size, f"Incomplete pipeline batch in {path}")
        if size:
            sets.append([completed[i] for i in range(size)])

    with path.open(encoding="utf-8", newline="") as stream:
        for index, row in enumerate(csv.reader(stream, delimiter="\t"), 1):
            where = f"{path} row {index}"
            require(len(row) in (4, 8), f"Truncated event at {where}")
            event, batch, item, thread = row[:4]
            key = int(item)
            if event == "batch":
                finish()
                batches += 1
                require(len(row) == 8 and int(batch) == batches and int(thread) == workers and 0 < key <= 65536,
                        f"Unexpected configuration at {where}")
                require(re.fullmatch(r"[a-f0-9]{32}", row[7]), f"Invalid cache ID at {where}")
                adapter = dict(zip(("vendor", "device", "driver", "cacheId"), row[4:], strict=True))
                gpu = gpu or adapter
                require(gpu == adapter, f"Adapter changed at {where}")
                size = key
                completed.clear()
                continue
            require(int(batch) == batches and 0 <= key < size and thread, f"Invalid job at {where}")
            if event == "start":
                require(len(row) == 8 and key not in active and key not in completed, f"Duplicate job at {where}")
                kind, label, first, second = row[4:]
                require(kind in ("graphics", "compute") and label and int(first, 16) != 0 and
                        (kind != "compute" or int(second, 16) == 0), f"Invalid shader metadata at {where}")
                require(all(worker != thread for worker, _ in active.values()), f"Overlapping thread at {where}")
                active[key] = (thread, row[4:])
                jobs += 1
                kinds[kind] += 1
                peak = max(peak, len(active))
                require(peak <= workers, f"Exceeded worker count at {where}")
            else:
                require(event == "finish" and len(row) == 4 and key in active and active[key][0] == thread,
                        f"Unexpected completion at {where}")
                completed[key] = active.pop(key)[1]
    finish()
    require(batches >= 4 and kinds["compute"] and kinds["graphics"], f"Missing coverage in {path}")
    signature = hashlib.sha256(json.dumps(sets, separators=(",", ":")).encode()).hexdigest()
    return dict(adapter=gpu, batches=batches, jobs=jobs, kinds=dict(kinds), peak=peak, shaderSet=signature)


def check_output(case, text):
    require(not re.search(r"VUID-|Validation Error|Unhandled exception", text, re.I),
            f"Graphics diagnostics reported a failure in {case}")
    if case == "pressure":
        matches = re.findall(r"Memory pressure: (\d+) refusals, (\d+) acceleration storage, cache ([01]), "
                             r"all captures matched", text)
        require(len(matches) == 4 and all(int(row[0]) > 0 for row in matches) and
                sum(int(row[2]) for row in matches) == 1, "Missing pressure comparisons")
        return {"refusals": sum(int(row[0]) for row in matches)}
    markers = dict(spotlights="Spotlight renderers released", traversal="3072 hits and 1024 misses",
                   restart="Headless device restart restored two camera handles and identical game output",
                   headless="frames with resize, selection, replacement and inset",
                   viewports="moving game frames byte-identical with 2 extra cameras")
    require(markers[case] in text, f"Missing result in {case}")
    if case == "spotlights":
        require(text.count("Spotlight path ") == 4, "Missing spotlight case")
    return {}

def run(program, root):
    root.mkdir(parents=True, exist_ok=False)
    files = [program, *(p for p in (program.with_suffix(".map"), program.with_name("SDL3.dll")) if p.exists())]
    inputs = {str(f): digest(f) for f in files}
    (root / "Inputs.json").write_text(json.dumps(inputs, indent=2), encoding="utf-8")
    runs, shaders = [], {}
    adapter = None

    def launch(case, workers=0, cache="local", repeat=False):
        nonlocal adapter
        index = len(runs)+1
        label = f"{case}-{workers}-{cache}"
        folder = root / label
        if not repeat:
            folder.mkdir()
        args = ["--inspect-pipelines", case, str(workers), cache] if workers else ["--check-" + case]
        env = dict(os.environ, VK_LAYER_VALIDATE_SYNC="1")
        if case in ("pressure", "viewports"):
            env.pop("SDL_VIDEO_DRIVER", None)
        else:
            env["SDL_VIDEO_DRIVER"] = "invalid-driver"
        log = folder / ("Repeat.log" if repeat else "Run.log")
        print(f"{index}: {label} {'warm' if repeat else 'fresh'}", flush=True)
        started = time.monotonic()
        with log.open("xb") as stream:
            result = subprocess.run([program, *args], cwd=folder, env=env, stdin=subprocess.DEVNULL,
                                    stdout=stream, stderr=subprocess.STDOUT, timeout=540, check=False)
        elapsed = time.monotonic()-started
        require(result.returncode == 0, f"Exit {result.returncode} in {log}")
        text = log.read_text(encoding="utf-8", errors="replace")
        row = dict(case=case, workers=workers, cache=cache, repeat=repeat, seconds=elapsed,
                   log=str(log.relative_to(root)), **check_output(case, text))
        if case == "pressure":
            matches = re.findall(r"Shared sky overlap (\d+) bytes, cold library threshold (\d+) bytes, "
                                 r"two full views (\d+) bytes", text)
            require(len(matches) == 1, "Missing shared environment allocation measurement")
            overlap, cold, views = map(int, matches[0])
            require(0 < overlap < views and f"requested > {overlap-1} bytes)" in text,
                    "Missing exact allocation boundary check")
            row.update(overlap=overlap, coldThreshold=cold, twoViews=views)
        trace = folder / "PipelineJobs.tsv"
        if workers:
            report = inspect_jobs(trace, workers)
            adapter = adapter or report["adapter"]
            require(adapter == report["adapter"], f"Adapter changed in {log}")
            expected = shaders.setdefault(case, report["shaderSet"])
            require(expected == report["shaderSet"], f"Different shaders or job order in {log}")
            row.update(report)
            caches = list(folder.rglob("*.cache"))
            require((cache == "local") == bool(caches), f"Unexpected on-disk cache state in {log}")
            row["localCache"] = {str(f.relative_to(folder)): digest(f) for f in caches}
        else:
            require(not trace.exists(), f"Unexpected job output in {log}")
        runs.append(row)
        with (root / "Runs.jsonl").open("a", encoding="utf-8") as file:
            file.write(json.dumps(row, allow_nan=False)+"\n")

    # Run the production defaults on both sides of the instrumented grid.
    for case in ("pressure", "spotlights"):
        launch(case)
    for count, cache in ((1, "off"), (3, "local"), (6, "off"), (6, "local"), (3, "off"), (1, "local")):
        for case in ("pressure", "spotlights"):
            launch(case, count, cache)
    for case in ("spotlights", "pressure"):
        launch(case, repeat=True)
    for case in ("traversal", "restart"):
        launch(case)
        launch(case, repeat=True)
    launch("headless")
    launch("viewports")
    require(inputs == {str(f): digest(f) for f in files}, "Input binaries changed during the series")
    summary = dict(launches=len(runs), shaders=shaders, adapter=adapter,
                   jobs=sum(r.get("jobs", 0) for r in runs),
                   refusals=sum(r.get("refusals", 0) for r in runs), runs=runs)
    with (root / "Report.json").open("x", encoding="utf-8") as file:
        json.dump(summary, file, indent=2, allow_nan=False)
        file.write("\n")
    print(f"Verified {len(runs)} launches with {summary['jobs']} recorded jobs, "
          f"{summary['refusals']} deliberate allocation refusals")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--program", type=Path, required=True, help="Trusted CosmicStandardTests executable")
    parser.add_argument("--output", type=Path, required=True, help="New results directory")
    args = parser.parse_args()
    run(args.program.resolve(strict=True), args.output.resolve())
