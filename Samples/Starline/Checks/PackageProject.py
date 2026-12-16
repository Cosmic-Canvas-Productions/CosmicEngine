"""Package an editable Starline project, extract it, and verify every file."""
import argparse
import hashlib
import json
from pathlib import Path
import zipfile


def sha(path):
    with path.open('rb') as src:
        return hashlib.file_digest(src, 'sha256').hexdigest()


def package(kit, project, dest):
    source = Path(__file__).resolve().parents[1]
    reference = json.loads((source/'Checks/Reference.json').read_text(encoding='utf-8'))
    files = {}

    def add(root, name, expected=None):
        path = root/name
        if not path.resolve(strict=True).is_relative_to(root) or name in files:
            raise ValueError(f'Unexpected path {name}')
        actual = sha(path)
        if expected and actual != expected:
            raise ValueError(f'Unexpected contents in {name}')
        files[name] = path, actual

    for name in ('Game.cosmicproject', 'Game.csproj', 'Starline.creplay', 'Scenes/.gitkeep',
                 'Scripts/Boots.cs', 'Scripts/Display.cs', 'Scripts/Footing.cs',
                 'Scripts/Performance.cs', 'Scripts/Platform.cs', 'Scripts/Route.cs'):
        add(project, name, sha(source/name))
    add(project, 'API/Cosmic.dll', sha(kit/'bin/Cosmic.Studio/release/Cosmic.dll'))
    # Older kits have no pin. Never drop or synthesize one during packaging.
    engine = kit/'bin/Cosmic.Engine.json'
    if engine.exists() or (project/'Game.cosmicversion').exists():
        pin = json.loads((project/'Game.cosmicversion').read_text(encoding='utf-8-sig'))
        descriptor = json.loads((kit/'CosmicStudio.json').read_text(encoding='utf-8-sig'))
        profile = json.loads(engine.read_text(encoding='utf-8-sig'))
        if (pin['cosmicVersion'] != 1 or pin['projectId'] != reference['id'] or pin['policy'] != 'pinned' or
                pin['preferredEngine']['contentId'] != descriptor['contentId'] or
                pin['preferredEngine']['version'] != profile['version'] or
                pin['requirements']['sceneFormat'] != 2 or pin['requirements']['content'] != 'character' or
                not {'audio', 'character', 'game-ui'}.issubset(pin['requirements']['required']) or
                pin['requirements']['apiHash'].lower() != files['API/Cosmic.dll'][1]):
            raise ValueError('Unexpected Starline engine pin')
        add(project, 'Game.cosmicversion')
    for name, fingerprint in reference['assets'].items():
        add(project, name, fingerprint)
    # Include the generator inputs and verification sources, never compiler
    # artifacts, project caches, user files, builds or saved progress.
    for name in ('.gitignore', '.gitattributes', 'README.md', 'Prepare.ps1', 'Verify.ps1',
                 'Art/Station.py', 'Art/Setup.py', 'Art/Route.json', 'Score/Program.cs',
                 'Score/Starline.Score.csproj', 'Checks/Reference.json', 'Checks/CMakeLists.txt'):
        add(source, name)
    for path in (source/'Checks').iterdir():
        if path.is_file() and path.suffix in ('.py', '.ps1', '.cs', '.cpp', '.csproj'):
            add(source, path.relative_to(source).as_posix())
    archive = dest/'Starline-Editable.zip'
    with zipfile.ZipFile(archive, 'x', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as output:
        for name, (path, _) in sorted(files.items()):
            output.write(path, 'Starline/'+name)
    extracted = dest/'Editable'
    extracted.mkdir()
    with zipfile.ZipFile(archive) as player:
        expected = {'Starline/'+name for name in files}
        if len(player.namelist()) != len(expected) or set(player.namelist()) != expected:
            raise ValueError('Unexpected editable archive entries')
        player.extractall(extracted)
    for name, (_, expected) in files.items():
        if sha(extracted/'Starline'/name) != expected:
            raise ValueError(f'Incorrectly extracted file {name}')
    print(f'Verified {len(files)} editable files, {archive.stat().st_size} bytes, SHA-256 {sha(archive)}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kit', type=Path)
    parser.add_argument('project', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    package(*(p.resolve(strict=True) for p in (args.kit, args.project, args.output)))
