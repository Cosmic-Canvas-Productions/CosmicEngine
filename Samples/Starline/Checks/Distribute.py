"""Compare the CLI and Studio exports, then create and verify a local ZIP."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import csv
import stat
import subprocess
import sys
import zipfile

sys.stdout.reconfigure(encoding='utf-8')
if not __debug__:
    sys.exit('Run without -O')
args=argparse.ArgumentParser(description=__doc__)
args.add_argument('player',type=Path)
args.add_argument('repeat',type=Path)
args.add_argument('output',type=Path)
opt=args.parse_args()
source=opt.player.resolve(strict=True)
repeat=opt.repeat.resolve(strict=True)
ready=opt.output.resolve()
stage=ready/'Starline'
archive=ready/'Starline-Windows-x64.zip'

def normal(p):
    assert not p.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT, p
    assert p.resolve(strict=True)==p, p

for folder in (source,repeat):
    normal(folder)

def digest(file):
    with file.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()

def distinct(folder):
    assert not os.path.lexists(folder),folder

def write(file,data):
    with file.open('x',encoding='utf-8',newline='\n') as f:
        f.write(data)

def contents(folder):
    normal(folder)
    found={}
    for file in sorted(folder.rglob('*')):
        normal(file)
        if file.is_dir():
            assert file.parent==folder and file.name in ('Scripts','Assets','licenses')
            continue
        name=file.relative_to(folder).as_posix()
        assert file.is_file() and len(name)<128 and name.isascii() and ':' not in name
        found[name]=(file.stat().st_size,digest(file))
    return found

game=contents(source)
build=json.loads((source/'Game.cosmicbuild').read_text(encoding='utf-8-sig'))
assert build['name']=='Starline' and build['id']=='fcaa6573-d445-4a5f-8d02-441d3355e19f'
# Verify the declared file set and the notices the Player must ship.
# New runtime dependencies can change the total without changing the game.
count=len(build['files'])
assert len(game)==count+1
assert build['meshCodecs'] is True and build['textureCodecs'] is True
assert {'licenses/TextureCodecs.txt','licenses/draco.txt','licenses/meshoptimizer.txt'}<=game.keys()
assert game=={'Game.cosmicbuild':game['Game.cosmicbuild'],**{x['path']:(x['bytes'],x['sha256']) for x in build['files']}}
assert game['Scripts/Game.dll'][1]==build['scripts']
assert build['animation']['slots']==1 and build['audio'] is True

def check(folder,log=None):
    assert contents(folder)==game
    if log is not None:
        with log.open('xb') as f:
            subprocess.run([folder/'Play.exe','--verify-build'],check=True,cwd=ready,timeout=60,stdout=f,
                           stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW)
        text=log.read_text(encoding='utf-8-sig')
        assert f'Verified Starline, {count} game files, 315 objects, world=b31b87d8f1ae7dc3' in text
        assert 'Verified audio clips=16 voices=16 bytes=25641600' in text
        assert contents(folder)==game
    print('Matched',len(game),'files and',sum(n for n,h in game.values()),'bytes in',folder)

def check_zip(path):
    normal(path)
    with zipfile.ZipFile(path,'r') as z:
        assert len(z.infolist())==len(game)
        assert set(z.namelist())=={'Starline/'+name for name in game}
        for name,(size,h) in game.items():
            entry=z.getinfo('Starline/'+name)
            assert entry.file_size==size
            with z.open(entry,'r') as f:
                assert hashlib.file_digest(f,'sha256').hexdigest()==h
    print('Read and verified all ZIP entries in',path,digest(path))

distinct(ready)
ready.mkdir()
normal(ready)
assert source != repeat
check(repeat)
with (ready/'RepeatExport.csv').open('x',encoding='utf-8',newline='') as stream:
    writer=csv.writer(stream)
    writer.writerow(['File','Bytes','SHA256'])
    for name,(size,h) in game.items():writer.writerow([name,size,h])
with zipfile.ZipFile(archive,'x',compression=zipfile.ZIP_DEFLATED,compresslevel=6) as z:
    for name in game:
        z.write(source/name,'Starline/'+name)
check_zip(archive)
distinct(stage)
with zipfile.ZipFile(archive) as z:
    z.extractall(ready)
check(stage,ready/'Stage.log')
write(ready/'Files.sha256',''.join(f'{h}  Starline/{p}\n' for p,(n,h) in game.items()))
print('Verified both exports, ZIP entries and extracted game')
