"""Inspect a Cosmic snapshot or convert it to trace-event JSON for external viewers."""
from __future__ import annotations

import argparse
from collections import defaultdict
import json
from pathlib import Path
import sys

from measurements import load, require, save, summarize


def uint(value):
    require(type(value) is int and 0 <= value < 2**64, "Unsigned 64-bit value required")
    return value


def sequence(text):
    require(type(text) is str and len(text) <= 20 and text.isascii() and text.isdecimal() and
            (text == "0" or not text.startswith("0")),
            "Expected decimal ID string")
    return uint(int(text))


def validate(data):
    require(type(data["schema"]) is int and data["schema"] == 1 and type(data["enabled"]) is bool,
            "Unknown trace format")
    require(sequence(data["session"]) > 0, "Invalid session")
    sequence(data["version"])
    latest, after, missed = (sequence(data[k]) for k in ("latest", "next", "missed"))
    retained, capacity = uint(data["retained"]), uint(data["capacity"])
    events = data["events"]
    require(isinstance(events, list) and 0 < capacity <= 131072 and
            len(events) <= retained <= min(capacity, latest), "Invalid capture capacity")
    require(after <= latest and after >= latest - retained + len(events) and
            missed <= latest - retained, "Inconsistent cursors")
    units = {}
    for c in data.get("counters", []):
        name = c["kind"]
        require(type(name) is str and name and name not in units and c["unit"] in ("ns", "span", "bytes"),
                "Invalid counter definition")
        units[name] = c["unit"]
        require(sequence(c["failures"]) <= sequence(c["count"]), "Incorrect failure total")
        uint(c["last"])
    for i, e in enumerate(events, after - len(events) + 1):
        require(sequence(e["sequence"]) == i, "Missing or out-of-order event")
        for field in ("frame", "tick", "world", "submission"):
            sequence(e[field])
        require(uint(e["thread"]) > 0 and type(e["failed"]) is bool, "Invalid thread or status")
        uint(e["value"])
        uint(e["atNs"])
        duration = uint(e["durationNs"])
        name = e["kind"]
        unit = e["unit"]
        require(type(name) is str and name and type(e.get("label", "")) is str and
                unit in ("ns", "span", "bytes") and units.setdefault(name, unit) == unit,
                "Invalid event or inconsistent units")
        require(unit == "span" or duration == 0, "A counter cannot occupy CPU time")


def summary(data):
    validate(data)
    groups = defaultdict(list)
    for e in data["events"]:
        key = (e["kind"], e.get("label", ""), e["unit"])
        groups[key].append(e["durationNs"] if e["unit"] == "span" else e["value"])
    return {"schema": 1, "session": data["session"], "version": data["version"],
            "latest": data["latest"], "retained": data["retained"], "records": len(data["events"]),
            "missed": data["missed"], "completeHistory": len(data["events"]) == sequence(data["latest"]),
            "failedEvents": sum(e["failed"] for e in data["events"]),
            "measurements": [{"kind": kind, "label": label, "unit": "ns" if unit == "span" else unit,
                              **summarize(values)} for (kind, label, unit), values in sorted(groups.items())]}


def convert(data, output):
    """Stream a trace to keep conversion memory bounded. CPU timestamps are microseconds."""
    validate(data)
    with output.open("x", encoding="utf-8", newline="\n") as out:
        out.write('{"traceEvents":[')
        for i, e in enumerate(data["events"]):
            if i:
                out.write(",\n")
            label = e["kind"] + ("/" + e["label"] if e.get("label") else "")
            base = dict(pid=1, tid=e["thread"], ts=e["atNs"] / 1000, name=label)
            ids = {k: e[k] for k in ("sequence", "frame", "tick", "world", "submission", "failed")}
            if e["unit"] == "span" and e["kind"] != "dispatchDelay":
                base.update(ph="X", cat="cosmic.cpu", dur=e["durationNs"] / 1000,
                            args=dict(ids, detail=e["value"]))
            else:
                # A GPU timestamp becomes available at a later fence. A queue
                # delay is not CPU execution either. Never fabricate GPU spans.
                delay = e["kind"] == "dispatchDelay"
                units = "ns" if delay else e["unit"]
                if delay:
                    base["ts"] += e["durationNs"] / 1000
                base.update(ph="C", cat="cosmic.measurement",
                            args={units: e["durationNs"] if delay else e["value"]})
                # Preserve the association as an instant separate from the counter series.
                json.dump(dict(base, ph="i", s="t", args=ids), out, separators=(",", ":"))
                out.write(",")
            json.dump(base, out, separators=(",", ":"))
        out.write('],"displayTimeUnit":"ns","cosmic":')
        json.dump({k: data[k] for k in ("session", "version", "missed", "next", "latest")}, out)
        out.write("}\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("--events", type=Path, help="New trace-event file")
    parser.add_argument("--summary", type=Path, help="New compact JSON file")
    parser.add_argument("--require-complete", action="store_true")
    args = parser.parse_args()
    require(args.input.stat().st_size <= 96 * 1024**2, "Trace exceeds the bounded format")
    data = load(args.input)
    result = summary(data)
    if args.require_complete:
        require(result["completeHistory"], "History was truncated or paginated")
    if args.events:
        convert(data, args.events)
    if args.summary:
        save(args.summary, result)
    else:
        print(json.dumps(result, indent=2))


if __name__ == "__main__":
    try:
        main()
    except (OSError, KeyError, TypeError, ValueError, OverflowError) as error:
        sys.exit(f"Trace: {error}")
