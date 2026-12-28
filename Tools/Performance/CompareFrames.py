"""Strict comparison of Cosmic stills or whole sequences of like-named PNG frames.

Use Python 3.11 or newer. Supply two files or two capture directories. Pair frames by
relative filename, with the same tick or frame number on each side. An optional
top-left region adds a local measurement without weakening the whole-frame check.
Exit codes are 0 for identical pixels, 4 for differences and 5 for unusable inputs.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
import zlib

from measurements import require, save


def capture(path):
    """Read only the non-interlaced RGB8/RGBA8 PNGs produced by Studio and Player."""
    data = path.read_bytes()
    require(data.startswith(b"\x89PNG\r\n\x1a\n"), f"Invalid PNG signature in {path}")
    pos = 8
    compressed = bytearray()
    bits = False
    while True:
        require(pos + 12 <= len(data), f"Truncated capture {path}")
        size, kind = struct.unpack_from(">I4s", data, pos)
        end = pos + 8 + size
        require(end + 4 <= len(data) and zlib.crc32(data[pos+4:end]) == struct.unpack_from(">I", data, end)[0],
                f"Bad PNG chunk in {path}")
        chunk = data[pos+8:end]
        if pos == 8:
            require(kind == b"IHDR" and size == 13, f"Missing PNG header in {path}")
            w, h, depth, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", chunk)
            require(w > 0 and h > 0 and w*h <= 8192**2 and depth == 8 and color in (2, 6)
                    and compression == filtering == interlace == 0, f"Unsupported capture format in {path}")
            channels = 3 if color == 2 else 4
        elif kind == b"sBIT" and not bits and not compressed:
            require(chunk == b"\x08" * channels, f"Unexpected sample precision in {path}")
            bits = True
        elif kind == b"IDAT":
            compressed.extend(chunk)
        elif kind == b"IEND":
            require(size == 0 and end + 4 == len(data), f"Invalid PNG ending in {path}")
            break
        else:
            raise ValueError(f"Unexpected chunk {kind!r} in {path}")
        pos = end + 4
    stride = 1 + w * channels
    decoder = zlib.decompressobj()
    rows = decoder.decompress(compressed, h * stride + 1)
    require(decoder.eof and not decoder.unused_data and len(rows) == h * stride
            and max(rows[::stride]) <= 4, f"Incomplete or invalid scanlines in {path}")
    return (w, h, channels), rows, hashlib.sha256(data).hexdigest()


def scanlines(shape, rows):
    """Reverse PNG filters before locating errors. Each predictor uses decoded samples."""
    w, _, channels = shape
    stride = 1 + w * channels
    previous = bytearray(stride - 1)
    for pos in range(0, len(rows), stride):
        mode = rows[pos]
        row = bytearray(rows[pos+1:pos+stride])
        if mode:
            for i, sample in enumerate(row):
                left = row[i-channels] if i >= channels else 0
                up = previous[i]
                if mode == 1:
                    prediction = left
                elif mode == 2:
                    prediction = up
                elif mode == 3:
                    prediction = (left + up) // 2
                else:
                    corner = previous[i-channels] if i >= channels else 0
                    a, b = up - corner, left - corner
                    da, db, dc = abs(a), abs(b), abs(a + b)
                    prediction = left if da <= db and da <= dc else up if db <= dc else corner
                row[i] = (sample + prediction) & 255
        yield row
        previous = row


def compare_frame(reference, candidate, region=None):
    shape, a, a_hash = capture(reference)
    other, b, b_hash = capture(candidate)
    require(shape == other, f"Capture dimensions or channels changed for {candidate}")
    w, h, channels = shape
    x0, y0, width, height = region if region is not None else (0, 0, w, h)
    require(0 <= x0 < x0 + width <= w and 0 <= y0 < y0 + height <= h,
            f"Region outside capture {candidate}")
    bounds = None
    changed = peak = total = local_count = local_peak = local_total = 0
    # Equal validated filtered samples imply identical pixels, even with different compression.
    if a != b:
        for y, (old, new) in enumerate(zip(scanlines(shape, a), scanlines(shape, b), strict=True)):
            if old == new:
                continue
            for i in range(0, len(old), channels):
                if old[i:i+channels] == new[i:i+channels]:
                    continue
                x = i // channels
                changes = [abs(old[k] - new[k]) for k in range(i, i + channels)]
                changed += 1
                total += sum(changes)
                peak = max(peak, max(changes))
                if bounds is None:
                    bounds = [x, y, x, y]
                bounds = [min(bounds[0], x), bounds[1], max(bounds[2], x), y]
                if x0 <= x < x0 + width and y0 <= y < y0 + height:
                    local_count += 1
                    local_total += sum(changes)
                    local_peak = max(local_peak, max(changes))
    result = dict(reference=reference.name, candidate=candidate.name, referenceHash=a_hash,
                  candidateHash=b_hash, width=w, height=h, channels=channels,
                  changedPixels=changed, boundsInclusive=bounds, maxAbs=peak,
                  meanAbs=total / (w*h*channels))
    if region is not None:
        result["region"] = dict(x=x0, y=y0, width=width, height=height, changedPixels=local_count,
                                maxAbs=local_peak, meanAbs=local_total / (width*height*channels))
    return result


def compare_frames(reference, candidate, region=None):
    def names(root):
        return {p.relative_to(root).as_posix() for p in root.rglob("*")
                if p.is_file() and p.suffix.lower() == ".png"}

    if reference.is_file() and candidate.is_file():
        frames = [compare_frame(reference, candidate, region)]
    else:
        require(reference.is_dir() and candidate.is_dir(), "Supply two PNG files or two capture directories")
        a, b = names(reference), names(candidate)
        require(a and a == b, f"Empty or unmatched frame sets. Missing {sorted(a-b)}, extra {sorted(b-a)}")
        frames = [dict(frame=name, **compare_frame(reference / name, candidate / name, region))
                  for name in sorted(a)]
    changed = sum(row["changedPixels"] != 0 for row in frames)
    return dict(schema=1, status="failed" if changed else "exact", frameCount=len(frames),
                changedFrames=changed, frames=frames)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--region", type=int, nargs=4, metavar=("X", "Y", "WIDTH", "HEIGHT"))
    parser.add_argument("--output", type=Path, help="Write details to a new JSON file")
    args = parser.parse_args()
    try:
        report = compare_frames(args.reference, args.candidate, args.region)
        if args.output:
            save(args.output, report)
            print(f"{report['changedFrames']} of {report['frameCount']} frames differ. See {args.output}")
        else:
            print(json.dumps(report, indent=2))
        return 4 if report["changedFrames"] else 0
    except (OSError, ValueError, zlib.error) as error:
        print(f"Inconclusive: {error}", file=sys.stderr)
        return 5


if __name__ == "__main__":
    sys.exit(main())
