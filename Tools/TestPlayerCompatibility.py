"""Check Windows x64 players from trusted 284, UI and recorder release directories.

Each directory contains Cosmic.Player.dll, its runtime files and CosmicNative.dll.
The test uses only temporary copies. It never launches a game or loads a project.
"""
import argparse
import ctypes
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile


def identity(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify(players):
    managed = ("Cosmic.Player.dll", "Cosmic.Player.deps.json",
               "Cosmic.Player.runtimeconfig.json", "Cosmic.dll")
    for expected, folder in players.items():
        path = folder / "CosmicNative.dll"
        host = ctypes.CDLL(str(path))
        observed = (host.cosmic_player_version(), host.cosmic_player_settings_size())
        if observed != (50, expected):
            raise RuntimeError(f"{path} returned {observed}, expected ABI 50 and {expected} bytes")
        print(f"Settings {expected}, ABI 50, native {identity(path)}, managed {identity(folder / managed[0])}")

    for native, folder in players.items():
        with tempfile.TemporaryDirectory(prefix="CosmicPlayer-") as work:
            root = Path(work)
            shutil.copyfile(folder / "CosmicNative.dll", root / "CosmicNative.dll")
            for settings, source in players.items():
                for name in managed:
                    shutil.copyfile(source / name, root / name)
                # The layout check precedes the output path check. Even a matching
                # pair must refuse the intentionally invalid destination.
                run = subprocess.run(
                    ["dotnet", managed[0], "--authored", "--scene", "missing.scene.json",
                     "--catalog", "missing.catalog", "--capture", "invalid.txt"],
                    cwd=root, capture_output=True, text=True, timeout=30)
                expected = ("Supply a frame count and a new PNG" if settings == native
                            else "Incompatible player layout")
                if (run.returncode != 1 or expected not in run.stderr or
                        {f.name for f in root.iterdir()} != {*managed, "CosmicNative.dll"}):
                    raise RuntimeError(f"Managed {settings}, native {native} failed with {run!r}")
                print(f"Managed {settings}, native {native} passed ({expected})")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("baseline", "ui", "recorder"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--application", type=Path, help="160-byte application-directory build")
    parser.add_argument("--origin", type=Path, help="168-byte game-origin build")
    args = parser.parse_args()
    verify({size: path.resolve() for size, path in (
        (120, args.baseline), (144, args.ui), (152, args.recorder),
        (160, args.application), (168, args.origin)) if path is not None})
