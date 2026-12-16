"""Replay a Starline save across original and migrated players in private profiles."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess

from MigrationEvidence import digest, read, require, rows


def payload(folder):
    files = {f.relative_to(folder).as_posix(): digest(f) for f in folder.rglob("*") if f.is_file()}
    require(len(files) == 24 and "Play.exe" in files, f"Unexpected game contents in {folder}")
    return files


def launch(app, flags, log, out):
    with log.open("xb") as output:
        result = subprocess.run([app, *map(str, flags)], cwd=out, stdin=subprocess.DEVNULL,
                                stdout=output, stderr=subprocess.STDOUT, timeout=300,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
                                env=dict(os.environ, SDL_AUDIO_DRIVER="cosmic-missing-driver",
                                         SDL_VIDEO_DRIVER="invalid-driver"))
    body = read(log)
    require(result.returncode == 0, f"{app} returned {result.returncode}\n{body[-1000:]}")
    return body


def validate(history, old, new, out):
    ref = history/"core286/Course3"
    trace = rows(history/"core286/Proof14/clean/Trace.csv")
    require(len(trace) == 6420, "Incomplete original Starline course")
    saves = out/"Saves"
    saves.mkdir()
    previous = 0
    checks = []
    playback = ["--use-save-profile", "--verify", "--validation", "--diagnostics",
                "--size", "1280x720", "--pipeline-cache", out/"Pipeline"]
    schedule = [(old, "Jump", 1200), (new, "Bridge", 2620), (old, "Morning", 4204),
                (new, "Approach", 6120), (new, "Result", 6420)]
    for generation, (app, name, tick) in enumerate(schedule, 1):
        stage = out/name
        stage.mkdir()
        profile = ["--checkpoint-directory", saves]
        log = launch(app, [*profile, *playback, "--input", ref/name/"Tape.json", "--frames", (tick-previous)//4,
                           "--capture", stage/"Player.png", "--audio-out", stage/"Stereo.wav"], stage/"Player.log", out)
        info = json.loads(launch(app, [*profile, "--checkpoint-slot", 0, "--checkpoint-info"], stage/"Info.json", out))
        require(info["Latest"] == info["Selected"] == str(generation) and not info["Recovered"] and
                info["Tick"] == str(tick), f"Unexpected save generation for {name}")
        expected = trace[tick-1]
        for token in ("Validation errors: 0", "Managed fixed callback bytes=0",
                      f"Headless replay matched all 315 world matrices at tick {tick-previous}",
                      f"Headless play matched 2 saved records at game tick {tick}",
                      f"Audio ticks={tick} hash={expected['audio']}", f"Game UI tick={tick} hash={expected['ui']}",
                      f"droppedTicks=0 world={expected['world']}"):
            require(token in log, f"Missing {token} in {name}")
        record = {"build": "original" if app == old else "candidate", "case": name,
                  "tick": tick, "generation": generation}
        for filename in ("Player.png", "Stereo.wav", "Info.json"):
            record[filename] = digest(stage/filename).lower()
            require(record[filename] == digest(ref/name/filename).lower(), f"{name} changed {filename}")
        print(record["build"], name, tick, "matched 315 matrices, UI, audio, image and save receipt", flush=True)
        checks.append(record)
        previous = tick

    # Start again from a separate copy of the archived tick 6,120 slot.
    prior = out/"Existing"
    slot = Path("fcaa6573d4454a5f8d02441d3355e19f/slot-0/save-0000000000000004.csave")
    (prior/slot).parent.mkdir(parents=True)
    shutil.copyfile(ref/"SplitSaves"/slot, prior/slot)
    log = launch(new, ["--checkpoint-directory", prior, *playback, "--input", ref/"Result/Tape.json",
                       "--frames", 75, "--capture", out/"Restore.png", "--audio-out", out/"Restore.wav"],
                 out/"Restore.log", out)
    require(digest(out/"Restore.png") == digest(ref/"Result/Player.png") and
            digest(out/"Restore.wav") == digest(ref/"Result/Stereo.wav") and
            "Headless play matched 2 saved records at game tick 6420" in log and "Validation errors: 0" in log,
            "Archived save did not reproduce the ending")
    print("Resumed the original tick 6,120 checkpoint through tick 6,420", flush=True)
    return checks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--history", required=True, type=Path, help="Local historical build tree")
    parser.add_argument("--trusted-original-copy", required=True, type=Path, help="Private copy from PriorGames")
    parser.add_argument("--trusted-player", required=True, type=Path, help="Verified new Starline game folder")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    history = args.history.resolve(strict=True)
    old = args.trusted_original_copy.resolve(strict=True)
    new = args.trusted_player.resolve(strict=True)
    work = args.output.resolve()
    require(old != new and not any(p.is_relative_to(history) for p in (old, new, work)) and
            not any(work.is_relative_to(p) for p in (old, new)), "Use distinct private copies and a fresh profile")
    before, after = payload(old), payload(new)
    require(before == payload(history/"Phase1B/Legacy/Historic/Starline") and before != after,
            "Expected the original game and a separate migrated build")
    work.mkdir(parents=True)
    report = validate(history, old/"Play.exe", new/"Play.exe", work)
    require(report == json.loads(read(history/"Phase1B/Legacy/CrossSave/Checks.json")),
            "The original Phase 1B continuity evidence changed")
    require(payload(old) == before and payload(new) == after, "A player modified the game directory")
    (work/"Checks.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
