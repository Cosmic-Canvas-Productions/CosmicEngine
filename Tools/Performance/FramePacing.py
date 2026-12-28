"""Measure steady Player GPU frames and the frame immediately after texture promotions.

Use the full --benchmark-csv timeline. Window bounds are inclusive submission numbers.
CPU waiting overlaps GPU work. IntervalMs measures host submissions or present calls,
not display scan-out. Compare matched workloads and check their images separately.
"""
import argparse
import csv
import json
from pathlib import Path
from statistics import fmean

from measurements import digest, finite, require, save, summarize
from Trace import sequence


TIMINGS = ("GpuMs", "FrameMs", "IntervalMs", "CpuWait")
COUNTERS = ("TextureBytes", "Promotions", "Evictions", "MissingLayers")
PASSES = ("cosmic.textureUpload", "cosmic.surfaceCapture", "cosmic.surfaceTransport",
          "cosmic.surfaceLookup", "cosmic.gather", "cosmic.lighting")


def timeline(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = csv.DictReader(stream, strict=True)
        fields = rows.fieldnames or []
        require(len(fields) == len(set(fields)) and all(fields), "Duplicate or empty CSV header")
        for field in ("Frame", "Phase", *TIMINGS, *COUNTERS):
            require(field in fields, f"Missing column {field}")
        for index, row in enumerate(rows, 1):
            require(None not in row and None not in row.values(), f"Malformed row {index}")
            require(row["Frame"] == str(index), f"Missing or reordered frame {index}")
            phase = row["Phase"]
            require(phase in (("first", "capture") if index == 1 else ("warmup", "steady", "cut", "capture")),
                    f"Invalid phase on frame {index}")
            values = {}
            for name in (*TIMINGS, *PASSES):
                # Empty pass cells are unavailable samples. Never count them as zero.
                if not row.get(name) and (name in PASSES or (index == 1 and name == "IntervalMs")):
                    continue
                try:
                    value = float(row[name])
                    require(finite(value), name)
                except ValueError as error:
                    raise ValueError(f"Invalid {name} on frame {index}") from error
                values[name] = value
            for name in COUNTERS:
                try:
                    values[name] = sequence(row[name])
                except ValueError as error:
                    raise ValueError(f"Invalid {name} on frame {index}") from error
            yield index, phase, values


def analyze(path, *, start=1, end=None, expected_frames=None, threshold_ms=1000 / 60):
    """Keep the per-run nearest-rank percentiles and small sample policy in measurements.py."""
    require(finite(threshold_ms) and threshold_ms > 0, "Expected a positive finite GPU threshold")
    require(start >= 1 and (end is None or end >= start), "Invalid frame window")
    frames = 0
    selected = []
    prior_phase, prior_promotions = None, 0
    source = digest(path)
    for frames, phase, values in timeline(path):
        if phase == "steady" and frames >= start and (end is None or frames <= end):
            if prior_phase == "capture":
                del values["IntervalMs"]
            selected.append((frames, prior_promotions > 0, values))
        # Track the physical predecessor, including the frame just before the window.
        # Filtering the timeline first would incorrectly bridge cuts and captures.
        prior_phase, prior_promotions = phase, values["Promotions"]
    require(source == digest(path), "Timeline changed during analysis")
    require(expected_frames is None or expected_frames == frames, f"Read {frames} frames, expected {expected_frames}")
    require(end is None or end <= frames, "Window extends past the last frame")
    require(selected, "No steady frames in this window")

    def group(entries):
        if not entries:
            return None
        rows = [r for _, _, r in entries]
        result = dict(overThreshold=sum(r["GpuMs"] > threshold_ms for r in rows),
                      uploadBytes=sum(r["TextureBytes"] for r in rows),
                      promotions=sum(r["Promotions"] for r in rows),
                      evictions=sum(r["Evictions"] for r in rows))
        for name in (*TIMINGS, *PASSES):
            samples = [r[name] for r in rows if name in r]
            if samples:
                result[name] = dict(mean=fmean(samples), **summarize(samples))
        return result

    after = group([item for item in selected if item[1]])
    other = group([item for item in selected if not item[1]])
    delta = after["GpuMs"]["mean"] - other["GpuMs"]["mean"] if after and other else None
    return dict(schema=1, frameHash=source, frames=frames, thresholdMs=threshold_ms,
                firstSteady=selected[0][0], lastSteady=selected[-1][0],
                lastMissingLayers=selected[-1][2]["MissingLayers"], steady=group(selected),
                afterPromotion=after, other=other, afterPromotionDeltaMs=delta)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--start", type=int, default=1)
    parser.add_argument("--end", type=int)
    parser.add_argument("--expected-frames", type=int, help="Require this full CSV length, including captures")
    parser.add_argument("--threshold-ms", type=float, default=1000 / 60, help="GPU budget in ms, default 60 Hz")
    parser.add_argument("--fail-on-overrun", action="store_true", help="Exit 1 for any steady GPU frame above budget")
    parser.add_argument("--output", type=Path, help="New JSON report, defaults to stdout")
    args = parser.parse_args()
    try:
        report = analyze(args.csv, start=args.start, end=args.end, expected_frames=args.expected_frames,
                         threshold_ms=args.threshold_ms)
        if args.output:
            save(args.output, report)
        else:
            print(json.dumps(report, indent=2, allow_nan=False))
    except (OSError, ValueError, csv.Error) as error:
        parser.error(str(error))
    return int(args.fail_on_overrun and report["steady"]["overThreshold"] > 0)


if __name__ == "__main__":
    raise SystemExit(main())
