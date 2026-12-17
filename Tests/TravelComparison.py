"""Verify the display-table optimization independently of wall-time allowances."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
from measurements import columns, compare, digest, identity, load, require, save
from Travel import stages

TABLE = 2 * 97 ** 3 * 4


def verify(folder):
    data = load(folder / "Series.json")
    list(columns(data))
    groups = {"reference": [], "candidate": []}
    allocation_sizes = set()
    trials = data["firstUse"] + data["runs"]
    require(len(trials) == data["pairs"] * 2 + 2, "Incomplete launch sequence")
    for n, run in enumerate(trials):
        side = run["side"]
        details = run["details"]
        dest = folder / f"{n:02}-{side}"
        path = dest / "Trace.json"
        require(run["outcome"] == data["expected"] and digest(path) == details["trace"] and
                digest(dest / "Finish.png") == data["expected"]["image"], "Incomplete or different replay")
        trace = load(path)
        tables = [e for e in trace["events"] if e["kind"] == "renderStage" and e["label"] == "displayTables"]
        require([int(e["frame"]) for e in tables] == ([0, 57, 172, 225, 337] if side == "reference" else [0])
                and all(e["value"] == TABLE for e in tables), "Display tables have the wrong lifetime")
        if side == "candidate":
            storage = [e for e in trace["events"] if e["kind"] == "resourceBytes" and e["label"] == "displayTables"]
            require(len(storage) == 1 and storage[0]["frame"] == "0" and storage[0]["value"] >= TABLE,
                    "Missing startup allocation measurement")
            allocation_sizes.add(storage[0]["value"])
        require(stages(dest, details["visits"]) == run["metrics"], "Transfer evidence and summary differ")
        groups[side].append(details["visits"])
    require(len(groups["reference"]) == len(groups["candidate"]) == data["pairs"] + 1, "Unpaired results")
    require(len(allocation_sizes) == 1, "Inconsistent device allocations for display tables")
    storage_bytes = allocation_sizes.pop()
    observation = []
    for a, b in zip(groups["reference"], groups["candidate"], strict=True):
        require(len(a) == len(b) == 4, "Expected four entries")
        for before, after in zip(a, b, strict=True):
            require(all(before[key] == after[key] for key in ("tick", "worldTick", "frame", "id",
                                                              "readBytes", "uploadBytes")),
                    "Game, input or asset accounting changed")
            transfer = before["staticUploadBytes"] - after["staticUploadBytes"]
            live = before["overlapBytes"] - after["overlapBytes"]
            require(transfer == TABLE and live == storage_bytes, "Expected a single table saving at every crossing")
            observation.append(dict(frame=before["frame"], transferSaved=transfer, overlapSaved=live))
    return dict(series=identity(data), pairs=data["pairs"], verifiedCrossings=len(observation),
                bytesPerCrossing=TABLE, bytesPerReplay=4 * TABLE, measuredAllocationBytes=storage_bytes,
                publicationSavingsBytes=min(r["overlapSaved"] for r in observation))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("policy", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--repeat", type=Path)
    args = parser.parse_args()
    verdict = compare(load(args.folder / "Series.json"), load(args.policy),
                      load(args.repeat / "Series.json") if args.repeat else None)
    require(verdict["status"] == "within", "Resolve performance or correctness results first")
    proof = [verify(args.folder)]
    if args.repeat:
        proof.append(verify(args.repeat))
    save(args.output, dict(schema=1, comparison=identity(verdict), proof=proof))
    print(proof)
