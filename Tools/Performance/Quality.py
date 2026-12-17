"""Report Sponza quality tradeoffs with the same executable, hardware and camera tour."""
import argparse
from pathlib import Path
import statistics

from measurements import columns, digest, identity, load, require, save, summarize
from Scenes import options, read_tour


def analyze(folder, mode):
    data = load(folder / "Series.json")
    require("failure" not in data and data["workload"] == "Sponza", "Expected a successful Sponza tour")
    list(columns(data))
    context = data["context"].copy()
    require(context.pop("quality") == mode and context["resolution"] == "1920x1080" and
            context["presentation"] == "immediate" and context["validation"] is False, "Wrong preset")
    flags = context.pop("arguments")
    common = ["--size", "1920x1080", "--present", "immediate", "--frames", "365"]
    require(flags == common + options("Sponza", mode, False), "Unexpected tour settings")
    image = context.pop("validatedImage")
    for side in ("reference", "candidate"):
        require(digest(folder / f"image-{side}/Crossing.png") == image, "Crossing image changed")
    target = data["builds"]["candidate"]
    captures = []
    for index, row in enumerate(data["runs"], 2):
        if data["builds"][row["side"]] != target:
            continue
        path = folder / f"{index:02}-{row['side']}"
        metrics, detail = read_tour(path, "Sponza")
        require(digest(path / "Run.log") == row["details"]["logHash"] and row["metrics"] == metrics and
                all(value == row["details"][key] for key, value in detail.items()), "Tour evidence changed")
        text = (path / "Run.log").read_text(encoding="utf-8-sig")
        require(("Temporal input: 1440 x 810" in text) == (mode == "scaled") and
                (mode == "scaled" or "Temporal input:" not in text), "Unexpected internal render size")
        captures.append(detail)
    require(len(captures) >= 4, "Need four warmed runs with this build")

    def steady(key):
        stats = [c["steady"][key] for c in captures]
        result = {k: sum(row[k] for row in stats) for k in ("count", "over60Hz", "over120Hz") if k in stats[0]}
        return dict(result, medianOfMedians=statistics.median(s["median"] for s in stats),
                    medianOfP99=statistics.median(s["p99"] for s in stats), worst=max(s["max"] for s in stats))

    def cuts(key):
        values = [v for c in captures for v in c["cuts"][key]["samples"]]
        return summarize(values, deadlines=(60, 120) if key in ("FrameMs", "GpuMs") else ())

    fields = ("FrameMs", "GpuMs", "cosmic.gather", "cosmic.directLight")
    record = dict(series=identity(data), runs=len(captures), validatedImage=image, arguments=flags,
                  steady={k: steady(k) for k in fields}, cuts={k: cuts(k) for k in fields})
    return dict(build=target, context=context, timeline=data["expected"]), record


def compare(uniform, adaptive, scaled):
    settings, rows = None, {}
    for mode, directory in (("uniform", uniform), ("adaptive", adaptive), ("scaled", scaled)):
        current, rows[mode] = analyze(directory, mode)
        if settings is None:
            settings = current
        require(current == settings, "Hardware, inputs, executable or tour changed")
    return dict(schema=1, **settings, presets=rows,
                interpretation="Separate image checks at 480x270. Compare costs across quality settings only. "
                               "Use the paired policy to compare revisions at the same quality.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("uniform", "adaptive", "scaled", "output"):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
    result = compare(args.uniform, args.adaptive, args.scaled)
    save(args.output, result)
    for mode, item in result["presets"].items():
        print(mode, item["steady"]["FrameMs"], item["cuts"]["FrameMs"])
