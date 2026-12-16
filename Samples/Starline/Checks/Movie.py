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
prior=json.loads((out/'Film.json').read_text(encoding='utf-8'))
assert prior['manifest']==sha(folder/'Film.json')
assert prior['frameCount']==3210 and prior['distinct']==3210 and prior['ticks']==6420
assert prior['audioSha256']==sha(folder/'Mix.wav')
assert prior['width']==1920 and prior['height']==1080 and prior['fps']==60
start=sha(movie)
meta=json.loads(capture('ffprobe','-v','error','-count_frames','-show_streams','-show_format','-of','json',movie))
assert len(meta['streams'])==2
v,a=meta['streams']
assert v['codec_name']=='h264' and (v['width'],v['height'])==(1920,1080)
assert v['avg_frame_rate']==v['r_frame_rate']=='60/1' and v['pix_fmt']=='yuv420p'
assert v['color_space']==v['color_transfer']==v['color_primaries']=='bt709' and v['color_range']=='tv'
assert v['nb_read_frames']==v['nb_frames']=='3210'
assert a['codec_name']=='aac' and a['sample_rate']=='48000' and a['channels']==2 and a['channel_layout']=='stereo'
for s in (v,a,meta['format']):
    assert abs(float(s['duration'])-53.5)<.00001 and abs(float(s['start_time']))<.00001,s
with movie.open('rb') as f:
    first=f.read(1024*1024)
    assert 4<first.index(b'moov')<first.index(b'mdat')
print('Both streams start at zero and end at 53.500 s. 3210 H.264 frames at 60 fps, 48 kHz stereo AAC.',flush=True)
decode('-i',movie,'-map','0:v:0','-map','0:a:0','-f','null','-')
# Compare both channels at the same sample offset. No resampling, channel
# folding, trimming or lag correction is performed for the comparison.
ref=array.array('f',(folder/'Mix.wav').read_bytes()[58:])
samples=array.array('f',decode('-i',movie,'-map','0:a:0','-c:a','pcm_f32le','-f','f32le','pipe:1'))
assert len(ref)==2*48000*53.5 and len(ref)<=len(samples)<=len(ref)+2048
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
# the title, launch, chase, sector changes, last jump and victory. Read only.
numbers=[1,48,61,125,179,181,292,415,601,699,800,1025,1141,1316,1550,1802,1938,2101,2270,2491,2705,2960,3059,3061,3120,3210]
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
report=dict(sha256=start,bytes=movie.stat().st_size,ticks=6420,frames=3210,width=1920,height=1080,
            fps=60,seconds=53.5,paddingFrames=(len(samples)-len(ref))//2,audioPeak=peak,channels=results,
            sampleFrameMeanAbsoluteError=distances)
for filename,obj in [('Probe.json',meta),('Movie.json',report)]:
    with (ready/filename).open('x',encoding='utf-8') as f:
        f.write(json.dumps(obj,indent=2)+'\n')
print('Verified',movie,start,flush=True)
