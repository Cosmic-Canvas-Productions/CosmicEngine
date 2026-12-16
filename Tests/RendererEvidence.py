"""Compare retained Windows CTest stills from this machine without running the renderer."""
import argparse
from collections import Counter
from datetime import datetime
import hashlib
import json
import math
from pathlib import Path
import re
import stat
import struct
import xml.etree.ElementTree as ET

from MigrationEvidence import digest, require


# CMake generates unique output paths. Preserve the test and frame names.
SEQUENCE = re.compile(r"(beam|cameras|exposure|penumbra|refresh|shutter|sky-motion|temporal|tracking)-[a-f0-9]{12}")
SINGLE = re.compile(r"(cloth|plants)-[a-f0-9]{12}-(.+)")
GROUPS = {"library-tests", "lightwell-tests", "restart-tests", "pipeline-tests"}


def regular(path):
    info = path.lstat()
    require(not path.is_symlink() and not getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT,
            f"Redirected test output {path}")
    return info


def capture_paths(root):
    for entry in root.iterdir():
        group = SEQUENCE.fullmatch(entry.name)
        if entry.suffix in (".exr", ".png"):
            yield entry, SINGLE.sub(r"\1/\2", entry.name)
        elif group or entry.name in GROUPS:
            regular(entry)
            if group:
                folders = [(entry, group[1])]
            else:
                folders = [(p, entry.name) for p in entry.iterdir() if re.fullmatch("[a-f0-9]{16}", p.name)]
            while folders:
                directory, name = folders.pop()
                regular(directory)
                for file in directory.iterdir():
                    path = name+"/"+file.name
                    if stat.S_ISDIR(regular(file).st_mode):
                        folders.append((file, path))
                    elif file.suffix in (".exr", ".png"):
                        yield file, path


def inventory(results, build, paths=None):
    tree = ET.parse(results).getroot()
    require(tree.get("tests") == "148" and all(tree.get(k) == "0" for k in ("failures", "disabled", "skipped")),
            f"Expected complete Phase 1B or 1C results in {results}")
    # CTest timestamps use the local clock with one-second precision. Require
    # original timestamps and reject a copied or unrelated XML time window.
    start = datetime.fromisoformat(tree.get("timestamp")).timestamp()
    finish = results.stat().st_mtime
    require(abs((finish-start)-float(tree.get("time"))) < 5, "Use the original, unmodified CTest evidence")
    by_name = {}
    totals = Counter()
    for file, key in capture_paths(build):
        info = regular(file)
        if not start <= info.st_mtime <= finish:
            continue
        require(stat.S_ISREG(info.st_mode) and info.st_size > 0, f"Invalid render {file}")
        by_name.setdefault(key, []).append(digest(file))
        if paths is not None:
            paths.setdefault(key, []).append(file)
        totals[file.suffix] += 1
        totals["bytes"] += info.st_size
    # Headless and windowed restart tests use the same local names in
    # separate random folders. Compare both hashes with their multiplicity.
    for key, hashes in by_name.items():
        require(len(hashes) == (2 if key.startswith("restart-tests/") else 1), f"Ambiguous render {key}")
        hashes.sort()
    require(totals[".exr"] == 908 and totals[".png"] == 109 and "restart-tests/fresh.png" in by_name,
            f"Incomplete Phase 1 render inventory {totals}. Later runs can overwrite evidence")
    return dict(totals), by_name


def linear_data(path):
    # Trusted local RGB scanlines from Engine/Renderer/OpenEXR.cpp only.
    raw = path.read_bytes()
    require(struct.unpack_from("<II", raw) == (20000630, 2), f"Invalid EXR {path}")
    offset = 8
    fields = {}
    while raw[offset]:
        end = raw.index(0, offset)
        key = raw[offset:end]
        offset = raw.index(0, end+1)+1
        size, = struct.unpack_from("<I", raw, offset)
        offset += 4
        require(key not in fields and offset+size <= len(raw), f"Bad field in {path}")
        fields[key] = raw[offset:offset+size]
        offset += size
    offset += 1
    channels = fields[b"channels"]
    kind = channels[2]
    expected = b"".join(struct.pack("<BxIIII", byte, kind, 0, 1, 1) for byte in b"BGR")+b"\0"
    x, y, right, bottom = struct.unpack("<4I", fields[b"dataWindow"])
    width, height = right+1, bottom+1
    require(kind in (1, 2) and channels == expected and fields[b"compression"] == b"\0" and
            x == y == 0 and max(width, height) <= 65536, f"Unsupported linear output {path}")
    size = 6*kind*width
    require(len(raw) == offset+height*(size+16), f"Truncated or oversized {path}")
    decode = struct.Struct(f"<{3*width}{'e' if kind == 1 else 'f'}").unpack_from
    rows = struct.unpack_from(f"<{height}Q", raw, offset)

    def scanlines():
        for y, start in enumerate(rows):
            require(start == offset+8*height+y*(size+8) and struct.unpack_from("<II", raw, start) == (y, size),
                    f"Invalid scanline {path} at {y}")
            yield decode(raw, start+8)

    return width, height, raw[:offset], scanlines()


def linear_difference(before, after):
    width, height, header, previous = linear_data(before)
    w, h, next_header, current = linear_data(after)
    require(width == w and height == h, "Capture dimensions changed")
    changed = 0
    peak = total = energy = 0.0
    for old, new in zip(previous, current, strict=True):
        energy += sum(map(abs, old))
        if old == new:
            continue
        for a, b in zip(old, new, strict=True):
            if a != b:
                error = abs(a-b)
                total += error
                peak = max(peak, error)
                changed += 1
    require(math.isfinite(energy+total), "Nonfinite linear value")
    count = 3*width*height
    return dict(channels=count, changed=changed, headerMatches=header == next_header, maximum=peak,
                meanAbsolute=total/count, relativeL1=total/energy if energy else None)


def fingerprint(items):
    data = json.dumps(items, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(data).hexdigest().upper()


TRUNCATION = "This part of the test output was removed"


def normalize_report(text, build):
    base = build.resolve().as_posix()
    value = text.strip().replace("\\", "/").replace(base.replace("/", "//"), "<BUILD>").replace(base, "<BUILD>")
    return re.sub(r"(<BUILD>/(?:sky-motion|penumbra|exposure|beam|tracking|shutter))-[a-f0-9]{12}/", r"\1/", value)


def reference_output(results, build):
    output = {}
    for case in ET.parse(results).iter("testcase"):
        labels = case.findall("properties/property[@name='cmake_labels']")
        if any("reference" in label.get("value").split(";") for label in labels):
            output[case.get("name")] = normalize_report(case.findtext("system-out", ""), build)
    require(len(output) == 45, "Incomplete renderer reference group")
    return output


def full_output(results, build, reports):
    log = build/"Testing/Temporary/LastTest.log"
    require(abs(regular(log).st_mtime-results.stat().st_mtime) < 5, f"CTest evidence times disagree at {log}")
    content = log.read_text(encoding="utf-8-sig")
    parts = re.split(r"(?m)^\d+/148 Test: ([^\n]+)\n", content)
    cases = {item.get("name") for item in ET.parse(results).iter("testcase")}
    require(len(parts) == 297 and set(parts[1::2]) == cases and len(cases) == 148, f"Different test set in {log}")
    output = {}
    for name, body in zip(parts[1::2], parts[2::2], strict=True):
        if name not in reports:
            continue
        match = re.search(r"(?ms)^Output:\n-+\n(.*?)<end of output>\nTest time =.+?^Test Passed\.", body)
        require(match, f"Missing output from {name}")
        text = normalize_report(match[1], build)
        require(TRUNCATION in reports[name] or text == reports[name], f"XML and log disagree for {name}")
        output[name] = text
    require(output.keys() == reports.keys(), "Incomplete reference log")
    return output


def compare_output(old, new):
    require(old.keys() == new.keys(), "Changed renderer reference tests")
    return dict(cases=len(old), matchingReports=sum(bool(old[k]) and old[k] == new[k] for k in old),
                empty=sorted(k for k in old if not old[k] and not new[k]),
                truncated=sorted(k for k in old if TRUNCATION in old[k] or TRUNCATION in new[k]),
                changed=sorted(k for k in old if old[k] != new[k]),
                baselineFingerprint=fingerprint(old), candidateFingerprint=fingerprint(new))


def compare(before, after):
    old_size, old = before
    new_size, new = after
    changed = sorted(name for name in old.keys() | new.keys() if old.get(name) != new.get(name))
    same = sum(sum((Counter(hashes) & Counter(new.get(name, ()))).values()) for name, hashes in old.items())
    return dict(baseline=old_size, candidate=new_size, identical=same, differences=changed,
                baselineFingerprint=fingerprint(old), candidateFingerprint=fingerprint(new))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("baseline-results", "baseline-build", "results", "build"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--full-logs", action="store_true", help="Also compare the original uncut CTest output")
    args = parser.parse_args()
    old_paths, new_paths = {}, {}
    baseline = inventory(args.baseline_results, args.baseline_build, old_paths)
    candidate = inventory(args.results, args.build, new_paths)
    summary = compare(baseline, candidate)
    summary["linearDifferences"] = {
        name: linear_difference(old_paths[name][0], new_paths[name][0])
        for name in summary["differences"]
        if name.endswith(".exr") and len(old_paths.get(name, ())) == len(new_paths.get(name, ())) == 1
    }
    before = reference_output(args.baseline_results, args.baseline_build)
    after = reference_output(args.results, args.build)
    summary["referenceLogs"] = compare_output(before, after)
    if args.full_logs:
        summary["fullLogs"] = compare_output(full_output(args.baseline_results, args.baseline_build, before),
                                             full_output(args.results, args.build, after))
    print(json.dumps(summary, indent=2))
    if summary["differences"]:
        raise SystemExit(1)
