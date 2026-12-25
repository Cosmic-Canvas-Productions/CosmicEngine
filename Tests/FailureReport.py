"""Verify isolated exit reports, commit markers, bounded retention and privacy."""
import argparse
from pathlib import Path
import os
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
import Monitor
from measurements import digest, load, require


def read_faults():
    require(Monitor.HEADER.size == 32 and Monitor.SLOT.size == 112 and Monitor.HISTORY == 256 and
            Monitor.PINS == 24 and Monitor.MAGIC == b"CEFAIL01", "Incompatible journal prefix")
    data = bytearray(Monitor.SIZE)
    require(not Monitor.parse(data, 7)["available"], "Accepted foreign mapping")
    Monitor.HEADER.pack_into(data, 0, Monitor.MAGIC, 7, Monitor.HISTORY, 3, 5)
    for position, name, commit in ((0, b"frame", 1), (1, b"fixed", 0), (2, b"untrusted-label", 3)):
        Monitor.SLOT.pack_into(data, Monitor.HEADER.size + position * Monitor.SLOT.size,
                               position + 1, 200, 15, 10, 4, 8, 1, 0, 100, 2, 1, name, commit)
    require(not Monitor.parse(data, 8)["available"], "Accepted foreign writer")
    observed = Monitor.parse(data, 7)
    require(observed["skippedGpuPass"] is None and observed["managedEntry"] is None, "Invented legacy counters")
    require(observed["invalidSlots"] == 2 and observed["skippedBusy"] == "5" and
            [e["kind"] for e in observed["recent"]] == ["frame"], "Accepted torn record or unknown label")
    require(Monitor.outcome(0xC0000005, {}) == Monitor.outcome(-1073741819, {}) == "accessViolation",
            "Incorrect Windows status conversion")
    print("Rejected foreign writers, incomplete records and unknown labels")


def exercise(probe, area):
    require(not area.exists(), "Use a fresh report directory")
    plain = os.environ.copy()
    plain.pop("COSMIC_REPORT_TOKEN", None)
    for mode, code, outcome in (("return", 0, "completed"), ("error", 1, "processError"),
                                ("device", 2, "deviceLost"), ("exit", 73, "processError")):
        plain_result = subprocess.run([probe, f"--journal-{mode}"], env=plain, timeout=30, check=False)
        require(plain_result.returncode == code, f"Unexpected unmonitored outcome for {mode}")
        path, report = Monitor.monitor(probe, [f"--journal-{mode}"], mode, area=area)
        require(load(path) == report and report["exitCode"] == code and report["outcome"] == outcome,
                f"Wrong outcome for {mode}")
        require(report["build"]["executableSha256"] == digest(probe), "Unknown executable")
        journal = report["journal"]
        require(journal["available"] and int(journal["expired"]) > 256 and len(journal["recent"]) == 64 and
                journal["invalidSlots"] == 0, "Bad rollover or partial sample")
        last = journal["last"]
        renderer = journal["renderer"]
        require(renderer["frame"]["frame"] == "41" and renderer["fixed"]["tick"] == "123" and
                all(e["session"] == renderer["submitted"]["session"] for e in renderer.values()) and
                last["warning"]["source"] == "commit" and last["uploadBytes"]["value"] == 8388608 and
                last["workingSet"]["value"] > 0 and last["privateCommit"]["value"] > 0, "Lost prior state")
        if mode == "return":
            require(last["frame"]["frame"] == "123" and last["frame"]["session"] != renderer["frame"]["session"],
                    "Headless verifier replaced the last rendering session")
        if mode == "error":
            require(last["failed"]["kind"] == "gameplay" and last["failed"]["tick"] == "124",
                    "Failure not linked to the attempted tick")
        if mode == "device":
            require(last["deviceLost"]["submission"] == "9" and last["deviceLost"]["recordingSubmission"] == "10",
                    "Device failure lost submission identity")
        if mode == "exit":
            require(last["error"]["source"] == "fixedUpdate" and last["error"]["tick"] == "124" and
                    [s["kind"] for s in journal["unmatchedStarts"]] == ["frame", "worker"], "Lost interrupted work")
        text = path.read_text(encoding="ascii")
        require(path.stat().st_size <= 65536 and all(needle not in text for needle in
                ("private-", "--journal", str(path.parent), probe.name)), "Unbounded or private report")
        print(mode, report["exitStatus"], path.stat().st_size, "bytes")
    subprocess.run([probe, "--journal-jobs"], env=plain, timeout=30, check=True)
    _, jobs = Monitor.monitor(probe, ["--journal-jobs"], "jobs", area=area)
    data = jobs["journal"]
    require(jobs["outcome"] == "completed" and data["available"] and not data["invalidSlots"] and
            not data["managedEntry"] and not data["submitted"] and
            int(data["published"]) + int(data["skippedBusy"]) == 32768 and
            int(data["skippedGpuPass"]) == 32768, "Incomplete parallel loss accounting")
    print("Parallel jobs", data["published"], "published,", data["skippedBusy"], "busy,",
          data["skippedGpuPass"], "per-pass observations intentionally excluded")
    before = digest(path)
    try:
        Monitor.monitor(probe, ["--journal-return"], "exit", area=area)
        raise ValueError("Reused an existing report destination")
    except FileExistsError:
        require(digest(path) == before, "Report changed")
    for name in ("../escape", "", "D:out", "a" * 64):
        try:
            Monitor.location(name, area)
        except ValueError:
            continue
        raise ValueError("Unexpected output destination")
    # Running a non-engine child models a failure before native initialization.
    _, early = Monitor.monitor(Path(sys.executable), ["-B", "-c", "raise SystemExit(11)"], "early", area=area)
    require(early["exitCode"] == 11 and early["journal"].get("reason") == "engineDidNotConnect",
            "Invented measurements before connection")
    print("Preserved existing report and classified the early exit without fabricated data")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("area", type=Path)
    args = parser.parse_args()
    read_faults()
    exercise(args.probe, args.area)
