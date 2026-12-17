"""Run one trusted local Windows executable and recover a bounded post-exit diagnostic report."""
from __future__ import annotations

import argparse
import datetime
import json
import mmap
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import time
import uuid

from measurements import digest, require

ROOT = Path(__file__).resolve().parents[2]
HEADER = struct.Struct("<8sIIQQ")
SLOT = struct.Struct("<9QII24sQ")
HISTORY, PINS, SIZE = 256, 24, 65536
MAGIC = b"CEFAIL01"
PHASES = ("", "started", "completed", "failed", "sample", "warning", "error", "submitted",
          "deviceLost", "adapter", "driver", "retry", "subframe")
LOG_PHASES = ("none", "bind", "start", "ready", "fixedUpdate", "stop", "dispose", "commit",
              "physics", "afterPhysics", "gameUI")
KINDS = frozenset(("frame render fixed gameplay batch dispatchDelay worker join playerRun rendererSetup renderStage pipeline pipelineJob "
                   "graphicsInstall assetOpen assetRead levelPrepare levelActivate gpuFrame allocatorActive "
                   "allocatorReserved driverLocal driverBudget workingSet privateCommit managedAllocation "
                   "assetBytes uploadBytes retainedAssets assetPeak assetReuse resourceBytes engine").split())
BYTES = frozenset(("allocatorActive allocatorReserved driverLocal driverBudget workingSet privateCommit "
                   "managedAllocation assetBytes uploadBytes retainedAssets assetPeak assetReuse").split())
FILES = ("CosmicNative.dll", "CosmicPhysics.dll", "Cosmic.dll", "Cosmic.Player.dll", "Game.cosmicbuild",
         "Cosmic.Studio.dll", "Cosmic.Tools.dll", "Cosmic.MCP.dll", "Cosmic.Authoring.dll")
EXCEPTIONS = {0xC0000005: "accessViolation", 0xC0000409: "failFast", 0xC00000FD: "stackOverflow",
              0xC0000374: "heapCorruption", 0xE0434352: "managedException", 0xC000001D: "illegalInstruction"}


def parse_slot(blob, index, published):
    values = SLOT.unpack_from(blob, HEADER.size + SLOT.size * index)
    seq, ns, session, frame, tick, world, submission, value, duration, phase, thread, name, commit = values
    if not (0 < seq == commit <= published and 0 < phase < len(PHASES) and thread):
        return None
    if index < HISTORY and (index != (seq - 1) % HISTORY or published - seq >= HISTORY):
        return None
    try:
        kind = name.rstrip(b"\0").decode("ascii")
    except UnicodeError:
        return None
    if kind not in KINDS:
        return None
    event = dict(sequence=str(seq), atNs=ns, session=str(session), frame=str(frame), tick=str(tick),
                 world=str(world), submission=str(submission), thread=thread, kind=kind, phase=PHASES[phase])
    if duration:
        event["durationNs"] = duration
    if phase in (5, 6):
        event["source"] = LOG_PHASES[value] if value < len(LOG_PHASES) else "unknown"
    elif phase == 9:
        event.update(vendorId=value >> 32, deviceId=value & 0xFFFFFFFF)
    elif phase == 10:
        event["driverVersion"] = value
    elif phase == 8:
        event["recordingSubmission"] = str(value)
    elif phase == 4:
        event["value"] = value
        event["unit"] = "bytes" if kind in BYTES else "ns"
    elif value:
        event["detail"] = value
    return event


def parse(blob, pid):
    """The child is gone. Reject uncommitted slots and unrelated writers."""
    if len(blob) != SIZE:
        return {"available": False, "reason": "badSize"}
    magic, owner, capacity, published, skipped = HEADER.unpack_from(blob)
    if magic != MAGIC or capacity != HISTORY:
        return {"available": False, "reason": "badHeader"}
    if not owner:
        return {"available": False, "reason": "engineDidNotConnect"}
    if owner != pid:
        return {"available": False, "reason": "differentProcess"}
    rows = sorted((e for i in range(HISTORY) if (e := parse_slot(blob, i, published))),
                  key=lambda e: int(e["sequence"]))
    last, renderer = {}, {}
    for pair in range(PINS * 2):
        versions = [parse_slot(blob, HISTORY + 2 * pair + i, published) for i in range(2)]
        if not any(versions):
            continue
        row = max(filter(None, versions), key=lambda e: int(e["sequence"]))
        name = row["kind"] if row["phase"] in ("sample", "completed") else row["phase"]
        target = last if pair < PINS else renderer
        target[name] = row
    render_session = last.get("submitted", {}).get("session")
    renderer = {key: event for key, event in {**last, **renderer}.items()
                if event["session"] == render_session}
    active = {}
    for e in rows:
        key = (e["session"], e["thread"], e["kind"])
        if e["phase"] == "started":
            active.setdefault(key, []).append(e)
        elif e["phase"] in ("completed", "failed", "retry", "subframe") and active.get(key):
            active[key].pop()
    open_scopes = sorted((e for entries in active.values() for e in entries), key=lambda e: int(e["sequence"]))
    return {"available": True, "published": str(published), "skippedBusy": str(skipped),
            "expired": str(max(0, published - HISTORY)), "invalidSlots": min(HISTORY, published) - len(rows),
            "last": last, "renderer": renderer, "unmatchedStarts": open_scopes[-12:], "recent": rows[-64:]}


def outcome(code, events):
    if code is None:
        return "launchFailed"
    if "deviceLost" in events.get("last", {}):
        return "deviceLost"
    return "completed" if code == 0 else EXCEPTIONS.get(code & 0xFFFFFFFF, "processError")


def location(name, area):
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,62}", name), "Choose a new simple run name")
    require(not any(p.is_symlink() or p.is_junction() for p in (area, area.parent)), "Redirected output")
    dest = area / name
    dest.mkdir(parents=True, exist_ok=False)
    return dest / "Report.json"


def monitor(executable, arguments, name, revision=None, configuration=None, area=None):
    """Local CLI only. Never accept executable requests through an MCP tool."""
    require(sys.platform == "win32", "The local report supervisor currently requires Windows")
    require(revision is None or re.fullmatch(r"[a-fA-F0-9]{7,64}(-dirty)?", revision), "Use a source hash")
    require(configuration in (None, "Debug", "Release", "RelWithDebInfo"), "Unknown configuration")
    exe = Path(executable).resolve(strict=True)
    require(exe.is_file() and exe.suffix.lower() == ".exe", "Specify one trusted executable")
    files = {f: digest(exe.parent / f) for f in FILES if (exe.parent / f).is_file()}
    build = dict(executableSha256=digest(exe), files=files, revision=revision, configuration=configuration)
    report = location(name, area or ROOT / "out" / "Benchmarks")
    token = uuid.uuid4().hex
    start = datetime.datetime.now(datetime.timezone.utc).isoformat()
    begin = time.monotonic_ns()
    # No crash callbacks or stdout/stderr interception. The OS closes the
    # child's mapping on exit, while this process keeps a readable view.
    with mmap.mmap(-1, SIZE, tagname="Local\\Cosmic.Report." + token) as page:
        HEADER.pack_into(page, 0, MAGIC, 0, HISTORY, 0, 0)
        try:
            child = subprocess.Popen([str(exe), *arguments], env=dict(os.environ, COSMIC_REPORT_TOKEN=token),
                                     shell=False)
        except OSError as error:
            code = None
            events = dict(available=False, reason="launchFailed", osError=error.winerror)
        else:
            with child:
                code = child.wait()
                elapsed = time.monotonic_ns() - begin
                events = parse(page[:], child.pid)
    if code is None:
        elapsed = time.monotonic_ns() - begin
    result = dict(schema=1, build=build, startedUtc=start, elapsedNs=elapsed, exitCode=code,
                  exitStatus=None if code is None else f"0x{code & 0xFFFFFFFF:08X}",
                  outcome=outcome(code, events), journal=events)
    raw = json.dumps(result, ensure_ascii=True, separators=(",", ":"), allow_nan=False).encode("ascii")
    require(len(raw) < SIZE, "Unexpected report size")
    with report.open("xb") as file:
        file.write(raw + b"\n")
    return report, result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trusted-executable", type=Path, required=True, help="Local .exe to run")
    parser.add_argument("--name", required=True, help="New folder name inside out/Benchmarks")
    parser.add_argument("--revision", help="Source hash, optionally followed by -dirty")
    parser.add_argument("--configuration", choices=("Release", "Debug", "RelWithDebInfo"))
    parser.add_argument("arguments", nargs=argparse.REMAINDER, help="Use -- before the child arguments")
    args = parser.parse_args()
    command = args.arguments[1:] if args.arguments[:1] == ["--"] else args.arguments
    report, result = monitor(args.trusted_executable, command, args.name, args.revision, args.configuration)
    print(f"Cosmic report {report}   {result['outcome']}   {result['exitStatus']}", file=sys.stderr)
    return 0 if result["outcome"] == "completed" else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (ValueError, OSError) as exc:
        sys.exit(f"Monitor: {exc}")
