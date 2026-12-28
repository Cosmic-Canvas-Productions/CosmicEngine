"""Reproduce cache pressure using private captures from one Vulkan driver.

seed HOT NEW_DIRECTORY DONOR... prints a JSON receipt. Save it outside the
new directory. HOT is an actual warm v2 archive. Each DONOR is an independent
v1 cache. Only their envelopes, cold-only routing keys and recency are created
here. No driver binary is synthesized, divided, padded or duplicated.

Run the original Player workload using all HOT groups against NEW_DIRECTORY, then check
verify NEW_DIRECTORY RECEIPT promoted. Run a different material library and
check verify NEW_DIRECTORY RECEIPT evicted. Repeat both workloads, checking
their captures, startup spans and application hits with MeasurePipelineReuse.ps1.
"""
import argparse
from dataclasses import dataclass
from itertools import combinations
import json
from pathlib import Path
import struct
import sys


HEADER = struct.Struct("<8sIIQQ")
DRIVER = struct.Struct("<IIII16s")
ENTRY = struct.Struct("<QQQ")
ALIASES = struct.Struct("<8Q")
COUNT = 64
DIRECTORY = COUNT * ENTRY.size + ALIASES.size
LIMIT = 128 * 1024**2
CAPACITY = LIMIT - HEADER.size - DIRECTORY - COUNT - 8
V1, V2 = b"COSPSO\x01\0", b"COSPSO\x02\0"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def checksum(data):
    value = 14695981039346656037
    for byte in data:
        value = (value ^ byte) * 1099511628211 & 0xFFFFFFFFFFFFFFFF
    return value


@dataclass(frozen=True)
class Group:
    key: int
    size: int
    digest: int
    path: Path
    offset: int

    def payload(self):
        with self.path.open("rb") as source:
            source.seek(self.offset)
            data = source.read(self.size)
        require(len(data) == self.size and checksum(data) == self.digest, f"Bad group in {self.path}")
        return data

    def record(self):
        return [f"{self.key:016x}", self.size, f"{self.digest:016x}"]


def read(path, *, full=True):
    total = path.stat().st_size
    require(HEADER.size < total <= HEADER.size + LIMIT, f"Bad cache size in {path}")
    with path.open("rb") as source:
        magic, driver, pointer, size, digest = HEADER.unpack(source.read(HEADER.size))
        require(size == total - HEADER.size and pointer == struct.calcsize("P"), f"Wrong ABI or length in {path}")
        if magic == V1:
            entries, aliases, order = [(0, size, digest)], bytes(ALIASES.size), [0]
        else:
            require(magic == V2 and total <= LIMIT, f"Unknown or oversized archive in {path}")
            index = source.read(DIRECTORY)
            require(len(index) == DIRECTORY and checksum(index) == digest, f"Damaged directory in {path}")
            aliases = index[-ALIASES.size:]
            rows = list(ENTRY.iter_unpack(index[:-ALIASES.size]))
            entries = [entry for entry in rows if entry[1]]
            require(entries and rows == entries + [(0, 0, 0)] * (COUNT - len(entries)), "Non-canonical directory")
            require(len({key for key, _, _ in entries}) == len(entries), "Duplicate cache keys")
            hint = source.read(COUNT)
            seal, = struct.unpack("<Q", source.read(8))
            order = list(hint[:len(entries)])
            require(checksum(hint) ^ digest == seal and sorted(order) == list(range(len(entries))), "Invalid recency")
        offset = source.tell()
        require(offset + sum(entry[1] for entry in entries) == total, f"Bad directory lengths in {path}")
        groups, device = [], None
        for key, n, signature in entries:
            require(n > DRIVER.size, f"Empty driver payload in {path}")
            source.seek(offset)
            header = source.read(DRIVER.size)
            length, version, vendor, product, uuid = DRIVER.unpack(header)
            require(length == DRIVER.size and version == 1, f"Bad Vulkan header in {path}")
            require(device in (None, header), f"Mixed devices in {path}")
            device = header
            group = Group(key, n, signature, path, offset)
            if full:
                group.payload()
            groups.append(group)
            offset += n
    adapter = [driver, pointer, vendor, product, uuid.hex()]
    return magic, adapter, groups, aliases, order


def summarize(adapter, groups, aliases, order, *, capacity=CAPACITY):
    return dict(adapter=adapter, groups=[g.record() for g in groups], aliases=aliases.hex(), order=order,
                free=capacity - sum(g.size for g in groups))


def seed(args):
    magic, adapter, hot, aliases, order = read(args.hot, full=False)
    require(magic == V2 and any(g.key == 0 for g in hot), "Use a real warm common v2 archive")
    require(1 <= len(args.donors) <= 16, "Supply 1–16 distinct v1 donors")
    candidates = []
    seen = {(g.size, g.digest) for g in hot}
    for path in args.donors:
        version, other, groups, _, _ = read(path, full=False)
        require(version == V1 and adapter == other, f"Incompatible donor {path}")
        item = groups[0]
        require((item.size, item.digest) not in seen, f"Duplicate payload in {path}")
        seen.add((item.size, item.digest))
        candidates.append(item)
    room = CAPACITY - sum(g.size for g in hot)
    options = (subset for n in range(1, min(COUNT - len(hot), len(candidates)) + 1)
               for subset in combinations(candidates, n))
    best = min(((room - sum(g.size for g in s), s) for s in options if sum(g.size for g in s) <= room),
               key=lambda pair: pair[0], default=None)
    require(best and best[0] <= args.max_free, "No compatible combination reaches the requested pressure")
    groups = hot.copy()
    for i, donor in enumerate(best[1]):
        # Deliberately unreachable material masks. Never replace a hot key.
        key = 0xFFFFFFFFFFFFFFFF - i
        require(key not in ALIASES.unpack(aliases) and all(g.key != key for g in hot), "Routing collision")
        groups.append(Group(key, donor.size, donor.digest, donor.path, donor.offset))
    # A real cache hit must promote the hot groups before the pressure run.
    order = list(range(len(hot), len(groups))) + order
    index = b"".join(ENTRY.pack(g.key, g.size, g.digest) for g in groups)
    index = index.ljust(DIRECTORY - ALIASES.size, b"\0") + aliases
    hint = bytes(order).ljust(COUNT, b"\0")
    size = LIMIT - HEADER.size - best[0]
    header = HEADER.pack(V2, *adapter[:2], size, checksum(index))
    name = f"vk-{adapter[2]}-{adapter[3]}-{8 * adapter[1]}.cache"
    args.directory.mkdir()
    destination = args.directory / name
    with destination.open("xb") as out:
        try:
            out.write(header + index + hint + struct.pack("<Q", checksum(hint) ^ checksum(index)))
            for group in groups:
                out.write(group.payload())
            require(out.tell() == HEADER.size + size, "Incomplete fixture")
        except BaseException:
            out.close()
            destination.unlink()
            raise
    result = summarize(adapter, groups, aliases, order)
    result.update(name=name, hot=len(hot), source=[str(g.path) for g in groups])
    return result


def verify(args):
    original = json.loads(args.receipt.read_text(encoding="utf-8-sig"))
    paths = list(args.directory.iterdir())
    require(len(paths) == 1 and paths[0].name == original["name"], "Expected exactly one cache file")
    magic, adapter, groups, aliases, order = read(paths[0])
    require(magic == V2 and original["adapter"] == adapter, "Archive ABI or adapter changed")
    result = summarize(adapter, groups, aliases, order)
    before, after = original["groups"], result["groups"]
    hot = original["hot"]
    require(0 < hot < len(before), "Missing pressure donors")
    cold = {row[0] for row in before[hot:]}
    cold_rows = [after[i] for i in order if after[i][0] in cold]
    if args.stage == "promoted":
        require(before == after and result["aliases"] == original["aliases"], "Warm hit changed the directory")
        require(sorted(order[:hot]) == list(range(hot)) and cold_rows == before[hot:],
                "Warm lookup failed to promote all hot groups")
    else:
        retained = {row[0] for row in after if row[0] not in cold}
        require({row[0] for row in before[:hot]} < retained, "Lost a hot key or failed to admit a new material")
        remaining = CAPACITY - sum(row[1] for row in after if row[0] in retained)
        expected = []
        for row in before[hot:]:
            if len(expected) < COUNT - len(retained) and row[1] <= remaining:
                expected.append(row)
                remaining -= row[1]
        require(len(expected) < len(cold) and expected == cold_rows, "Expected whole cold groups evicted in LRU order")
    result["evicted"] = len(cold) - len(cold_rows)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    make = commands.add_parser("seed")
    make.add_argument("hot", type=Path)
    make.add_argument("directory", type=Path)
    make.add_argument("donors", type=Path, nargs="+")
    make.add_argument("--max-free", type=int, default=2 * 1024**2)
    check = commands.add_parser("verify")
    check.add_argument("directory", type=Path)
    check.add_argument("receipt", type=Path)
    check.add_argument("stage", choices=("promoted", "evicted"))
    inspect = commands.add_parser("inspect")
    inspect.add_argument("file", type=Path)
    args = parser.parse_args()
    if args.action == "inspect":
        magic, *info = read(args.file)
        return dict(version=magic[6], **summarize(*info, capacity=LIMIT if magic == V1 else CAPACITY))
    return seed(args) if args.action == "seed" else verify(args)


if __name__ == "__main__":
    try:
        print(json.dumps(main(), indent=2))
    except (OSError, ValueError, KeyError, TypeError, struct.error) as error:
        sys.exit(f"Pipeline pressure check failed. {error}")
