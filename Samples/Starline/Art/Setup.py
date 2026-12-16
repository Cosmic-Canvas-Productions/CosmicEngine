"""Attach Starline gameplay components to a freshly created Cosmic character project."""
from pathlib import Path
import math
import json
import sys

project=Path(sys.argv[1]).resolve()
source=Path(__file__).parent
scene=project/'Assets'/'Game.scene.json'
doc=json.loads(scene.read_text(encoding="utf-8-sig"))
resources=json.loads((project/'Game.cosmicproject').read_text(encoding="utf-8-sig"))
if resources['name']!='Starline' or resources['content']!='character' or doc['cosmicScene']!=1:
    raise ValueError('Only a fresh Starline character project is accepted')
items=doc['objects']
byname={obj['name']:obj for obj in items}
assert len(items)==len(byname)
mica=byname["Performer"]
assert mica['scripts']==['47001']
camera=byname["Camera"]
clock=byname["Departures"]
# The actor publishes movement before the scenery reads it each tick.
items.remove(mica)
items.insert(0,mica)
ids={obj['id']:str(i+1) for i,obj in enumerate(items)}
for obj in items:
    obj['id']=ids[obj['id']]
    if obj['parent']!='0': obj['parent']=ids[obj['parent']]
mica['name']='Mica'
camera['camera']['verticalFovRadians']=.81
camera['name']='Follow camera'

def pose(x,y,z):
    return [1,0,0,0,0,1,0,0,0,0,1,0,x,y,z,1]

def view(eye,target):
    def unit(v):
        size=sum(q*q for q in v)**.5
        return [q/size for q in v]
    def cross(a,b):
        return [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]]
    z=unit([a-b for a,b in zip(eye,target)])
    x=unit(cross([0,1,0],z))
    y=cross(z,x)
    return [*x,0,*y,0,*z,0,*eye,1]
camera['local']=view([1.73,1.56,3.74],[-1.02,1.052,.08])

def attach(obj,part,slot=0):
    assert 'scripts' not in obj
    obj['scripts']=['47002']
    obj['scriptFields']=[{'script':'47002','id':1,'type':'int','value':part},
                         {'script':'47002','id':2,'type':'int','value':slot}]

attach(camera,1)
attach(clock,2)
for i in range(7):
    attach(byname['Airship '+str(i)],5,i)
for name,position,power,radius,reach in [
    ('Sun lantern',(-1.61,3.02,1.89),[5910,3810,2040],.363,6),
    ('Port lamp',(2.29,1.84,1.49),[900,2720,4090],.24,5.1),
    ('Cyan rim',(.82,2.7,-1.23),[845,2860,3910],.182,4.2),
    ('Clock light',(-2.154,1.72,-1.1),[1040,380,95],.183,2.87),
    ('Track light',(2.154,1.72,-1.14),[950,471,112],.14,2.82)]:
    obj={'id':str(len(items)+1),'name':name,'parent':'0','local':pose(*position),
         'light':{'intensity':power,'radius':radius,'range':reach}}
    attach(obj,3)
    items.append(obj)
# A rolling set of six lamps keeps the nearest stars legible. These
# independent scene objects never allocate or disappear from the light list.
for i in range(6):
    home=byname[f'Star {i+1:02}']['local'][12:15]
    obj={'id':str(len(items)+1),'name':f'Pilot lamp {i+1:02}','parent':'0',
         'local':pose(home[0]-.273,home[1]+.319,home[2]+.815),
         'light':{'intensity':[1104,643,164],'radius':.204,'range':2.13}}
    attach(obj,6,i)
    items.append(obj)
# Both the physical track and the simulation use the same event chart.
code=['// Generated from Art/Route.json. Every position is a fixed-step arrival.',
      'namespace Starline;','','internal readonly record struct Cue(int Tick,int Lane,int Barrier,int Note);',
      'internal static class Route','{','    internal static readonly Cue[] Cues = [']
route=json.loads((source/'Route.json').read_text())
assert len(route['sectors'])==3
previous=0
melody=[2,4,5,4,7,5,3,1,4,6,3,1, 0,1,4,3,2,4,5,3,1,2,4,6, 5,3,2,4,5,7,6,5,4,3,1,0]
for section,sector in enumerate(route['sectors']):
    assert len(sector['lines'])==12
    code.append("        // "+sector["name"])
    for j,line in enumerate(sector['lines']):
        beat,x,*event=line
        index=section*12+j
        star=byname[f'Star {index+1:02}']
        assert abs(star['local'][12]-x*1.65)<1e-5
        assert star['local'][14]==-2*(beat+32*section)
        t=(beat+section*32)*60
        assert t-previous>=120 and t<5760 and x in (-1,0,1)
        previous=t
        barrier=3
        if event:
            barrier={'left':-1,'middle':0,'right':1,'jump':2}[event[0]]
            prefix='Leap ' if barrier==2 else 'Signal '
            obj=byname[prefix+f'{index+1:02}']
            assert obj['local'][14]==star['local'][14]
            if barrier!=2: assert abs(obj['local'][12]-barrier*1.65)<1e-5
        attach(star,4,index)
        code.append(f'        new({t},{x},{barrier},{melody[index]}),')
code+=['    ];','}']
doc['cosmicScene']=2
doc['lastId']=str(len(items))
with (project/'Scripts'/'Route.cs').open('x',encoding='utf-8') as f:
    f.write('\n'.join(code)+'\n')
scene.write_text(json.dumps(doc,ensure_ascii=False,separators=(',',':'),allow_nan=False),encoding='utf-8')
print(f"{len(items)} objects, 36 timed stars, 11 lamps, 1 camera, {len([o for o in items if 'scripts' in o])} scripts")
