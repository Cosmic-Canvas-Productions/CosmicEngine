"""Inspect Starline startup with independent application caches and an untouched system cache."""
import argparse
import csv
import os
from pathlib import Path
import platform
import re
import shutil
import time

from measurements import digest, identity, load, require, save, summarize
# Load the engine adapter before Starline exposes its separate game checks.
from Trace import sequence, summary
from Starline import ROOT, payload, run_player, sample


def pipeline_jobs(trace, setup, pipeline, log):
    """Validate a single startup compilation on a complete Player trace."""
    def inside(outer, inner):
        delta = inner["atNs"] - outer["atNs"]
        return 0 <= delta and delta + inner["durationNs"] <= outer["durationNs"]

    events = trace["events"]
    jobs = [e for e in events if e["kind"] == "pipelineJob"]
    batches = [e for e in events if e["kind"] == "batch" and inside(pipeline, e)]
    require(inside(setup, pipeline) and len(batches) == 1, "Missing or ambiguous pipeline batch")
    batch = batches[0]
    require(jobs and all(inside(batch, e) and e.get("label") and
            e["label"] not in {"compute", "graphics"} and e["value"] > 0 for e in jobs), "Unattributed pipeline work")

    # WorkBatch recorded its job count. JobScheduler.parallelFor records
    # dynamic lanes, each of which can compile multiple programs.
    lanes = batch.get("label") == "frame"
    require(lanes or (not batch.get("label") and batch["value"] == len(jobs)), "Incomplete pipeline batch")
    counters = [c for c in trace.get("counters", []) if c["kind"] == "pipelineJob"]
    if "counters" in trace or (lanes and "schema" in trace):
        require(len(counters) == 1 and sequence(counters[0]["count"]) == len(jobs)
                and not sequence(counters[0]["failures"]),
                "Incomplete pipeline job trace")

    # The cache report also counts pipelines outside this batch. Use the
    # batch's own log or trace counter when its value describes lanes.
    lines = [line for line in log.splitlines() if line.startswith("Startup pipelines")]
    workers = batch["value"] if lanes else None
    if lines:
        match = re.fullmatch(r"Startup pipelines ([1-9][0-9]*) jobs, ([1-9][0-9]*) workers, "
                             r"([0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?) ms elapsed", lines[0])
        require(len(lines) == 1 and match and int(match[1]) == len(jobs), "Inconsistent pipeline job report")
        require(not lanes or workers == int(match[2]), "Inconsistent pipeline worker report")
        workers = int(match[2])
        # PipelineBatch::finish times execute(), including the scheduler
        # batch, inside the pipeline span. Allow clock and print rounding.
        upper = pipeline["durationNs"] / 1e6
        tolerance = max(0.01, upper * 1e-5)
        require(batch["durationNs"] / 1e6 - tolerance <= float(match[3]) <= upper + tolerance,
                "Inconsistent pipeline elapsed time")
    require(not lanes or lines or counters, "Missing pipeline job count")
    if workers is not None:
        # A helper can fail to start or have no work before the caller
        # finishes. The actual thread count is only a lower bound.
        require(len({e["thread"] for e in jobs}) <= workers <= min(len(jobs), pipeline["value"] or 6),
                "Invalid pipeline worker count")
    return jobs


def pipeline_memory(trace, setup, pipeline):
    """Keep process-local driver estimates distinct from allocator charges."""
    names = ("beforePipelines", "afterPipelines")
    kinds = ("driverLocal", "driverBudget")
    samples = {}
    for event in trace["events"]:
        label, kind = event.get("label"), event["kind"]
        if label not in names or kind not in kinds:
            continue
        stamp = event["atNs"]
        at_edge = (stamp <= pipeline["atNs"] if label == names[0] else
                   stamp >= pipeline["atNs"] + pipeline["durationNs"])
        require(at_edge and setup["atNs"] <= stamp <= setup["atNs"] + setup["durationNs"],
                "Driver sample outside the pipeline boundary")
        key = (label, kind)
        require(key not in samples and type(event.get("value")) is int and event["value"] >= 0,
                "Duplicate or invalid pipeline memory sample")
        samples[key] = event["value"]
    if not samples:
        return None  # Older traces and devices without a heap budget.
    require(len(samples) == len(names) * len(kinds), "Incomplete pipeline memory measurements")
    return {name: {kind: samples[name, kind] for kind in kinds} for name in names}


def inspect(folder):
    log = (folder / "Player.log").read_text(encoding="utf-8-sig", errors="replace")
    for marker in ("Tracing: Vulkan ray queries", "Viewport: 1920 x 1080",
                   "Starline frames=8 ticks=32 retries=0 droppedTicks=0", "Managed fixed callback bytes=0",
                   "Headless replay matched all 315 world matrices at tick 32"):
        require(marker in log, f"Missing {marker}")
    require(not re.search(r"Validation errors:|VUID-|Validation Error", log), "Unexpected validation")
    trace = load(folder / "Trace.json")
    result = summary(trace)
    require(result["completeHistory"] and not result["failedEvents"] and not trace["enabled"], "Invalid trace")
    events = trace["events"]

    def group(kind):
        return [event for event in events if event["kind"] == kind]

    def ms(row):
        return row["durationNs"] / 1e6

    with (folder / "Frames.csv").open(newline="", encoding="utf-8-sig") as file:
        frames = list(csv.DictReader(file))
    require([int(r["Frame"]) for r in frames] == list(range(1, 9)) and
            len(group("gpuFrame")) == len(group("frame")) == 8 and len(group("fixed")) == 32,
            "Incomplete frame sequence")
    setup, = group("rendererSetup")
    pipeline, = group("pipeline")
    jobs = pipeline_jobs(trace, setup, pipeline, log)
    stages = {e["label"]: ms(e) for e in group("renderStage")}
    require(len(stages) == len(group("renderStage")) and
            set(stages) >= {"device", "staticUpload", "displayTables", "materials", "rayScene"},
            "Missing startup measurements")
    job_times = [dict(job=e["label"], shaderBytes=e["value"], thread=e["thread"],
                      startMs=(e["atNs"] - pipeline["atNs"]) / 1e6, elapsedMs=ms(e))
                 for e in sorted(jobs, key=lambda e: e["atNs"])]
    # Driver feedback covers all pipelines. The trace's batch records the
    # explicitly queued subset. Concurrent driver calls overlap on the clock.
    return dict(gpu=sample(log, r"Vulkan: ([^\r\n]+)"), driver=sample(log, r"Benchmark driver: ([^\r\n]+)"),
                image=digest(folder / "Finish.png"), world=sample(log, r"Starline frames=.* world=([0-9a-f]+)"),
                audio=sample(log, r"Audio ticks=32 hash=([0-9a-f]+)"), ui=sample(log, r"Game UI tick=32 hash=([0-9a-f]+)"),
                cacheBytes=int(sample(log, r"Pipeline cache (\d+) bytes loaded")),
                hits=int(sample(log, r"(\d+) application hits across")),
                reported=int(sample(log, r"across (\d+) reported /")), total=int(sample(log, r"reported / (\d+) pipelines")),
                driverTotalMs=float(sample(log, r"([0-9.]+) ms driver time")),
                firstSubmitMs=float(sample(log, r"First frame submitted elapsedMs=([0-9.]+)")),
                initializationMs=float(sample(log, r"Renderer ready initializationMs=([0-9.]+)")),
                setupMs=ms(setup), pipelineWallMs=ms(pipeline), stagesMs=stages, batchJobs=job_times,
                pipelineMemoryBytes=pipeline_memory(trace, setup, pipeline),
                trace=digest(folder / "Trace.json"), log=digest(folder / "Player.log"), process=load(folder / "Process.json"))


def run(args):
    area = ROOT / "out" / "Benchmarks"
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,62}", args.name), "Use a simple new run name")
    require(not any(p.is_symlink() or p.is_junction() for p in (area, area.parent)), "Redirected output")
    require(shutil.disk_usage(ROOT).free > (1 << 30), "Allow 1 GiB free for this operation")
    dest = area / args.name
    player = args.player.resolve(strict=True)
    binary, sources = payload(player)
    sources.pop("replay")  # Eight frames of idle controls, no replay file.
    env = dict(os.environ, SDL_VIDEO_DRIVER="invalid-driver", SDL_AUDIO_DRIVER="cosmic-missing-driver")
    flags = ["--size", "1920x1080", "--frames", "8", "--no-checkpoints", "--verify", "--diagnostics"]
    plan = dict(schema=1, revision=args.revision, sha256=binary, inputs=identity(sources), cpu=platform.processor(),
                logicalCpus=os.cpu_count(), os=platform.platform(), validation=False, presentation="offscreen",
                flags=flags, instrumentation="diagnostics, trace, benchmark-csv", configuration="Release",
                startedUtc=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), harness=digest(__file__),
                order=["A", "B", "B", "A", "A", "B"], systemCaches="untouched")
    dest.mkdir(parents=True, exist_ok=False)
    save(dest / "Plan.json", plan)
    observations = []
    for i, cache in enumerate(plan["order"]):
        folder = dest / f"{i:02}-{cache}"
        folder.mkdir()
        command = [player / "Play.exe", *flags, "--trace", folder / "Trace.json",
                   "--benchmark-csv", folder / "Frames.csv", "--capture", folder / "Finish.png",
                   "--pipeline-cache", dest / ("cache-" + cache)]
        with (folder / "Player.log").open("xb") as log:
            code = run_player(command, output=log, cwd=folder, env=env, usage=folder / "Process.json")
        require(code == 0, f"Player exited with {code} at {folder.name}")
        row = inspect(folder)
        require((row["cacheBytes"] == 0) == (i < 2), "Unexpected application cache state")
        if observations:
            require(all(row[k] == observations[0][k] for k in ("gpu", "driver", "world", "audio", "ui", "image")),
                    "Device or game output changed")
            jobs = lambda item: sorted((j["job"], j["shaderBytes"]) for j in item["batchJobs"])
            require(jobs(row) == jobs(observations[0]), "Pipeline batch changed")
        observations.append(row)
        save(folder / "Observation.json", row)
        print(folder.name, row["firstSubmitMs"], row["pipelineWallMs"], row["hits"], flush=True)
    require(payload(player)[0] == binary, "Player changed")
    result = dict(plan, observations=observations,
                  warm={key: summarize([r[key] for r in observations[2:]]) for key in
                        ("firstSubmitMs", "setupMs", "pipelineWallMs", "driverTotalMs")})
    save(dest / "Summary.json", result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--player", required=True, type=Path, help="Trusted Release export of Starline")
    parser.add_argument("--revision", required=True)
    parser.add_argument("--name", required=True)
    run(parser.parse_args())
