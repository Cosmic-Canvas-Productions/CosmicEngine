"""Prove a saved edit survives a fresh Studio process, using a disposable project."""
import argparse
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
from Studio import Agent, require


def digest(path):
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


@contextmanager
def session(studio, game, folder, **grants):
    folder.mkdir()
    client = Agent(studio, game/'Game.cosmicproject', folder, True, **grants)
    try:
        client.start()
        yield client
    finally:
        client.close()


def save_args(state):
    return dict(revision=state['revision'], version=state['version'], id=state['activeId'],
                savedDigest=state['savedDigest'])


def item(client):
    return client.call('scene_get', id='3')['objects'][0]


def export(client, game, expected_name):
    plan = client.call('studio_export_info')
    require(not plan['modified'] and plan['revision'] == client.state['revision'], 'Unexpected draft')
    client.call('studio_export_game', revision=plan['revision'], sources='stale', reject=True)
    receipt = client.call('studio_export_game', revision=plan['revision'], sources=plan['sources'])
    root = (game / receipt['directory']).resolve(strict=True)
    require(root.parent == game/'Builds' and receipt['sources'] == plan['sources'] and
            digest(root/'Game.cosmicbuild') == receipt['manifest'], 'Wrong export receipt')
    scene = json.loads((root/'Assets/Game.scene.json').read_text(encoding='utf-8-sig'))
    require(next(d for d in scene['objects'] if d['id'] == '3')['name'] == expected_name,
            'Export used another scene')
    verdict = subprocess.run([root/'Play.exe', '--verify-build'], cwd=client.dest,
                             capture_output=True, check=True, timeout=90)
    require(b'Verified Starline' in verdict.stdout, 'Exported game failed inspection')
    (client.dest/'Verify.log').write_bytes(verdict.stdout)
    (client.dest/'Build.json').write_text(json.dumps(receipt, indent=2), encoding='utf-8')
    return root


def run(studio, source, out):
    ref = json.loads(Path(__file__).with_name('Reference.json').read_text(encoding='utf-8'))
    require(studio.name == 'Cosmic.Studio.dll' and
            digest(source/'API/Cosmic.dll') == digest(studio.with_name('Cosmic.dll')),
            'Choose the same kit used to prepare Starline')
    require(json.loads((source/'Game.cosmicproject').read_text(encoding='utf-8-sig'))['id'] == ref['id'],
            'Unexpected project identity')
    out.mkdir()
    game = out/'Working copy'
    # Never edit the supplied scene. Only include the editable inputs and the
    # matched API in this copy. No prior compiled game, cache or save comes in.
    game.mkdir()
    for path in ('Game.cosmicproject', 'Game.csproj', 'API/Cosmic.dll', *ref['assets']):
        (game/path).parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(source/path, game/path)
    shutil.copytree(source/'Scripts', game/'Scripts')
    (game/'Scenes').mkdir()
    scene = game/'Assets/Game.scene.json'
    original = digest(scene)
    name = 'Rail 01 · Δ'
    with session(studio, game, out/'Edit', save=True) as agent:
        start = agent.call('studio_levels')
        require(not start['modified'] and start['canSave'] and start['activeId'] == '0' and
                start['savedDigest'].lower() == original, 'Unexpected starting scene')
        rail = item(agent)
        require(rail['name'] == 'Rail 01', 'Missing rail')
        local = rail['local'].copy()
        local[12] += 0.125
        agent.change('scene_transform_batch', changes=[dict(id='3', parent=rail['parent'], local=local)])
        require(item(agent)['local'] == local, 'Transform was lost')
        agent.call('scene_rename', revision=start['revision'], id='3', name=name, reject=True)
        agent.change('scene_undo')
        require(item(agent)['local'] == rail['local'], 'Undo failed')
        agent.change('scene_rename', id='3', name=name)
        agent.change('scene_undo')
        require(item(agent)['name'] == rail['name'], 'Undo changed identity')
        agent.change('scene_redo')
        require(item(agent)['name'] == name, 'Redo failed')
        dirty = agent.call('studio_levels')
        require(dirty['modified'], 'Edit missing from Studio')
        agent.call('studio_save_level', **save_args(start), reject=True)
        bad = save_args(dirty)
        bad['savedDigest'] = '0'*64
        agent.call('studio_save_level', **bad, reject=True)
        require(digest(scene) == original, 'Rejected save wrote a file')
        receipt = agent.call('studio_save_level', **save_args(dirty))
        saved = digest(scene)
        require(not receipt['warning'] and saved != original and receipt['savedDigest'].lower() == saved and
                not agent.call('studio_levels')['modified'], 'Save failed')
    with session(studio, game, out/'Reopen', export=True) as agent:
        require(item(agent)['name'] == name and item(agent)['local'] == rail['local'] and
                agent.call('studio_levels')['savedDigest'].lower() == saved, 'Edited scene did not reopen')
        before = agent.pose()
        agent.frame('Reopened')
        agent.change('play_begin')
        agent.change('play_step', ticks=25, taps=['Launch'])
        agent.frame('Running')
        agent.change('play_end')
        require(agent.pose() == before and item(agent)['name'] == name, 'Stop lost the saved edit')
        export(agent, game, name)
    require(digest(scene) == saved and digest(source/'Assets/Game.scene.json') == original,
            'Play or export replaced the scene')
    print('Starline passed transform, undo, redo, stale requests, save, reopen, play, stop and changed export')


if __name__ == '__main__':
    sys.stdout.reconfigure(encoding='utf-8')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('studio', type=Path)
    parser.add_argument('project', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--export-original', action='store_true',
                        help='Also export the supplied project to a new folder under its Builds directory')
    args = parser.parse_args()
    run(args.studio.resolve(strict=True), args.project.resolve(strict=True), args.output.resolve())
    if args.export_original:
        source = args.project.resolve(strict=True)
        with session(args.studio.resolve(strict=True), source, args.output.resolve()/'Original', export=True) as agent:
            print('Studio export', export(agent, source, 'Rail 01'))
