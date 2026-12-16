"""Independent checks for one of the recorded Starline passes."""
from pathlib import Path
import argparse
import csv
import hashlib
import json
import re
import struct
import sys
import zlib

if not __debug__:
    sys.exit('Run without -O')
args=argparse.ArgumentParser(description=__doc__)
args.add_argument('results',type=Path)
args.add_argument('kind',choices=['station','short','game'])
args.add_argument('--compare-images',action='store_true')
opt=args.parse_args()
out=opt.results.resolve(strict=True)
label={'station':'StationFilm','short':'ShortFilm','game':'Film'}[opt.kind]
folder=out/label
proof=out/'Proof/clean'
station=out/'Runs/Station'
ticks=6420 if opt.kind=='game' else 96
fps=30 if opt.kind=='station' else 60
width,height=(1280,720) if fps==30 else (1920,1080)
step=120//fps
total=ticks//step
def sha(file):
    with file.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()
with (proof/'Trace.csv').open(encoding='utf-8-sig') as f:
    trace=list(csv.DictReader(f))
assert len(trace)==6420
event=trace[ticks-1]
assert int(event['tick'])==ticks
log=(out/'Logs'/(label+'.log')).read_text(encoding='utf-8-sig')
for expected in ['Character ready controllers=1 slots=1 clips=5 joints=19',
        f'Starline frames={total} ticks={ticks} retries=0 droppedTicks=0 world={event["world"]}',
        f'Audio ticks={ticks} hash={event["audio"]}',f'Game UI tick={ticks} hash={event["ui"]}',
        f'Headless replay matched all 315 world matrices at tick {ticks}',
        f'Headless audio matched through tick {ticks} hash={event["audio"]}',
        f'Saved {total} frames at {fps} fps and {ticks} ticks','Managed fixed callback bytes=0',
        'clipped=0 ignored=0','stolen=0 refused=0','droppedEvents=0','Tracing: Vulkan ray queries']:
    assert expected in log,expected
assert not any(fail in log for fail in ['VUID-','Validation Error','Unhandled exception','Access violation'])
if ticks==96:
    assert 'Validation errors: 0' in log
assert set(p.name for p in folder.iterdir())=={'Frames','Controls.creplay','Film.json','Mix.wav'}
d=json.loads((folder/'Film.json').read_text(encoding='utf-8-sig'))
assert d['cosmicFilm']==1 and d['game']=='Starline'
assert (d['width'],d['height'],d['fps'],d['hertz'])==(width,height,fps,120)
assert d['frameCount']==len(d['frames'])==total and d['ticks']==ticks
assert d['world']==event['world'] and d['ui']==event['ui']
assert d['controls']=='Controls.creplay'
tape=proof/'Starline.creplay' if ticks==6420 else station/'Controls.creplay'
assert d['controlsSha256']==sha(tape)==sha(folder/d['controls'])
a=d['audio']
assert a['file']=='Mix.wav' and (a['rate'],a['channels'],a['frames'])==(48000,2,ticks*400)
assert a['hash']==event['audio'] and a['sha256']==sha(folder/a['file'])
raw=(folder/a['file']).read_bytes()
assert raw[:4]==b'RIFF' and struct.unpack_from('<I',raw,4)[0]==len(raw)-8 and raw[8:16]==b'WAVEfmt '
assert struct.unpack_from('<HHIIHHH',raw,20)==(3,2,48000,384000,8,32,0)
assert raw[38:42]==b'fact' and raw[50:54]==b'data'
assert struct.unpack_from('<I',raw,54)[0]==len(raw)-58==struct.unpack_from('<I',raw,46)[0]*8
assert raw[58:]==(proof/'Run.f32').read_bytes()[:3200*ticks]
if ticks==96:
    assert sha(folder/a['file'])==sha(station/'Stereo.wav')
assert len(list((folder/'Frames').iterdir()))==total

def png(path):
    # Independently validate the PNG chunk structure, dimensions and CRCs.
    body=path.read_bytes()
    view=memoryview(body)
    assert view[:8]==b'\x89PNG\r\n\x1a\n' and view[12:16]==b'IHDR'
    assert struct.unpack_from('>2I',body,16)==(width,height)
    i=8
    pixels=0
    while i<len(body):
        size=struct.unpack_from('>I',body,i)[0]
        kind=body[i+4:i+8]
        end=i+size+12
        assert end<=len(body)
        assert zlib.crc32(view[i+4:end-4])==struct.unpack_from('>I',body,end-4)[0]
        if kind==b'IDAT':
            pixels+=size
        if kind==b'IEND':
            assert size==0 and end==len(body)
            break
        i=end
    assert kind==b'IEND' and pixels>0
    return len(body),hashlib.sha256(view).hexdigest()

images=set()
size=0
for index,row in enumerate(d['frames'],1):
    assert row['file']==f'Frames/Frame-{index:06d}.png'
    assert (row['tick'],row['durationTicks'])==(step*index,step)
    count,h=png(folder/row['file'])
    assert row['bytes']==count and row['sha256']==h
    size+=count
    images.add(h)
assert size==d['imageBytes']
stats=re.search(r'Film frames=(\d+) step=(\d+) workers=(\d+) pngBytes=(\d+) pixelBytes=(\d+) encoderWaitNs=(\d+)',log)
assert stats,'Missing native recorder diagnostics'
encoded,stride,workers,stored,pixels,wait=map(int,stats.groups())
assert (encoded,stride,workers,stored)==(total,step,2,size)
assert pixels==width*height*4*(workers+1) and pixels<=128*1024**2
if opt.kind=='game':assert size<=6144*1024**2
usage=json.loads((out/(label+'.usage.json')).read_text(encoding='utf-8'))
assert min(usage[key] for key in ('peakWorkingSetBytes','peakCommitBytes','seconds'))>0
if fps==30:
    assert sha(station/'Player.png')==d['frames'][-1]['sha256']
assert len(images)==total,(len(images),total)
result=dict(frameCount=total,fps=fps,ticks=ticks,distinct=len(images),imageBytes=size,
            width=width,height=height,audioFrames=a['frames'],audioHash=a['hash'],audioSha256=a['sha256'],
            inputSha256=d['controlsSha256'],world=d['world'],ui=d['ui'],manifest=sha(folder/'Film.json'),
            workers=workers,pixelBytes=pixels,encoderWaitNs=wait,process=usage)
if opt.kind=='game':
    reference=json.loads(Path(__file__).with_name('Reference.json').read_text(encoding='utf-8'))['film']
    assert all(result[key]==value for key,value in reference.items() if key not in ('imageBytes','manifest'))
    result['matchesReferenceImages']=result['manifest']==reference['manifest']
    if opt.compare_images:assert result['matchesReferenceImages']
print(json.dumps(result,indent=2))
with (out/(label+'.json')).open('x',encoding='utf-8') as f:
    f.write(json.dumps(result,indent=2)+'\n')
