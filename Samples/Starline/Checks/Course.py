"""Cross-check the game, profile, Studio, checkpoint and playback evidence."""
import argparse
import csv
import collections
import hashlib
import json
import math
from pathlib import Path
import re
import statistics
import struct
import subprocess
import sys
if not __debug__:
    sys.exit('Run without -O')
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('results',type=Path)
parser.add_argument('--compare-images',action='store_true')
args=parser.parse_args()
out=args.results.resolve(strict=True)
proof=out/'Proof'
ready=out/'Candidate'
project=out/'Editable/Starline'
player=ready/'Starline'

def sha(path):
    with path.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def data(p):
    return json.loads(p.read_text(encoding='utf-8-sig'))
def rows(p):
    with p.open(encoding='utf-8-sig',newline='') as f:return list(csv.DictReader(f))
def packed(p):
    return json.loads(p.read_text(encoding='utf-8-sig'),parse_float=lambda x:struct.unpack('<f',struct.pack('<f',float(x)))[0])
def measures(values):
    seq=sorted(values)
    assert seq and all(math.isfinite(x) and x>=0 for x in seq)
    return dict(count=len(seq),median=statistics.median(seq),p95=seq[math.ceil(.95*len(seq))-1],
                p99=seq[math.ceil(.99*len(seq))-1],maximum=seq[-1])
def decode(p):
    return subprocess.check_output(['ffmpeg','-nostdin','-v','error','-xerror','-i',str(p),
            '-pix_fmt','rgb24','-f','rawvideo','-threads','1','pipe:1'])
report={}
scene=packed(project/'Assets/Game.scene.json')
assert scene==packed(player/'Assets/Game.scene.json') and len(scene['objects'])==315
assert sha(out/'Player/Scripts/Game.dll')==sha(player/'Scripts/Game.dll')
repeat=rows(ready/'RepeatExport.csv')
assert len(repeat)==24 and all(sha(player/d['File'])==d['SHA256'].lower() for d in repeat)
assert 'Matched 52 method' in (out/'Logs/Assemblies.log').read_text(encoding='utf-8-sig')
assert all(sha(player/d['path'])==d['sha256'] for d in data(player/'Game.cosmicbuild')['files'])
runs={key:rows(proof/key/'Trace.csv') for key in ('clean','practice','late','resume','pause','miss','controls','arrival')}
assert all(int(row['tick'])==i and int(row['callbackBytes'])==0 for run in runs.values() for i,row in enumerate(run,1))
timeline=runs['clean']
assert len(timeline)==6420
assert all(timeline[-1][k]==v for k,v in dict(score='11200',stars='36',hits='0',won='True',jumps='10',chain='36').items())
assert [int(r['stars']) for r in timeline if r['stars']!=timeline[int(r['tick'])-2]['stars'] and int(r['tick'])>1]==list(range(1,37))
assert runs['practice'][-1]['phase']=='0' and runs['late'][-1]['score']=='11200' and runs['miss'][-1]['hits']=='2'
report['fixedUpdates']={mode:len(r) for mode,r in runs.items()}
report['totalUpdates']=sum(report['fixedUpdates'].values())
assert report['totalUpdates']==58895
restores=0
comparisons=0
for mode in ('practice','resume','pause','controls'):
    table=rows(proof/mode/'Restored.csv')
    starts={int(r['resume']) for r in table}
    assert {int(r['target']) for r in table if r['resume']==r['target']}==starts
    for entry in table:
        tick=int(entry['target'])
        assert entry['objects']=='315' and entry['records']=='2' and tick>=int(entry['resume'])
        if tick>0:
            assert all(entry[k]==runs[mode][tick-1][k] for k in ('phase','world','ui','audio'))
    restores+=len(starts)
    comparisons+=len(table)
assert (restores,comparisons)==(571,7676)
landings=rows(proof/'arrival/Landings.csv')
assert len(landings)==97 and set(int(r['age']) for r in landings)==set(range(97))
assert all(int(d['landing'])==6217-int(d['age']) and abs(float(d['highest'])-1.31)<.00001 for d in landings)
assert 'Passed 97 airborne saves, 34241 frames, 773 comparisons and 243495 complete pose pairs' in (out/'Logs/Checks.log').read_text(encoding='utf-8-sig')
report.update(diskRestores=restores+len(landings),comparisons=comparisons+773,posePairs=(comparisons+773)*315)
report['contactFrames']=0
lows=collections.defaultdict(float)
for mode in runs:
    for file in (proof/mode).glob('*-Contacts.csv'):
        table=rows(file)
        assert len(table)==(34241 if file.name.startswith('Landings') else len(runs[mode]))
        report['contactFrames']+=len(table)
        for t in table:
            phase=t['phase']
            value=1000*float(t['lowest'])
            assert math.isfinite(value) and value>-.5
            lows[phase]=min(lows[phase],value)
assert report['contactFrames']==report['totalUpdates']+34241
report['lowestPerPhaseMm']=dict(lows)
print('Contact and restore evidence',json.dumps(report),flush=True)
counts=dict(Studio=0,Tools=0,views=0,checks=0)
for mode in ('clean','practice','pause','miss'):
    studio=out/'Studio'/mode
    host=out/'Headless'/mode
    edit=data(studio/'Review.json')
    head=data(host/'Review.json')
    assert len(edit)==len(head)
    for a,b in zip(edit,head,strict=True):
        assert all(a[t]==b[t] for t in ('frame','tick','values','pose','ui','audio','commands'))
        tick=a['tick']
        assert tick==0 or all(a[k]==runs[mode][tick-1][k] for k in ('world','ui','audio'))
        if tick==0:assert a['world']==runs['clean'][0]['world'] or a['world']=='92d2df7f29e20fd5'
        assert sha(studio/(a['frame']+'.png'))==a['sha256']
        counts['checks']+=1
    assert (studio/'Editor.png').is_file()
    counts['views']+=len(edit)+1
    for label,folder in [('Studio',studio),('Tools',host)]:
        calls=data(folder/'Calls.json')
        assert [x['id'] for x in calls]==list(range(3,len(calls)+3))
        assert [x['name'] for x in calls if not x['ok']]==['play_ui','play_step','play_audio','play_ui']
        counts[label]+=len(calls)+2
assert counts==dict(Studio=892,Tools=764,views=44,checks=40)
report['mcp']=counts
print('Studio and headless checks',counts,flush=True)
cleanAudio=(proof/'clean/Run.f32').read_bytes()
assert len(cleanAudio)==6420*3200
solo=out/'Runs/Direct'
assert sha(solo/'Controls.creplay')==sha(proof/'clean/Starline.creplay')
for folder in [solo,out/'Runs/Replay',out/'Runs/Automatic']:
    assert sha(folder/'Player.png')==sha(solo/'Player.png')
    assert (folder/'Stereo.wav').read_bytes()[58:]==cleanAudio
assert 'Checkpoint published generation 3 at game tick 6121' in (out/'Runs/Automatic/Player.log').read_text(encoding='utf-8-sig')
assert data(out/'Runs/Automatic/Info.json')['Latest']=='4'
report['profiles']={}
for n in ('Runs','Again'):
    root=out/n
    joint=bytearray()
    profile=[]
    previous=0
    for ix,(name,end) in enumerate([('Jump',1200),('Bridge',2620),('Morning',4204),('Approach',6120),('Result',6420)],1):
        p=root/name
        info=data(p/'Info.json')
        assert info['Latest']==info['Selected']==str(ix)
        assert info['Records']==2 and info['Tick']==str(end) and not info['Recovered']
        for filename in ['Stereo.wav','Player.png','Tape.json','Info.json']:
            assert sha(p/filename)==sha(out/'Runs'/name/filename)
        joint.extend((p/'Stereo.wav').read_bytes()[58:])
        table=rows(p/'Scripts.csv')
        assert len(table)==end-previous
        for i,row in enumerate(table,1):
            assert int(row['Sequence'])==int(row['Tick'])==i and row['FailedStage']=='Complete'
            assert int(row['ManagedBytes'])==int(row['HeapBytes'])==0 and row['Measured']=='1'
            assert int(row['Bindings'])==57 and row['Mode']=='Scripts'
            profile.append(float(row['TotalNs'])/1000)
        log=(p/'Player.log').read_text(encoding='utf-8-sig')
        meta=json.loads(re.search('^Cosmic profile (.+)$',log,re.MULTILINE)[1])
        assert meta['attempted']==meta['count']==len(table) and meta['missed']==meta['failed']==meta['managedBytes']==0
        assert meta['nativeCompleted'] and 'Validation errors: 0' in log
        previous=end
    assert len(profile)==6420 and joint==cleanAudio
    report['profiles'][str(n)]=measures(profile)
direct=decode(solo/'Player.png')
split=decode(out/'Runs/Result/Player.png')
assert len(direct)==len(split)==1280*720*3
diff=collections.Counter(abs(a-b) for a,b in zip(direct,split))
mae=sum(i*t for i,t in diff.items())/len(split)
rms=math.sqrt(sum(i*i*t for i,t in diff.items())/len(split))
assert mae<1 and rms<5
report['splitImage']=dict(meanAbsoluteError=mae,rms=rms,unchangedChannelsFraction=diff[0]/len(split),peak=max(diff))
print('All 6420 ticks in each five-process run',report['profiles'],'microseconds',flush=True)
print('Uninterrupted vs resumed picture',report['splitImage'],flush=True)
report['frames']={}
for n,tag,size in [('Cold','Speed','1920 x 1080'),('Performance720','Speed','1280 x 720'),
                   ('Performance720','Raster','1280 x 720'),('Performance1080','Speed','1920 x 1080'),
                   ('Performance1080','Raster','1920 x 1080')]:
    p=out/n/tag
    log=(p/'Player.log').read_text(encoding='utf-8-sig')
    assert ('Tracing: Vulkan ray queries' in log)==(tag=='Speed')
    assert f'Viewport: {size}' in log and 'Managed fixed callback bytes=0' in log
    assert 'Validation errors:' not in log and 'Cosmic profile' not in log
    assert 'Starline frames=1605 ticks=6420 retries=0 droppedTicks=0 world='+timeline[-1]['world'] in log
    assert 'Game UI tick=6420 hash='+timeline[-1]['ui'] in log and 'Audio ticks=6420 hash='+timeline[-1]['audio'] in log
    frames=rows(p/'Frames.csv')
    assert len(frames)==1605 and all(int(row['Frame'])==i for i,row in enumerate(frames,1))
    stable=[r for r in frames if r['Phase']=='steady']
    assert len(stable)==1596
    m={k:measures([float(r[k]) for r in stable]) for k in ('IntervalMs','GpuMs','FrameMs')}
    m['firstFrameSubmittedMs']=float(re.search(r'First frame submitted elapsedMs=([0-9.]+)',log)[1])
    m['cacheHits']=int(re.search(r'(\d+) application hits across',log)[1])
    m['device']=re.search(r'Vulkan: ([^\n]+)',log)[1]
    m.update(data(p/'Player.usage.json'))
    m['overBudget']=sum(float(r['IntervalMs'])>1000/60 for r in stable)
    report['frames'][n+' '+tag]=m
    print(tag,size,'submission',m['IntervalMs'],'gpu',m['GpuMs'],'startup',m['firstFrameSubmittedMs'],'cache',m['cacheHits'],flush=True)
reference=data(Path(__file__).with_name('Reference.json'))
assert sha(proof/'clean/Starline.creplay')==reference['film']['inputSha256']
for field in ('world','ui','audio'):
    assert timeline[-1][field]==reference['film']['audioHash' if field=='audio' else field]
report['matchesReference']={
    'direct':sha(solo/'Player.png')==reference['player']['direct'],
    'resumed':sha(out/'Runs/Result/Player.png')==reference['player']['resumed']}
if args.compare_images:assert all(report['matchesReference'].values()),report['matchesReference']
with (out/'Course.json').open('x',encoding='utf-8') as f:
    f.write(json.dumps(report,indent=2)+'\n')
