"""Recompute the PCM and game controls digests. Cross-check every save and reported MCP observation."""
from pathlib import Path
import argparse
import csv
import hashlib
import json
import math
import statistics
import struct
import sys

if not __debug__:sys.exit('Assertions required')
parser=argparse.ArgumentParser()
parser.add_argument('proof',type=Path)
parser.add_argument('agent',type=Path)
parser.add_argument('player',type=Path)
parser.add_argument('--compare',type=Path)
args=parser.parse_args()

def sha(file):
    with file.open('rb') as f: return hashlib.file_digest(f,'sha256').hexdigest()
def data(p):return json.loads(p.read_text(encoding="utf-8-sig"))
def rows(p):
    with p.open(encoding="utf-8-sig") as f:return list(csv.DictReader(f))

def ui_hash(items):
    def mix(h,w):return ((h^w)*1099511628211)&0xffffffffffffffff
    words=[]
    sources=[]
    letters=[]
    for i,c in enumerate(items):
        assert c['index']==i
        kind=['Panel','Arc','Label','Clip','EndClip','Counter'].index(c['kind'])
        anchor=['TopLeft','Top','TopRight','Left','Center','Right','BottomLeft','Bottom','BottomRight'].index(c['anchor'])
        first=len(letters) if kind in (2,5) else 0
        units=[n for n, in struct.iter_unpack('<H',c['text'].encode('utf-16-le'))]
        letters.extend(units)
        flags=['Regular','Medium','Bold','Mono'].index(c['font'])+4*int(c['wrap'])+8*int(c['rightToLeft'])
        align=['Left','Center','Right'].index(c['align'])
        data=struct.pack('<4f5I3f4I',c['x'],c['y'],c['width'],c['height'],kind,anchor,
            int(c['top'],16),int(c['bottom'],16),int(c['edge'],16),c['radius'],c['stroke'],c['value'],
            first,len(units),flags,align)
        words.extend(struct.unpack('<16I',data))
        sources.extend((int(c['owner']),int(c['script']),c['actionId']))
    h=mix(14695981039346656037,len(items))
    for section in (words,sources,letters):
        for word in section:h=mix(h,word)
    return f'{h:016x}'

def audio_checks(file,trace):
    basis,prime,mask=14695981039346656037,1099511628211,(1<<64)-1
    total=basis
    peak=0
    assert file.stat().st_size==len(trace)*3200
    with file.open('rb') as src:
        for i,row in enumerate(trace,1):
            block=basis
            page=src.read(3200)
            for word in struct.unpack('<800I',page):
                block=((block^word)*prime)&mask
            total=((total^block)*prime)&mask
            assert row['audio']==f'{total:016x}',(i,'different audio')
            values=struct.unpack('<800f',page)
            assert all(math.isfinite(x) for x in values)
            peak=max(peak,max(values),-min(values))
            assert peak<1 and abs(float(row['peak'])-peak)<1e-6
    return peak

def audit_game(path):
    g=data(path/'Game.cosmicbuild')
    assert g['name']=='Starline' and g['cosmicBuild']==5 and g['animation']['slots']==1 and g['audio'] is True
    listed={'Game.cosmicbuild'}
    for record in g['files']:
        name=record['path']
        f=(path/name).resolve()
        assert f.is_relative_to(path) and name not in listed
        assert f.stat().st_size==record['bytes'] and sha(f)==record['sha256']
        listed.add(name)
    assert listed=={f.relative_to(path).as_posix() for f in path.rglob('*') if f.is_file()}
    assert {'Assets/Game.crig','Assets/Game.cpack','Assets/Game.caudio','Play.exe'}<=listed
    print(len(listed)-1,'verified game files, plus manifest',sha(path/'Game.cosmicbuild'))

def validate_inputs(path,timeline):
    taps=[]
    for c in data(path/'Input.json'):
        assert c['ticks']>=1 and len(c['taps'])<=1
        taps.extend(c['taps'] if c['taps'] else [''])
        taps.extend(['']*(c['ticks']-1))
    assert taps==[r['tap'] for r in timeline],path

def check_agent(agent,trace):
    calls=data(agent/'Calls.json')
    assert len(set(c['id'] for c in calls))==len(calls)
    assert {c['name'] for c in calls if not c['ok']}=={'play_step','play_audio','play_ui'}
    records=data(agent/'Review.json')
    for item in records:
        tick=item['tick']
        commands=item['commands']
        assert ui_hash(commands)==item['ui']
        if tick:
            row=trace[tick-1]
            assert item['ui']==row['ui'] and item['audio']==row['audio']
            values=item['values']
            assert values['Stars']==int(row['stars']) and values['Jumps']==int(row['jumps'])
            assert values['Score']==int(row['score']) and values['Record']==int(row['record'])
            assert values['Position']==[float(row[coord]) for coord in 'xyz']
            if item['world']: assert item['world']==row['world']
        if item['sha256']:assert sha(agent/(item['frame']+'.png'))==item['sha256']
    assert records[-1]['tick']==len(trace)
    return len(records),len(calls)+2

audit_game(args.player.resolve(strict=True))
base=args.proof
client=args.agent
total=restarts=poses=states=inspections=calls=0
for key in ('clean','miss','late','resume','pause','practice'):
    path=base/key
    trace=rows(path/'Trace.csv')
    validate_inputs(path,trace)
    times=[]
    for tick,r in enumerate(trace,1):
        assert int(r['tick'])==tick and int(r['callbackBytes'])==0
        assert 0<=int(r['stars'])<=int(r['crossed'])<=36 and 0<=int(r['hits'])<=3
        assert int(r['lane']) in (-1,0,1)
        assert all(math.isfinite(float(r[k])) for k in ('x','y','z','peak','stepUs'))
        times.append(float(r['stepUs']))
    if key=='practice':
        assert any(int(x['hits'])==3 for x in trace) and trace[-1]['phase']=='0'
        assert int(trace[-1]['record'])>0
    else:
        final=trace[-1]
        assert final['won']=='True' and int(final['course'])==5760 and int(final['phase'])==4
        assert (int(final['stars']),int(final['hits']),int(final['jumps']),int(final['score']))==(
            (34,2,8,8380) if key=='miss' else (36,0,10,11200))
    if key=='pause':
        held=[r for r in trace if r['phase']=='3']
        assert len(held)==4*57 and len({r['course'] for r in held})==4
        assert any(r['muted']=='True' for r in held)
    if key in ('practice','resume','pause'):
        info=rows(path/'Restored.csv')
        pairs={(int(d['resume']),int(d['target'])) for d in info}
        assert len(pairs)==len(info)
        starts={a for a,_ in pairs}
        assert all((start,start) in pairs for start in starts)
        assert all(a<=b for a,b in pairs)
        for record in info:
            step=int(record['target'])
            assert int(record['records'])==2
            if step:
                assert all(record[col]==trace[step-1][col] for col in ('world','ui','audio','phase'))
        restarts+=len(starts)
        poses+=sum(int(r['objects']) for r in info)
        states+=len(info)
    if key in ('clean','miss','practice','pause'):
        n,requests=check_agent(client/key,trace)
        inspections+=n
        calls+=requests
        if args.compare:
            other=args.compare/key
            assert check_agent(other,trace)[0]==n
            one=data(client/key/'Review.json')
            two=data(other/'Review.json')
            for x,y in zip(one,two):
                assert all(x[k]==y[k] for k in ('tick','values','pose','ui','audio','commands'))
    peak=audio_checks(path/'Run.f32',trace)
    times.sort()
    print(f'{key:<9} {len(trace):>5} ticks  {trace[-1]["audio"]}  peak={peak:.5f}  '
          f'p50={statistics.median(times):.2f} p99={times[round(.99*(len(times)-1))]:.2f} worst={max(times):.2f} us')
    total+=len(trace)
for name in ('Starline.creplay','Run.f32','Input.json'):
    assert sha(base/'clean'/name)==sha(base/'resume'/name)
print(total,'updates,',restarts,'restarts,',states,'comparisons,',poses,'local and world pose pairs')
print(calls,'RPC calls and',inspections,'UI and audio checks')
