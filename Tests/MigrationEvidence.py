"""Read back trusted local Windows evidence and compare the Phase 1C migration to Phase 1B."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
from statistics import median
import xml.etree.ElementTree as ET


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest().upper()


def read(path):
    raw = path.read_bytes()
    return raw.decode("utf-16" if raw.startswith(b"\xff\xfe") else "utf-8-sig")


def rows(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def child(root, relative):
    file = (root/relative).resolve(strict=True)
    require(file.is_relative_to(root) and file.is_file(), f"Unexpected evidence path {file}")
    return file


def test_sets(root):
    results = {}
    for kind, file in (("native", "Results.xml"), ("physics", "Physics/Native.xml"),
                       ("switchyard", "Gameplay/Native.xml")):
        xml = ET.parse(root/file).getroot()
        require(all(int(xml.get(key, "0")) == 0 for key in ("errors", "failures", "disabled", "skipped")),
                f"Incomplete tests in {root/file}")
        names = {}
        for case in xml.findall("testcase"):
            name = case.get("name")
            require(name and name not in names and case.get("status") == "run" and
                    all(case.find(key) is None for key in ("failure", "error", "skipped")), f"Bad case {name}")
            labels = case.findall("properties/property[@name='cmake_labels']")
            names[name] = sorted(tag for prop in labels for tag in prop.get("value").split(";") if tag)
        require(len(names) == int(xml.get("tests")) > 0, f"Incomplete test inventory in {file}")
        results[kind] = names
    bridge = re.findall(r"\d+/(\d+)\s+Test\s+#\d+:\s+(\S+)\s+\.+\s+Passed", read(root/"Logs/Managed.log"))
    require(bridge and len(bridge) == len(set(bridge)) and all(int(n) == len(bridge) for n, _ in bridge),
            f"Incomplete bridge tests in {root}")
    results["headless"] = {name: [] for _, name in bridge}
    require(len(results["headless"]) == len(bridge), "Duplicate headless checks")
    return results


def studio(root):
    sequence = {}
    for row in rows(root/"StudioComparison/Sequence.csv"):
        key, expected = row["File"], row["SHA256"]
        require(key not in sequence and row["Match"] == "True" and row["Other"] == expected, f"Bad row {key}")
        for location in ("Studio", "StudioKit"):
            require(digest(child(root/location, key)) == expected, f"{location} differs for {key}")
        sequence[key] = expected
    return sequence, rows(root/"StudioComparison/Live.csv")


def archives(root):
    result = {}
    for line in read(root/"SHA256SUMS.txt").splitlines():
        sha, relative = line.split("  ", 1)
        require(relative not in result and relative.endswith(".zip") and digest(child(root, relative)) == sha,
                f"Archive mismatch {relative}")
        result[relative] = sha
    require(len(result) == 5, "Expected five release archives")
    return result


def captures(root):
    images = {}
    for row in rows(root/"Comparison/captures.csv"):
        name, sha = row["Scene"], row["SHA256"]
        require(name not in images, f"Repeated reference image {name}")
        for build in ("before", "after"):
            require(digest(child(root/"Comparison", f"{name}-{build}.png")) == sha, f"Changed {build} {name}")
        images[name] = sha
    require(set(images) == {"board", "tour", "cut"}, "Missing sample captures")
    return images


def sdk_surface(root):
    folder = root/"Native/Extracted kit"
    files = {}
    total = 0
    for row in rows(root/"Native/KitFiles.csv"):
        key, expected = row["File"], row["SHA256"]
        path = child(folder, key)
        size = path.stat().st_size
        require(key not in files and size == int(row["Bytes"]) and digest(path) == expected,
                f"SDK file changed {key}")
        files[key] = expected
        total += size
    targets = set(re.findall(r"add_library\((Cosmic::[\w]+)\s+",
                             read(folder/"lib/cmake/Cosmic/CosmicTargets.cmake")))
    return files, targets, total


def compare_sdk(baseline, candidate):
    old, targets, before = sdk_surface(baseline)
    new, available, after = sdk_surface(candidate)
    headers = [name for name in old if name.startswith("include/")]
    changed = sorted(name for name in headers if new.get(name) != old[name])
    missing = sorted(targets-available)
    require(len(headers) == 596 and not changed, f"SDK header change {changed}")
    require(len(targets) == 15 and not missing, f"Missing SDK targets {missing}")
    removed = sorted(old.keys()-new.keys())
    require(set(removed) <= {"examples/Common/Benchmark.cpp", "examples/Common/Benchmark.hpp"},
            f"Other SDK files removed {removed}")
    return dict(preservedHeaders=len(headers), preservedTargets=len(targets),
                newTargets=sorted(available-targets), removedExampleFiles=removed,
                files=[len(old), len(new)], bytes=[before, after])


def performance(root):
    folder = root/"Comparison"
    runs = rows(folder/"runs.csv")
    require(len(runs) == len({row["File"] for row in runs}) == 12, "Invalid benchmark run list")
    result = {}
    for summary in rows(folder/"summary.csv"):
        key = (summary["Sample"], summary["Build"])
        subset = [row for row in runs if (row["Sample"], row["Build"]) == key]
        require(key not in result and len(subset) == int(summary["Runs"]) == 3, f"Bad benchmark series {key}")
        memory, gpu = [], []
        for run in subset:
            path = child(folder, run["File"])
            frames = rows(path)
            require(len(frames) == int(run["Frames"]) == 365, f"Missing frames in {path}")
            gpu.extend(float(row["GpuMs"]) for row in frames if row["Phase"] == "steady")
            log = read(path.with_suffix(".log"))
            allocations = re.findall(r"Heap \d+ .*?allocations=(\d+)", log)
            size = re.search(r"Renderer allocated=([\d.]+)", log)
            require(allocations and size, f"Missing allocation statistics for {path}")
            memory.append((sum(map(int, allocations)), float(size[1])))
        require(len(gpu) == int(summary["Steady"]) > 0, f"Missing steady intervals for {key}")
        result[key] = {field: float(summary[field]) for field in
                       ("FrameMedian", "Frame95", "Frame99", "FrameMax", "GPU95", "StartupMax", "CutMax")}
        result[key].update({field: int(summary[field]) for field in
                            ("Steady", "SteadyOver60Hz", "GPUOver60Hz", "StartupOver60Hz", "Cuts", "CutsOver60Hz")})
        result[key].update(gpuMedian=median(gpu), allocations=[a for a, _ in memory], MiB=[m for _, m in memory])
    require(set(result) == {(sample, mode) for sample in ("Lightwell", "Sandbox") for mode in ("before", "after")},
            "Incomplete benchmark summary")
    return {sample: {mode: result[sample, mode] for mode in ("before", "after")}
            for sample in ("Lightwell", "Sandbox")}


def compare(baseline, candidate):
    old, new = test_sets(baseline), test_sets(candidate)
    for suite, cases in old.items():
        changes = sorted(key for key in cases.keys() | new[suite].keys() if cases.get(key) != new[suite].get(key))
        require(not changes, f"Changed test names or labels in {suite} {changes}")
    sizes = {name: len(cases) for name, cases in new.items()}
    sizes["gpu"] = sum("gpu" in labels for labels in new["native"].values())
    require(sizes == dict(native=148, gpu=95, headless=41, physics=16, switchyard=4), f"Unexpected suites {sizes}")
    before, steps = studio(baseline)
    after, live = studio(candidate)
    changed = sorted(name for name in before.keys() | after.keys() if before.get(name) != after.get(name))
    require(not changed, f"Studio evidence changed {changed}")
    require(steps == live and len(steps) == 300, "Live editor sequence changed")
    images = sum(name.endswith(".png") for name in after)
    require(len(after) == 175 and images == 134, "Incomplete Studio evidence")
    current = captures(candidate)
    require(current == captures(baseline), "Reference captures changed")
    table = read(candidate/"Verification.md")
    stages = re.findall(r"^\| (.+?) \| Passed \| ([\d.]+) \|", table, re.MULTILINE)
    require(len(stages) == len(dict(stages)) == 15 and "Local checks passed" in table,
            "Incomplete Windows verification")
    return {"tests": sizes, "sdk": compare_sdk(baseline, candidate),
            "studio": {"images": images, "data": len(after)-images, "steps": len(live)},
            "captures": current, "stages": dict(stages), "archives": archives(candidate),
            "baseline": performance(baseline), "candidate": performance(candidate)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path, required=True, help="Trusted Phase 1B Windows evidence")
    parser.add_argument("--windows", type=Path, required=True, help="Completed Windows run to check")
    options = parser.parse_args()
    print(json.dumps(compare(options.baseline.resolve(strict=True), options.windows.resolve(strict=True)), indent=2))
