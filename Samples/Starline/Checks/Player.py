"""Verify the exported game against a direct C# course. Uses only private save slots."""
from pathlib import Path
import argparse
import csv
import ctypes
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import time

if not __debug__:
    sys.exit('Run without -O')
parser=argparse.ArgumentParser()
parser.add_argument('game',type=Path)
parser.add_argument('proof',type=Path)
parser.add_argument('dest',type=Path)
parser.add_argument('modes',nargs='+',choices=['preview','tap','direct','replay','split','auto','speed','raster'])
parser.add_argument('--size',default='1280x720')
parser.add_argument('--cache',type=Path)
args=parser.parse_args()
assert re.fullmatch(r'[1-9]\d{1,3}x[1-9]\d{1,3}',args.size)
game=(args.game/'Play.exe').resolve(strict=True)
ref=args.proof.resolve(strict=True)
dest=args.dest.resolve()
dest.mkdir()
cache=args.cache.resolve() if args.cache else dest/'Pipeline'
assert not cache.exists() or cache.is_dir()
def sha(path):
    with path.open('rb') as file:return hashlib.file_digest(file,'sha256').hexdigest()
def image(path):
    with path.open('rb') as file:
        raw=file.read(24)
        assert raw[:8]==b'\x89PNG\r\n\x1a\n' and struct.unpack_from('>2I',raw,16)==tuple(map(int,args.size.split('x')))
    return sha(path)
def wav(path):
    d=path.read_bytes()
    assert d[:4]==b'RIFF' and struct.unpack('<I',d[4:8])[0]==len(d)-8 and d[8:16]==b'WAVEfmt '
    assert struct.unpack_from('<HHIIHHH',d,20)==(3,2,48000,384000,8,32,0)
    assert d[38:42]==b'fact' and d[50:54]==b'data'
    assert struct.unpack_from('<I',d,54)[0]==len(d)-58==struct.unpack_from('<I',d,46)[0]*8
    return d[58:]
def rows(filename):
    with filename.open(encoding='utf-8-sig',newline='') as file:return list(csv.DictReader(file))
class MemoryCounters(ctypes.Structure):
    _fields_=[('size',ctypes.c_uint32),('faults',ctypes.c_uint32)]+[
        (name,ctypes.c_size_t) for name in ('peakWorkingSet','workingSet','peakPaged','paged',
                                           'peakNonpaged','nonpaged','commit','peakCommit')]

def memory(process):
    # Query the kernel high-water marks on our own child. Keep the process
    # handle open until collection, even when the game has already exited.
    counters=MemoryCounters()
    counters.size=ctypes.sizeof(counters)
    if not ctypes.windll.kernel32.K32GetProcessMemoryInfo(
            ctypes.c_void_p(int(process._handle)),ctypes.byref(counters),counters.size):
        raise ctypes.WinError()
    return counters.peakWorkingSet,counters.peakCommit

def launch(file,flags,window=False):
    env=os.environ.copy()
    if window:env.pop('SDL_VIDEO_DRIVER',None)
    else:env['SDL_VIDEO_DRIVER']='invalid-driver'
    env['SDL_AUDIO_DRIVER']='cosmic-missing-driver'
    env['VK_LAYER_VALIDATE_SYNC']='1'
    start=time.monotonic()
    with file.open('xb') as f, subprocess.Popen([game,*map(str,flags)],stdout=f,stderr=subprocess.STDOUT,
            env=env,cwd=dest,creationflags=subprocess.CREATE_NO_WINDOW) as p:
        try:
            p.wait(timeout=2400)
        except subprocess.TimeoutExpired:
            p.kill()
            raise
        if p.returncode==0 and file.name=='Player.log':
            peak,commit=memory(p)
            assert peak>0 and commit>0
            with file.with_suffix('.usage.json').open('x') as out:
                json.dump(dict(seconds=time.monotonic()-start,peakWorkingSetBytes=peak,
                               peakCommitBytes=commit),out,indent=2)
    log=file.read_text(encoding='utf-8-sig',errors='replace')
    if p.returncode!=0:raise ValueError(f'{file.name} code {p.returncode}\n{log[-1800:]}')
    return log
trace=rows(ref/'Trace.csv')
inputs=json.loads((ref/'Input.json').read_text(encoding='utf-8-sig'))
pcm=(ref/'Run.f32').read_bytes()
assert len(trace)==sum(i['ticks'] for i in inputs)==6420 and len(pcm)==6420*3200
assert trace[-1]['won']=='True' and int(trace[-1]['score'])==11200
def cut(start,end):
    offset=0
    steps=[]
    for step in inputs:
        stop=offset+step['ticks']
        a,b=max(start,offset),min(end,stop)
        if b>a:
            steps.append({**step,'ticks':b-a,'taps':step['taps'] if a==offset else []})
        offset=stop
    assert sum(i['ticks'] for i in steps)==end-start
    return steps
def expect(log,*strings):
    for message in strings:
        if message not in log:raise ValueError(f'Missing {message!r}\n{log[-1600:]}')
    assert all(term not in log for term in ('VUID-','Validation Error','Unhandled exception','Access violation'))
def session(tag,first,last,slot=None,replay=None,auto=False,perf=False,raster=False):
    assert last>first and (last-first)%4==0
    local=last-first
    frame=trace[last-1]
    d=dest/tag
    d.mkdir()
    flags=['--size',args.size,'--diagnostics','--pipeline-cache',cache,'--capture',d/'Player.png',
           '--benchmark-csv',d/'Frames.csv']
    if raster:flags+=['--raster']
    if not perf:
        flags+=['--validation','--audio-out',d/'Stereo.wav','--profile','scripts','--profile-csv',d/'Scripts.csv']
    if not auto and not perf:flags+=['--verify']
    if replay:
        flags+=['--replay',replay]
    else:
        tape=d/'Tape.json'
        tape.write_text(json.dumps(cut(first,last)),encoding='utf-8')
        flags+=['--frames',local//4,'--input',tape]
    if slot:
        flags+=['--use-save-profile','--checkpoint-directory',slot]
    else:
        flags+=['--no-checkpoints']
        if not replay and not perf:flags+=['--record',d/'Controls.creplay']
    log=launch(d/'Player.log',flags)
    expect(log,'Managed fixed callback bytes=0','Character ready controllers=1',
           f'Starline frames={local//4} ticks={local} retries=0 droppedTicks=0 world={frame["world"]}',
           f'Audio ticks={last} hash={frame["audio"]}',f'Game UI tick={last} hash={frame["ui"]}',
           'clipped=0 ignored=0','stolen=0 refused=0','droppedEvents=0')
    if not perf:
        expect(log,'Validation errors: 0',f'Saved {local*400} stereo frames')
        assert wav(d/'Stereo.wav')==pcm[3200*first:3200*last],f'Audio disagreement in {tag}'
        profile=rows(d/'Scripts.csv')
        assert len(profile)==min(2048,local)
        assert all(row['FailedStage']=='Complete' and int(row['ManagedBytes'])==0 for row in profile)
        if not auto:
            expect(log,f'Headless replay matched all 315 world matrices at tick {local}',
                   f'Headless audio matched through tick {last} hash={frame["audio"]}')
        if not slot and not replay and last==len(trace):
            assert sha(d/'Controls.creplay')==sha(ref/'Starline.creplay')
    if slot:
        if auto:expect(log,'Checkpoint published generation')
        else:expect(log,f'Headless play matched 2 saved records at game tick {last}')
        summary=json.loads(launch(d/'Info.json',['--checkpoint-directory',slot,'--checkpoint-slot','0','--checkpoint-info']))
        assert summary['Tick']==str(last) and summary['Records']==2 and summary['Slot']=='0'
        assert summary['GameStates']==0 and summary['Selected']==summary['Latest']
        assert not summary['Writable'] and not summary['Recovered']
    result=dict(tag=tag,start=first,last=last,world=frame['world'],ui=frame['ui'],audio=frame['audio'],
                image=image(d/'Player.png'),path=d.name)
    print(tag,first,last,frame['world'],frame['ui'],frame['audio'],result['image'][:16],flush=True)
    return result
def window():
    # The hidden window test holds W on the first frame, which starts a game.
    # Tap Cancel during boarding, then the window fixture presses Space to restart.
    assert args.size=='1280x720'
    d=dest/'Pointer'
    d.mkdir()
    common=['--size',args.size,'--no-checkpoints','--verify','--diagnostics','--validation','--pipeline-cache',cache]
    live=launch(d/'Window.log',common+['--window-check','--window-tap','1200','60','--frames','8',
                    '--capture',d/'Window.png','--record',d/'Controls.creplay'],True)
    again=launch(d/'Replay.log',common+['--capture',d/'Replay.png','--replay',d/'Controls.creplay',
                  '--audio-out',d/'Replay.wav'])
    expect(live,'Window tap action=7')
    for log in (live,again):
        expect(log,'Managed fixed callback bytes=0','Headless replay matched all 315 world matrices at tick 25',
               'Validation errors: 0','clipped=0 ignored=0','stolen=0 refused=0','Headless audio matched through tick 25')
    pattern=r'(?:world=|Audio ticks=25 hash=|Game UI tick=25 hash=)([0-9a-f]{16})'
    matches=re.findall(pattern,live)
    assert len(matches)==3 and matches==re.findall(pattern,again)
    assert len(wav(d/'Replay.wav'))==25*3200
    print('Window',*matches,flush=True)
    return dict(tag='Pointer',world=matches[0],audio=matches[1],ui=matches[2],
                image=image(d/'Window.png'),replay=image(d/'Replay.png'),path=d.name)
proof=[]
print('Testing',game,sha(game),'at',args.size,flush=True)
for mode in args.modes:
    if mode=='preview':
        proof.append(session('Station',0,96))
        proof.append(session('Count',0,236))
        proof.append(session('Course',0,592))
    elif mode=='tap':proof.append(window())
    elif mode=='direct':proof.append(session('Direct',0,6420))
    elif mode=='replay':
        player=dest/'Direct/Controls.creplay'
        proof.append(session('Replay',0,6420,replay=player if player.exists() else ref/'Starline.creplay'))
        if player.exists():
            assert image(dest/'Replay/Player.png')==image(dest/'Direct/Player.png')
            assert sha(dest/'Replay/Stereo.wav')==sha(dest/'Direct/Stereo.wav')
    elif mode=='split':
        slot=dest/'SplitSaves'
        slot.mkdir()
        start=0
        # The 2048-tick profile ring retains every step of each launch.
        for key,end in [('Jump',1200),('Bridge',2620),('Morning',4204),('Approach',6120),('Result',6420)]:
            proof.append(session(key,start,end,slot))
            start=end
    elif mode=='auto':
        slot=dest/'AutoSaves'
        slot.mkdir()
        proof.append(session('Automatic',0,6420,slot,auto=True))
    elif mode in ('speed','raster'):
        proof.append(session(mode.capitalize(),0,6420,perf=True,raster=mode=='raster'))
(dest/'Review.json').write_text(json.dumps(proof,indent=2)+'\n',encoding='utf-8')
print('Completed',len(proof),'checks',flush=True)
