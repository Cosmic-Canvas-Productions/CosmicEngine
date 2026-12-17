"""Measure Sunspire's four on-demand crossings using trusted indexed Windows exports."""
import argparse
import os
from pathlib import Path
import platform
import re
import sys
import time

from measurements import digest, identity, load, order, record, require, save, series, summarize
from Starline import run_player, sample

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tests"))
from TelemetryTravel import check, inside

TAPE = "core270/Run4/east1/Sunspire.creplay"


def payload(folder):
    spec = load(folder / "Game.cosmicbuild")
    require(spec["name"] == "Sunspire" and spec["content"] == "pack", "Expected an indexed Sunspire export")
    entries = {item["path"]: item["sha256"].lower() for item in spec["files"]}
    require(len(entries) == len(spec["files"]) and "Play.exe" in entries, "Invalid manifest")
    entries["Game.cosmicbuild"] = digest(folder / "Game.cosmicbuild")
    actual = {}
    for path in folder.rglob("*"):
        require(not path.is_symlink() and not path.is_junction(), f"Redirected input {path.name}")
        if path.is_file():
            actual[path.relative_to(folder).as_posix()] = digest(path)
    require(entries == actual, "Expected a pristine payload")
    inputs = {k: v for k, v in actual.items() if k.startswith(("Assets/", "Scripts/"))}
    inputs.update(sources=spec["sources"], scripts=spec["scripts"], native=spec["native"], project=spec["id"])
    return identity(entries), inputs


def stages(folder, visits):
    events = load(folder / "Trace.json")["events"]
    installs = [e for e in events if e["kind"] == "graphicsInstall"]
    steps = [e for e in events if e["kind"] == "renderStage" and e.get("label") == "streamStep"]
    require(len({e["frame"] for e in steps}) == len(steps) and
            all(0 <= e["value"] <= 32 << 20 and e["world"] in {i["world"] for i in installs} for e in steps),
            "Invalid transfer budget, duplicate frame or unbound transfer")
    for install, visit in zip(installs, visits, strict=True):
        require((int(install["frame"]), int(install["tick"])) == (visit["frame"], visit["worldTick"]) and
                install["world"] == visit["worldId"],
                "Graphics installation moved to another crossing")
        selected = [e for e in events if e["kind"] in ("renderStage", "allocatorActive")
                    and e.get("label") and inside(install, e)]
        require(all(e["frame"] == install["frame"] and e["tick"] == install["tick"] for e in selected),
                "Stage belongs to a different crossing")
        prior = [e for e in steps if e["world"] == install["world"]]
        require(all(int(e["frame"]) < visit["frame"] and e["thread"] == install["thread"] and
                    e["atNs"] + e["durationNs"] <= install["atNs"] for e in prior),
                "Transfer belongs to a different crossing")
        setup = [e for e in events if e["kind"] == "renderStage" and e.get("label") != "streamStep"
                 and e.get("label") and any(inside(step, e) for step in prior)]
        require(all(any(inside(step, e) and (step["frame"], step["world"], step["tick"]) ==
                        (e["frame"], e["world"], e["tick"]) for step in prior) for e in setup),
                "Prepared stage belongs to a different frame")
        prepared = [e["value"] for e in selected if e["label"] == "preparedBinding"]
        required = {"staticUpload", "materials", "surfaceCache", "rayScene"}
        require((prepared in ([1], [2]) and required <= {e["label"] for e in setup}) or
                (not prepared and required <= {e["label"] for e in selected}),
                "Missing setup or unmatched prepared binding")
        by_name = {e["label"]: e for e in selected + setup}
        require(len(selected) + len(setup) == len(by_name) and
                "geometryOverlap" in {e["label"] for e in selected}, "Missing or duplicate stage at a crossing")
        visit.update(prepared=prepared[0] if prepared else 0,
                     transferSteps=[dict(frame=int(e["frame"]), bytes=e["value"], ns=e["durationNs"])
                                    for e in prior],
                     preparedNs={e["label"]: e["durationNs"] for e in setup})
        visit.update(staticUploadBytes=by_name["staticUpload"]["value"],
                     overlapBytes=by_name["geometryOverlap"]["value"],
                     tableBytes=by_name.get("displayTables", {}).get("value", 0),
                     stagesNs={e["label"]: e["durationNs"] for e in selected if e["unit"] == "span"})
    activation = summarize([visit["activateNs"] / 1e6 for visit in visits], deadlines=(60, 120))
    return dict(activationMedianMs=activation["median"], activationWorstMs=activation["max"],
                maxOverlapBytes=max(v["overlapBytes"] for v in visits),
                staticUploadBytes=sum(v["staticUploadBytes"] for v in visits))


def measure(args):
    area = ROOT / "out" / "Benchmarks"
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,62}", args.name), "Use a simple new run name")
    require(not any(p.is_symlink() or p.is_junction() for p in (area, area.parent)), "Redirected output")
    dest = area / args.name
    history = args.history.resolve(strict=True)
    tape = history / TAPE
    games = {"reference": args.reference.resolve(strict=True),
             "candidate": (args.candidate or args.reference).resolve(strict=True)}
    require(bool(args.candidate) == bool(args.candidate_revision), "Specify both candidate and revision")
    builds, sources = {}, {}
    for side, game in games.items():
        binary, sources[side] = payload(game)
        revision = (args.candidate_revision if side == "candidate" else None) or args.reference_revision
        builds[side] = dict(revision=revision, sha256=binary)
    require(sources["reference"] == sources["candidate"], "Different assets or scripts")
    hardware = dict(cpu=platform.processor(), logicalCpus=os.cpu_count(), os=platform.platform())
    context = dict(hardware=hardware, configuration="Release", workers="Player defaults", presentation="offscreen",
                   cache="separate warmed application caches", resolution="640x360", inputs=sources["reference"],
                   quality="Sunspire on-demand ray queries", instrumentation="benchmark-csv, diagnostics, trace",
                   validation=False, tape=digest(tape), harness=identity([digest(__file__),
                       digest(ROOT / "Tests/TelemetryTravel.py"), digest(ROOT / "Samples/Starline/Checks/PlayerProcess.py")]))
    expected = dict(world="520f8bc36e6a83d7", image=digest(history / "core273/Stream2/End.png"),
                    ticks=1592, frames=398, entries=[226, 685, 900, 1346])
    data = series("Sunspire", args.pairs, context, builds, expected)
    data.update(firstUse=[], startedUtc=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()))
    dest.mkdir(parents=True, exist_ok=False)
    save(dest / "Plan.json", data)
    env = dict(os.environ, SDL_VIDEO_DRIVER="invalid-driver", SDL_AUDIO_DRIVER="cosmic-missing-driver")
    try:
        for index, side in enumerate([*games, *order(args.pairs)]):
            folder = dest / f"{index:02}-{side}"
            folder.mkdir()
            flags = [games[side] / "Play.exe", "--size", context["resolution"], "--verify", "--no-checkpoints",
                     "--diagnostics", "--trace", folder / "Trace.json", "--replay", tape, "--benchmark-csv",
                     folder / "Frames.csv", "--capture", folder / "Finish.png", "--pipeline-cache", dest / (side + "-cache")]
            with (folder / "Player.log").open("xb") as log:
                code = run_player(flags, output=log, cwd=folder, env=env, usage=folder / "Process.json")
            require(code == 0, f"Player exited with {code} at {folder.name}")
            result = check(folder, history, False)
            text = (folder / "Player.log").read_text(encoding="utf-8-sig")
            gpu = sample(text, r"Vulkan: ([^\r\n]+)")
            driver = sample(text, r"Benchmark driver: ([^\r\n]+)")
            if not index:
                hardware.update(gpu=gpu)
                context.update(driver=driver)
            require((hardware["gpu"], context["driver"]) == (gpu, driver) and "Viewport: 640 x 360" in text
                    and "Tracing: Vulkan ray queries" in text, "Device or graphics configuration changed")
            entries = result["visits"]
            metrics = stages(folder, entries)
            outcome = {k: result[k] for k in ("world", "image", "ticks", "frames")}
            outcome.update(entries=[visit["tick"] for visit in entries])
            require(outcome == expected, "Replay output changed")
            result.update(cacheBytes=int(sample(text, r"Pipeline cache (\d+) bytes loaded")),
                          pipelineHits=int(sample(text, r"(\d+) application hits across")),
                          path=folder.name, process=load(folder / "Process.json"), logHash=digest(folder / "Player.log"))
            require((index < 2) == (result["cacheBytes"] == 0), "Unexpected pipeline cache state")
            if index < 2:
                observation = dict(side=side, metrics=metrics, outcome=outcome, details=result)
                data["firstUse"].append(observation)
            else:
                record(data, side, metrics, outcome, result)
                observation = data["runs"][-1]
            save(folder / "Observation.json", observation)
            print(folder.name, metrics, flush=True)
        for side, game in games.items():
            require(payload(game) == (builds[side]["sha256"], sources[side]), "Export changed")
        require(digest(tape) == context["tape"], "Replay changed")
    except Exception as exc:
        data["failure"] = str(exc)
        save(dest / "Failure.json", data)
        raise
    save(dest / "Series.json", data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--history", type=Path, default=ROOT / "build", help="Read-only historical replay and images")
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--reference-revision", required=True)
    parser.add_argument("--candidate", type=Path, help="Omit for repeatability trials")
    parser.add_argument("--candidate-revision")
    parser.add_argument("--name", required=True)
    parser.add_argument("--pairs", type=int, default=4)
    measure(parser.parse_args())
