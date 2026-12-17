"""Versioned, dependency-free evidence for paired Cosmic Engine measurements."""
from __future__ import annotations

import hashlib
import json
import math
from pathlib import Path
import statistics
import uuid


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    with Path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def identity(value):
    raw = json.dumps(value, sort_keys=True, ensure_ascii=False, allow_nan=False, separators=(",", ":"))
    return hashlib.sha256(raw.encode()).hexdigest()


def load(path):
    def unique(items):
        result = dict(items)
        require(len(items) == len(result), f"Duplicate field in {path}")
        return result

    return json.loads(Path(path).read_text(encoding="utf-8-sig"), object_pairs_hook=unique)


def save(path, value):
    body = json.dumps(value, indent=2, allow_nan=False, ensure_ascii=False)
    with Path(path).open("x", encoding="utf-8", newline="\n") as out:
        out.write(body + "\n")


def finite(x):
    return type(x) in (float, int) and 0 <= x < 1e30


def summarize(values, *, deadlines=()):
    """Nearest-rank tail percentiles. Retain all small samples and exact misses."""
    samples = sorted(values)
    count = len(samples)
    require(count and all(map(finite, samples)), "Missing, negative or nonfinite samples")
    result = {"count": count, "median": statistics.median(samples), "max": samples[-1]}
    for p in (95, 99):
        if count * (100 - p) >= 100:
            result[f"p{p}"] = samples[math.ceil(count * p / 100) - 1]
    if count < 100:
        result["samples"] = list(values) if isinstance(values, (list, tuple)) else samples
    for hz in deadlines:
        result[f"over{hz}Hz"] = sum(x > 1000 / hz for x in samples)
    return result


def series(workload, pairs, context, builds, expected):
    require(type(pairs) == int and 2 <= pairs <= 32 and pairs % 2 == 0, "Use 2 to 32 even pairs")
    return {"schema": 1, "id": uuid.uuid4().hex, "workload": workload, "pairs": pairs,
            "context": context, "builds": builds, "expected": expected, "runs": []}


def order(pairs):
    for index in range(pairs):
        yield from (("reference", "candidate") if index % 2 == 0 else ("candidate", "reference"))


def record(evidence, side, metrics, outcome, details=None):
    item = {"id": uuid.uuid4().hex, "side": side, "metrics": metrics, "outcome": outcome}
    if details is not None:
        item["details"] = details
    evidence["runs"].append(item)


def observation_id(value):
    require(isinstance(value, str), "Invalid observation ID")
    parsed = uuid.UUID(value)
    require(parsed.int != 0, "Empty observation ID")
    return parsed.hex


def sha256(value):
    return isinstance(value, str) and len(value) == 64 and len(bytes.fromhex(value)) == 32


def check_context(evidence):
    require(isinstance(evidence, dict) and type(evidence.get("schema")) is int and
            evidence["schema"] == 1, "Unknown measurement format")
    require(isinstance(evidence["workload"], str) and evidence["workload"], "Expected workload")
    seen = {observation_id(evidence["id"])}
    pairs = evidence["pairs"]
    require(type(pairs) == int and 2 <= pairs <= 32 and pairs % 2 == 0, "Unbalanced pair count")
    context = evidence["context"]
    builds = evidence["builds"]
    require(isinstance(context, dict) and isinstance(builds, dict) and
            set(builds) == {"reference", "candidate"}, "Missing context or builds")
    for field in ("hardware", "inputs", "configuration", "workers", "presentation", "cache",
                  "resolution", "quality", "driver", "instrumentation"):
        require(context.get(field) not in (None, "", [], {}), f"Missing context.{field}")
    for value in builds.values():
        require(isinstance(value["revision"], str) and value["revision"].strip() and
                sha256(value["sha256"]), "Missing build identity")
    require(isinstance(evidence["expected"], dict) and evidence["expected"], "Missing correctness check")
    require(isinstance(evidence["runs"], list), "Missing observations")
    for run in evidence["runs"]:
        item = observation_id(run["id"])
        require(item not in seen, "Repeated observation")
        seen.add(item)
        require(run.get("side") in builds, "Invalid build label")
        if "context" in run:
            require(run["context"] == context, "Mismatched run context")
    return seen


def columns(evidence):
    runs = evidence["runs"]
    require([r["side"] for r in runs] == list(order(evidence["pairs"])), "Incomplete or out-of-order pairs")
    fields = runs[0]["metrics"]
    require(isinstance(fields, dict) and fields, "Missing metrics")
    for run in runs:
        require("failure" not in run and identity(run["outcome"]) == identity(evidence["expected"]),
                "Cannot calibrate against incorrect output")
        require(set(run["metrics"]) == set(fields), "Inconsistent metric set")
        require(all(finite(x) for x in run["metrics"].values()), "Nonfinite or negative metric")
    for name in sorted(fields):
        samples = [[r["metrics"][name] for r in runs if r["side"] == side]
                   for side in ("reference", "candidate")]
        yield name, samples[0], samples[1]


def calibrate(evidence, limits):
    """Freeze the A/A noise floor before testing a new candidate. Lower is better."""
    check_context(evidence)
    require("failure" not in evidence, "Calibration failed")
    builds = evidence["builds"]
    require(builds["reference"] == builds["candidate"], "Calibration needs identical executables")
    metrics = {}
    for name, a, b in columns(evidence):
        floor = limits[name]
        require(finite(floor["absolute"]) and finite(floor["relative"]) and floor["reason"],
                f"Specify absolute and fractional allowances and rationale for {name}")
        deviations = [abs(x - y) for x, y in zip(a, b)]
        metrics[name] = {**floor, "repeatability": statistics.median(deviations)}
    require(metrics.keys() == limits.keys(), "Limits must cover exactly the measured metrics")
    return {"schema": 1, "workload": evidence["workload"], "context": evidence["context"],
            "expected": evidence["expected"], "reference": builds["reference"],
            "calibration": identity(evidence), "minPairs": evidence["pairs"], "metrics": metrics}


def assess(evidence, policy):
    check_context(evidence)
    require(type(policy["schema"]) is int and policy["schema"] == 1 and
            sha256(policy["calibration"]), "Unknown policy or missing calibration")
    n = policy["minPairs"]
    require(type(n) is int and 2 <= n <= 32 and n % 2 == 0, "Invalid policy pair count")
    for key in ("workload", "context", "expected"):
        require(identity(evidence[key]) == identity(policy[key]), f"Different {key}. Repeat under matched conditions.")
    require(evidence["builds"]["reference"] == policy["reference"], "Reference build changed")
    if "failure" in evidence:
        return {"status": "failed", "reason": evidence["failure"]}
    for i, run in enumerate(evidence["runs"], 1):
        if "failure" in run or ("outcome" in run and identity(run["outcome"]) != identity(evidence["expected"])):
            return {"status": "failed", "reason": f"Incorrect output or failure in run {i}",
                    "failure": run.get("failure", run.get("outcome"))}
    require(evidence["pairs"] >= policy["minPairs"], "Too few pairs for this policy")
    metrics = {}
    flagged = []
    for key, a, b in columns(evidence):
        limit = policy["metrics"][key]
        require(all(finite(limit[k]) for k in ("absolute", "relative", "repeatability")) and
                isinstance(limit["reason"], str) and limit["reason"].strip(), "Bad allowance")
        delta = [y - x for x, y in zip(a, b)]
        base = statistics.median(a)
        # Compare matched run differences. Never pool unrelated frame distributions.
        allowance = max(limit["absolute"], limit["relative"] * base, 2 * limit["repeatability"])
        exceeds = statistics.median(delta) > allowance
        if exceeds:
            flagged.append(key)
        metrics[key] = {"reference": base, "candidate": statistics.median(b),
                        "pairedDelta": statistics.median(delta), "allowance": allowance,
                        "exceeds": exceeds, "pairs": len(a)}
    require(metrics.keys() == policy["metrics"].keys(), "Policy metric missing")
    return {"status": "repeat" if flagged else "within", "suspect": flagged, "metrics": metrics}


def compare(first, policy, repeat=None):
    """No green result for incomplete evidence. A confirmation needs fresh paired IDs."""
    try:
        if isinstance(first, dict) and first.get("failure"):
            return {"schema": 1, "status": "failed", "reason": first["failure"]}
        initial = assess(first, policy)
        result = {"schema": 1, "policy": identity(policy), "first": identity(first),
                  "status": initial["status"], "initial": initial}
        if repeat is None or initial["status"] == "failed":
            return result
        if isinstance(repeat, dict) and repeat.get("failure"):
            result.update(status="failed", confirmation={"status": "failed", "reason": repeat["failure"]},
                          repeat=identity(repeat))
            return result
        require(first["builds"] == repeat["builds"], "Different candidate in repeat")
        require(check_context(first).isdisjoint(check_context(repeat)),
                "Repeat must use an independent series")
        second = assess(repeat, policy)
        result.update(repeat=identity(repeat), confirmation=second)
        if second["status"] == "failed":
            result["status"] = "failed"
        else:
            confirmed = sorted(set(initial["suspect"]) & set(second["suspect"]))
            result["confirmed"] = confirmed
            result["status"] = ("blocked" if confirmed else
                                "repeat" if second["suspect"] else "within")
        return result
    except (ValueError, KeyError, TypeError, IndexError, AttributeError, OverflowError) as error:
        return {"schema": 1, "status": "inconclusive", "reason": str(error)}


def write_verdict(path, report):
    save(path, report)
    print(f"{report['status']}: {path}", flush=True)
    return {"within": 0, "repeat": 2, "blocked": 3, "failed": 4, "inconclusive": 5}[report["status"]]
