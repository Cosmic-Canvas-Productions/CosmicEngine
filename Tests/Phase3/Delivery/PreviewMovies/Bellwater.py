# Adapted from Samples/Starline/Checks/Movie.py and Film.py for Bellwater.
# Read-only decoding and verification. The game produces all images and sound.
"""Verify the MP4 by decoding the streams and comparing to direct engine output."""
from pathlib import Path
import array
import argparse
import hashlib
import json
import math
import statistics
import subprocess
import sys

sys.stdout.reconfigure(encoding='utf-8')
if not __debug__ or sys.byteorder!='little':
    sys.exit('Run on Windows x64 without -O')
args=argparse.ArgumentParser(description=__doc__)
args.add_argument('results',type=Path)
args.add_argument('movie',type=Path)
opt=args.parse_args()
out=opt.results.resolve(strict=True)
folder=out/'Film'
ready=out/'Candidate'
movie=opt.movie.resolve(strict=True)
def capture(*args):
    return subprocess.run(list(map(str,args)),stdout=subprocess.PIPE,check=True,timeout=420,
                          creationflags=subprocess.CREATE_NO_WINDOW).stdout
def decode(*args):
    return capture('ffmpeg','-nostdin','-v','error','-xerror','-threads','4',*args)
def sha(file):
    with file.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()
import zlib, struct
prior=json.loads((folder/'Film.json').read_text(encoding='utf-8-sig'))
assert prior['cosmicFilm']==1 and prior['game']=='Bellwater' and prior['hertz']==120
status=json.loads((out/'Verified.json').read_text(encoding='utf-8-sig'))
assert prior['world']==status['world'] and prior['ui']==status['hud']
audio=prior['audio']
assert (audio['rate'],audio['channels'],audio['frames'])==(48000,2,480000)
assert audio['hash']==status['mix'] and audio['sha256']==status['wav'].lower()
assert sha(folder/'Controls.creplay')==prior['controlsSha256']==status['controls'].lower()
log=(out/'Player.log').read_text(encoding='utf-8-sig')
for expected in ['Bellwater frames=600 ticks=1200 retries=0 droppedTicks=0 world='+status['world'],
                'Headless audio matched through tick 1200 hash='+status['mix'],
                'Game UI tick=1200 hash='+status['hud'],'clipped=0 ignored=0','stolen=0 refused=0',
                'Headless replay matched all 349 world matrices at tick 1200','Validation errors: 0',
                'Saved 600 frames at 60 fps and 1200 ticks','droppedEvents=0']:
    assert expected in log,expected
assert not any(fail in log for fail in ['VUID-','Validation Error','Unhandled exception','Access violation'])
width,height,step=1280,720,2
assert len(list((folder/'Frames').iterdir()))==600 and len(prior['frames'])==600
d=prior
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
prior=dict(manifest=sha(folder/'Film.json'),audioSha256=audio['sha256'],distinct=len(images),**{
    key:prior[key] for key in ('frameCount','width','height','fps','ticks','world','ui','imageBytes','controlsSha256')})
if (out/'Film.json').exists():
    assert prior==json.loads((out/'Film.json').read_text(encoding='utf-8'))
else:
    with (out/'Film.json').open('x',encoding='utf-8') as f:
        json.dump(prior,f,indent=2)

assert prior['manifest']==sha(folder/'Film.json')
assert prior['frameCount']==600 and prior['distinct']>=450 and prior['ticks']==1200
assert prior['audioSha256']==sha(folder/'Mix.wav')
assert prior['width']==1280 and prior['height']==720 and prior['fps']==60
start=sha(movie)
meta=json.loads(capture('ffprobe','-v','error','-count_frames','-show_streams','-show_format','-of','json',movie))
assert len(meta['streams'])==2
v,a=meta['streams']
assert v['codec_name']=='h264' and (v['width'],v['height'])==(1280,720)
assert v['avg_frame_rate']==v['r_frame_rate']=='60/1' and v['pix_fmt']=='yuv420p'
assert v['color_space']==v['color_transfer']==v['color_primaries']=='bt709' and v['color_range']=='tv'
assert v['nb_read_frames']==v['nb_frames']=='600'
assert a['codec_name']=='aac' and a['sample_rate']=='48000' and a['channels']==2 and a['channel_layout']=='stereo'
for s in (v,a,meta['format']):
    assert abs(float(s['duration'])-10.0)<.00001 and abs(float(s['start_time']))<.00001,s
with movie.open('rb') as f:
    first=f.read(1024*1024)
    assert 4<first.index(b'moov')<first.index(b'mdat')
print('Both streams start at zero and end at 10.000 s. 600 H.264 frames at 60 fps, 48 kHz stereo AAC.',flush=True)
decode('-i',movie,'-map','0:v:0','-map','0:a:0','-f','null','-')
# Compare both channels at the same sample offset. No resampling, channel
# folding, trimming or lag correction is performed for the comparison.
ref=array.array('f',(folder/'Mix.wav').read_bytes()[58:])
samples=array.array('f',decode('-i',movie,'-map','0:a:0','-c:a','pcm_f32le','-f','f32le','pipe:1'))
assert len(ref)==2*48000*10.0 and len(ref)<=len(samples)<=len(ref)+2048
peak=max(map(abs,samples))
assert .05<peak<1
assert all(map(math.isfinite,samples))
results=[]
for channel in (0,1):
    dot=x2=y2=err=0.
    per_second=[]
    for base in range(0,len(ref),96000):
        xy=xx=yy=0.
        for i in range(base+channel,min(base+96000,len(ref)),10):
            x,y=ref[i],samples[i]
            xx+=x*x
            yy+=y*y
            xy+=x*y
            err+=(x-y)*(x-y)
        assert xx>0 and yy>0,base
        per_second.append(xy/math.sqrt(xx*yy))
        dot+=xy
        x2+=xx
        y2+=yy
    match=dot/math.sqrt(x2*y2)
    snr=10*math.log10(x2/err)
    print('Channel',channel+1,'correlation',match,'lowest 1s block',min(per_second),'SNR dB',snr,flush=True)
    assert match>.99 and min(per_second)>.95 and snr>16
    results.append(dict(correlation=match,minimumBlock=min(per_second),snrDb=snr))
# Compare keyed, decoded samples of the MP4 to the corresponding PNG frames at
# the start, lane changes, bells, last crossing and victory. Read only.
numbers=[1,15,30,45,58,70,89,101,125,155,177,200,217,240,266,280,300,314,343,375,418,435,458,470,512,533,559,573,581,595,600]
selector='+'.join(f'eq(n\\,{n-1})' for n in numbers)
scale='scale=320:180:flags=area:out_range=full,format=rgb24'
frames=decode('-i',movie,'-an','-vf','select='+selector+','+scale,'-fps_mode','passthrough',
              '-c:v','rawvideo','-pix_fmt','rgb24','-threads','1','-f','rawvideo','pipe:1')
stride=320*180*3
assert len(frames)==stride*len(numbers)
distances={}
for i,n in enumerate(numbers):
    path=folder/f'Frames/Frame-{n:06d}.png'
    expected=decode('-i',path,'-vf',scale,'-frames:v','1','-c:v','rawvideo','-pix_fmt','rgb24',
                    '-threads','1','-f','rawvideo','pipe:1')
    actual=frames[i*stride:(i+1)*stride]
    assert len(expected)==stride
    distance=sum(abs(a-b) for a,b in zip(actual,expected))/stride
    assert distance<6.,(n,distance)
    distances[n]=distance
print('Frame comparisons',len(numbers),'mean absolute error',statistics.mean(distances.values()),
      'worst sampled frame',max(distances.values()),'on 0 to 255',flush=True)
assert start==sha(movie)
report=dict(sha256=start,bytes=movie.stat().st_size,ticks=1200,frames=600,width=1280,height=720,
            fps=60,seconds=10.0,paddingFrames=(len(samples)-len(ref))//2,audioPeak=peak,channels=results,
            sampleFrameMeanAbsoluteError=distances)
for filename,obj in [('Probe.json',meta),('Movie.json',report)]:
    with (ready/filename).open('x',encoding='utf-8') as f:
        f.write(json.dumps(obj,indent=2)+'\n')
print('Verified',movie,start,flush=True)
