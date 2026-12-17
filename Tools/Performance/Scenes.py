"""Paired Lightwell and Sponza tours on a Windows desktop with immediate presentation."""
import argparse
import csv
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import time

from measurements import digest, identity, order, record, require, save, series, summarize

ROOT = Path(__file__).resolve().parents[2]
PROGRAMS = {"Sponza": "Release/CosmicSandbox.exe", "Lightwell": "GalleryDemo/Release/CosmicLightwell.exe"}


def inputs(program, scene):
    folder = program.parent
    files = ["Display.clut"]
    if scene == "Lightwell":
        files.append("Gallery.level")
    else:
        files += ["Sponza.cscene", "Sponza.ctail", "Sponza.ccards", "Sponza.cbvh", "Kloppenheim.cibl"]
        if any((p / "Assets/Sponza.cbc7").is_file() for p in (folder, folder.parent)):
            files.append("Sponza.cbc7")
    result = {}
    for name in files:
        paths = [p / "Assets" / name for p in (folder, folder.parent)]
        path = next((p for p in paths if p.is_file()), None)
        require(path is not None, f"Missing {name}")
        result[name] = digest(path)
    return result


def read_tour(folder, scene):
    with (folder / "Frames.csv").open(newline="", encoding="utf-8-sig") as file:
        frames = list(csv.DictReader(file))
    require([int(r["Frame"]) for r in frames] == list(range(1, 366)), "Incomplete frame CSV")
    warm = [r for r in frames if r["Phase"] == "steady"]
    cuts = [r for r in frames if r["Phase"] == "cut"]
    expected = [181, 361] if scene == "Sponza" else [121, 241, 361]
    require([int(r["Frame"]) for r in cuts] == expected and len(warm) == 357 - len(expected),
            "Wrong cut locations or steady range")
    fields = ("FrameMs", "IntervalMs", "GpuMs", "SceneMs", "cosmic.gather", "cosmic.directLight")
    def stats(rows, key):
        return summarize([float(r[key]) for r in rows], deadlines=(60, 120) if key in fields[:3] else ())

    steady = {k: stats(warm, k) for k in fields}
    crossing = {k: stats(cuts, k) for k in fields}
    metrics = dict(steadyMedianMs=steady["FrameMs"]["median"], steadyP99Ms=steady["FrameMs"]["p99"],
                   gpuP99Ms=steady["GpuMs"]["p99"], cutMaxMs=crossing["FrameMs"]["max"])
    return metrics, {"steady": steady, "cuts": crossing, "cutFrames": expected,
                     "steadyIntervalMs": steady["IntervalMs"], "frameHash": digest(folder / "Frames.csv"),
                     "path": folder.name, "timeline": identity([r["Phase"] for r in frames])}


def execute(program, flags, folder):
    folder.mkdir()
    with (folder / "Run.log").open("xb") as log:
        done = subprocess.run([program, *flags], cwd=folder, stdout=log, stderr=subprocess.STDOUT, timeout=180)
    text = (folder / "Run.log").read_text(encoding="utf-8-sig", errors="replace")
    require(done.returncode == 0 and not re.search(r"VUID-|^Validation errors: [1-9]", text, re.M),
            f"Workload failed in {folder}")
    return text


def extract(text, pattern):
    match = re.search(pattern, text, re.M)
    require(match, f"Missing measurement {pattern}")
    return match.group(1).strip()


def options(scene, variant, check):
    if scene == "Lightwell":
        require(variant == "uniform", "Lightwell uses the board defaults")
        return ["--benchmark", "--frames", "126"] if check else []
    flags = ["--tour", "--fps", "30", "--quality", "high", "--meter", "auto", "--fog", ".003",
             "--cut-sampling", "uniform" if variant == "uniform" else "adaptive"]
    if variant == "scaled":
        flags += ["--render-scale", ".75"]
    if check:
        flags += ["--offscreen", "--first-frame", "174", "--frames", "13"]
    return flags


def run(args):
    area = ROOT / "out" / "Benchmarks"
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,62}", args.name), "Use a simple new run name")
    require(not any(p.is_symlink() or p.is_junction() for p in (area, area.parent)), "Redirected output")
    require(shutil.disk_usage(ROOT).free > (1 << 30), "Allow 1 GiB free")
    dest = area / args.name
    scene, variant = args.scene, args.variant
    settings = options(scene, variant, False)
    paths = dict(reference=args.reference, candidate=args.candidate or args.reference)
    programs = {k: (v / PROGRAMS[scene]).resolve(strict=True) for k, v in paths.items()}
    files = inputs(programs["reference"], scene)
    builds = {}
    for side, program in programs.items():
        revision = args.candidate_revision if args.candidate and side == "candidate" else args.reference_revision
        require(revision and inputs(program, scene) == files, "Missing revision or mismatched assets")
        builds[side] = dict(revision=revision, sha256=digest(program))
    hardware = dict(cpu=platform.processor(), logicalCpus=os.cpu_count(), os=platform.platform())
    common = ["--size", "1920x1080", "--present", "immediate", "--frames", "365"]
    context = dict(hardware=hardware, configuration="Release", workers="Engine defaults", presentation="immediate",
                   cache="separate warmed application caches", resolution="1920x1080", inputs=files,
                   quality=variant, arguments=common + settings, instrumentation="benchmark-csv",
                   validation=False, harness=digest(__file__))
    expected = {}
    data = series(scene, args.pairs, context, builds, expected)
    data.update(firstUse=[], startedUtc=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()))
    dest.mkdir(parents=True, exist_ok=False)
    save(dest / "Plan.json", data)
    try:
        # Private first use is excluded from warmed comparisons. Keep validation
        # and a deterministic crossing image separate from the speed trials.
        for index, side in enumerate([*programs, *order(args.pairs)]):
            folder = dest / f"{index:02}-{side}"
            invocation = common + settings + ["--pipeline-cache", dest / (side + "-cache"),
                                                "--benchmark-csv", folder / "Frames.csv"]
            text = execute(programs[side], invocation, folder)
            metrics, details = read_tour(folder, scene)
            gpu = extract(text, r"^Vulkan: (.+)")
            driver = extract(text, r"^Benchmark driver: (.+)")
            require("Presentation: immediate" in text and "Viewport: 1920 x 1080" in text and
                    "Tracing: Vulkan ray queries" in text, "Different graphics configuration")
            target = "uniform" if variant == "uniform" else "adaptive"
            require(f"Indirect sampling: adaptive, cuts {target}" in text, "Unexpected sampling mode")
            details.update(cacheBytes=int(extract(text, r"Pipeline cache (\d+) bytes loaded")),
                           pipelineHits=int(extract(text, r"(\d+) application hits across")),
                           logHash=digest(folder / "Run.log"))
            require((details["cacheBytes"] == 0) == (index < 2), "Unexpected pipeline cache state")
            if index == 0:
                context.update(driver=driver)
                hardware.update(gpu=gpu)
                expected.update(timeline=details["timeline"])
            require((gpu, driver, details["timeline"]) == (hardware["gpu"], context["driver"], expected["timeline"]),
                    "Graphics hardware or timeline changed")
            if index < 2:
                observation = dict(side=side, metrics=metrics, details=details)
                data["firstUse"].append(observation)
            else:
                record(data, side, metrics, dict(expected), details)
                observation = data["runs"][-1]
            save(folder / "Observation.json", observation)
            print(folder.name, metrics, "cut frames", details["cuts"]["FrameMs"]["samples"], flush=True)
        for side, exe in programs.items():
            folder = dest / ("image-" + side)
            flags = ["--size", "480x270", "--validation", "--inset", "--capture", folder / "Crossing.png",
                     "--pipeline-cache", dest / (side + "-cache"), *options(scene, variant, True)]
            text = execute(exe, flags, folder)
            require("Validation errors: 0" in text, "Missing validation result")
            image = digest(folder / "Crossing.png")
            if side == "reference":
                data["validatedImage"] = image
            require(image == data["validatedImage"], "Comparison image differs")
            require(digest(exe) == builds[side]["sha256"] and inputs(exe, scene) == files, "Workload changed")
        # The image check is a separate validation workload. It is not a
        # capture of any of the uninstrumented timing frames.
        context["validatedImage"] = data["validatedImage"]
    except Exception as exc:
        data["failure"] = str(exc)
        save(dest / "Failure.json", data)
        raise
    save(dest / "Series.json", data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scene", required=True, choices=tuple(PROGRAMS))
    parser.add_argument("--reference", type=Path, required=True, help="Trusted Release desktop build tree")
    parser.add_argument("--reference-revision", required=True)
    parser.add_argument("--candidate", type=Path, help="Omit for repeatability trials")
    parser.add_argument("--candidate-revision")
    parser.add_argument("--variant", choices=("uniform", "adaptive", "scaled"), default="uniform")
    parser.add_argument("--name", required=True)
    parser.add_argument("--pairs", type=int, default=4)
    run(parser.parse_args())
