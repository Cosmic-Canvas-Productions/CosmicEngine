"""Starline railway, sky port and new Mica moves. Supply the CharacterStudy folder and a new GLB path."""
from pathlib import Path
from math import sin, cos, acos, atan2, sqrt, pi, tau
import json
import sys
import random

sys.path.insert(0,str(Path(sys.argv[1]).resolve()))
import Aster
from Aster import Mica, Z, anchor

Mica.finishes.update({
    'Cyan': ((.021,.76,.706), .16,.29),
    'Citrine': ((1,.558,.034), .24,.35),
    'Flare': ((1,.102,.049), .08,.41),
    'Indigo': ((.103,.158,.38), .28,.51),
    'Ocean': ((.034,.135,.205), .4,.4),
    'Wake': ((.122,.284,.313), .31,.42),
    'Mist': ((.246,.342,.47), .18,.59),
    'Sail': ((.902,.616,.258), .24,.38),
    'Aubergine': ((.112,.045,.099), .21,.41),
    'Tile': ((.051,.095,.135), .27,.41),
})
lane=1.65

def run(t,leap=False):
    """Two-foot gait. Ground contact is linear in runner space at 4 m/s."""
    swing=2*tau*(t-.15)
    hips=.808-.039*cos(swing)
    lift=sin(t*pi)**2 if leap else 0
    hips+=lift*.055
    pose={('Pelvis','translation'):(0,hips,0)}
    def rotate(joint,*angles):
        pose[joint,'rotation']=Mica.quat(*angles)
    twist=cos(t*tau-.37)*(1-lift)
    rotate('Spine',.189-.13*lift,.105*twist,-.033*sin(tau*t))
    rotate('Chest',.049,.135*twist+.13*lift)
    rotate('Neck',-.101,-.12*twist)
    rotate('Head',-.064-.052*cos(swing)-.17*lift,-.092*twist,.037*sin(tau*t))
    rotate('Tail',.22+.123*sin(swing)+.23*lift,.225*sin(t*tau),.186*cos(t*tau))
    for sign,side in ((-1,'R'),(1,'L')):
        p=(t+(.5 if sign>0 else 0))%1
        u=max(0,(p-.3)/.7)
        arc=sin(pi*u)**2
        z=.3-2*p+2*Mica.smooth(u)
        z=z*(1-lift)+sign*.395*lift
        h=hips-.092-.325*arc*(1-lift)-(.36 if sign>0 else .19)*lift
        h=min(h,sqrt(.8279**2-z*z))
        half=acos(sqrt(h*h+z*z)/.828)
        hip=-atan2(z,h)-half
        rotate('Thigh'+side,hip,0,-.099*sign*lift)
        rotate('Knee'+side,2*half)
        rotate('Ankle'+side,-hip-2*half+.61*arc*(1-lift)*cos(pi*u)+.37*lift)
        cycle=cos(tau*p-.5)
        rotate('Arm'+side,.41+.704*cycle*(1-lift)-.683*lift,.18*sign*lift,sign*(.155+1.177*lift))
        rotate('Elbow'+side,-1.12-.13*cycle+.632*lift,0.,sign*(.076+.62*lift))
        rotate('Glove'+side,.148,-.12*sign,sign*.08*cycle)
    return pose

def verify_gait():
    # Independent forward kinematics from the quaternion X components.
    contacts=0
    worst=0
    for i in range(600):
        t=i/600
        pose=run(t)
        for side,phase in (('R',0),('L',.5)):
            p=(t+phase)%1
            if p>.3: continue
            def xangle(node):
                x,_,_,w=pose[node+side,'rotation']
                return 2*atan2(x,w)
            a=xangle('Thigh')
            b=a+xangle('Knee')
            y=pose['Pelvis','translation'][1]-.414*(cos(a)+cos(b))
            z=-.414*(sin(a)+sin(b))
            worst=max(worst,abs(y-.092),abs(z-(.3-2*p)),abs(b+xangle('Ankle')))
            contacts+=1
    if worst>1e-6 or contacts<358:
        raise ValueError(f'Foot slip, {contacts} contacts, error {worst}')
    print(f'Run checked {contacts} contacts, analytical heel error {worst:.2e}')

def chevron(a,pos,width,height,finish):
    x,y,z=pos
    for side in (-1,1):
        a.block(finish,(x+side*width*.239,y,z),(width*.58,.011,height),.005,(0,-side*.526,0))

def way(a):
    # Repeated eight-metre bridge spans, divided into four beats.
    a.block('Ink',(0,-.465,0),(5.69,.67,7.995),.089)
    for i in (-1,0,1):
        for j in range(4):
            z=-3+j*2
            x=i*lane
            a.block('Tile' if i else 'Ocean',(x,-.074,z),(1.618,.148,1.975),.027)
            a.block('Pewter',(x,.003,z+.857),(.37,.008,.036),.003)
        for j in (-2,2):
            chevron(a,(i*lane,.004,j),.44,.062,'Wake')
    for s in (-1,1):
        for x,color,w in ((.824,'Ivory',.032),(2.507,'Cyan',.064),(2.745,'Brass',.054)):
            a.block(color,(s*x,-.052,0),(w,.107,7.964),.006)
        a.block('Midnight',(s*2.67,-.035,0),(.21,.091,7.973),.024)
        a.block('Enamel',(s*2.876,.097,0),(.213,.51,7.98),.04)
        a.block('Pewter',(s*2.82,.35,0),(.205,.021,7.98),.006)
        a.block('Brass',(s*2.822,.817,0),(.095,.116,7.99),.024)
        for i in range(-2,2):
            z=.94+i*2
            a.block('Petrol',(s*2.885,.53,z),(.23,.832,.214),.038)
            a.block('Pearl',(s*2.76,.66,z),(.027,.193,.101),.011)
            a.block('Cyan',(s*2.67,.02,z),(.109,.015,.618),.005)
            a.block('Brass',(s*2.67,.02,z-.403),(.107,.015,.09),.005)
    deck=a.mesh('Bridge')
    for j in range(-1,26):
        a.place(f'Rail {j+2:02}',deck,(0,0,-4-8*j))

def stations(a):
    for side in (-1,1):
        x=side*3.377
        a.block('Ink',(x,1.81,0),(1.13,7.33,1.34),.175)
        a.block('Petrol',(x,1.82,.652),(.84,6.42,.258),.104)
        a.block('Brass',(x,3.045,.784),(.659,3.525,.08),.025)
        a.block('Enamel',(x,3.045,.838),(.519,3.353,.046),.022)
        a.drum('Ivory',(x,3.02,.859),.141,2.88,.055,sides=16)
        for y in (1.51,4.52):
            a.drum('Brass',(x,y,.85),.238,.201,.046,sides=20)
        a.block('Cyan',(x,.63,.876),(.524,.062,.025),.01)
        for y in (.481,.322):
            a.block('Pewter',(x,y,.876),(.524,.062,.025),.01)
        a.block('Enamel',(x,5.61,0),(1.41,.462,1.069),.091)
        a.block('Brass',(x,5.83,0),(1.47,.098,1.13),.04)
    arch=a.mesh('Piers')
    a.ring('Petrol',anchor,(0,1.773,0),3.619,.45,Z,sides=80)
    a.ring('Brass',anchor,(0,1.773,.336),3.34,.067,Z,sides=80)
    a.ring('Cyan',anchor,(0,1.773,.29),3.247,.039,Z,sides=80)
    for i in range(-6,7):
        a.block('Ivory',(3.72*sin(.179*i),1.773+3.72*cos(.179*i),.429),
            (.084,.271 if i%3==0 else .103,.073),.014,(0,0,-.179*i))
    crown=a.mesh('Brass vault')
    for j in range(14):
        z=-16*j+2.25
        if not j: z=-2.85
        a.place(f'Terminal {j:02}',arch,(0,0,z))
        if j in (0,1,3,4,5,7,8,9,10,11,12):
            a.place(f'Skyway {j:02}',crown,(0,0,z-.78))

def harbor(a,rng):
    # Layered causeways under the railway and distant towers. Archways
    # repeat on the bridge rhythm while color changes mark each district.
    for sign in (-1,1):
        a.block('Ocean',(sign*6.37,-4.145,0),(2.72,.71,2.38),.203)
        a.block('Pewter',(sign*6.24,-3.708,0),(2.52,.184,2.17),.077)
        a.block('Enamel',(sign*5.06,-2.671,0),(7.924,.711,1.411),.143,(0,0,-sign*.552))
        a.block('Bronze',(sign*5.06,-2.368,.724),(7.81,.128,.096),.042,(0,0,-sign*.552))
        a.drum('Midnight',(sign*6.37,-6.211,0),1.013,3.54,.088,sides=16)
        a.drum('Brass',(sign*6.37,-5.151,0),1.139,.25,.062,sides=16)
    pier=a.mesh('Bridge works')
    for j in range(13):
        a.place(f'Cross brace {j+1:02}',pier,(0,0,-16*j))
    a.block('Enamel',(0,-3.826,0),(1.99,7.53,7.86),.085)
    a.block('Brass',(0,-.094,0),(2.12,.242,8),.044)
    a.block('Wake',(0,.136,0),(1.872,.23,7.86),.083)
    for sign in (-1,1):
        a.block('Cyan',(sign*.998,-.536,0),(.085,.163,7.72),.036)
        for i in range(4):
            a.block('Ivory',(sign*.987,-1.47,-2.93+i*1.925),(.108,.734,.681),.043)
    quay=a.mesh('Quayside')
    for i in range(26):
        for sign in (-1,1):
            a.place(f'Quay {sign} {i+1:02}',quay,(sign*10.381,-2.655,4-8*i))
    a.oval('Enamel',anchor,(0,0,0),(1.263,.536,3.237),sides=18,stacks=8)
    a.oval('Brass',anchor,(0,.27,0),(1.146,.328,2.821),sides=18,stacks=8)
    a.block('Porcelain',(0,.688,0),(1.415,.882,2.444),.198)
    a.block('Petrol',(0,.772,0),(1.537,.283,2.484),.084)
    a.drum('Poppy',(0,1.433,.853),.348,.979,.072,sides=14)
    a.drum('Ivory',(0,1.649,.853),.37,.185,.049,sides=14)
    ferry=a.mesh('Steam packet')
    for i in range(9):
        x=6.9 if i%2 else -7.5
        a.place(f'Boat {i+1:02}',ferry,(x,-6.835,-15-20*i),(0,.22 if i%2 else 3.2,0))
    a.block('Ink',(0,-1.835,0),(.868,2.68,.874),.128)
    a.drum('Enamel',(0,.34,0),.32,2.67,.054,sides=14)
    a.drum('Brass',(0,1.61,0),.446,.228,.027,sides=14)
    a.drum('Ivory',(0,2.395,0),.239,1.413,.054,sides=16)
    a.drum('Bronze',(0,3.186,0),.317,.222,.067,sides=14)
    a.oval('Cyan',anchor,(0,3.299,0),(.177,.272,.177),sides=14,stacks=8)
    lamp=a.mesh('Quay lamp')
    for i in range(25):
        for sign in (-1,1):
            a.place(f'Lantern {sign} {i+1:02}',lamp,(sign*9.826,-2.245,4-8*i))
    # Towers on the back bank extend to water level, including the tallest.
    for sign in (-1,1):
        for z in range(-212,18,8):
            x=sign*rng.uniform(32,43)
            height=rng.uniform(3,24)
            a.block(rng.choice(('Indigo','Enamel','Mist')),(x,height/2-9,z),(8,height,7.918),.273)
            a.block('Slate',(x,height-9,z),(8.38,.486,8.096),.113)
    a.place('Outer bank',a.mesh('Skyline'))

def city(a):
    rng=random.Random(2431)
    # Distant skyline has different silhouettes on opposite shores.
    for i,color in enumerate(['Indigo','Ocean','Aubergine']):
        a.block(color,(0,-5,0),(1.96,9,1.88),.12)
        a.block('Mist',(0,-.605,0),(2.078,.352,2.031),.055)
        a.block(color,(0,-.13,0),(1.57,.707,1.504),.113)
        a.drum('Bronze',(0,.203,0),.818,.133,.035,sides=12)
        if i!=1:
            a.oval('Ensign' if i else 'Pewter',anchor,(0,.241,0),(.79,1.031,.79),sides=14,stacks=8)
        a.drum('Brass',(0,.99,0),.048,2.096,.012,sides=8)
        a.oval('Ivory',anchor,(0,2.073,0),(.093,.131,.093),sides=8,stacks=6)
        for j in range(6):
            y=-1.582-j*.77
            a.block('Sail' if (j+i)%3==0 else 'Pewter',(0,y,0),(2.003,.134,1.924),.05)
            for sign in (-1,1):
                for band in (-1,0,1):
                    face='Sail' if (i+j+band)%4 else 'Ensign'
                    a.block(face,(sign*.983,y+.33,.468*band),(.037,.266,.181),.01)
                    a.block(face,(.47*band,y+.33,sign*.946),(.181,.266,.037),.01)
        for x in (-.834,.834):
            for z in (-.79,.79):
                a.block('Pewter',(x,-3.559,z),(.247,5.842,.232),.046)
        tower=a.mesh('City tower '+str(i))
        for sign in (-1,1):
            for j in range(9):
                z=-(j*26+i*7)+rng.uniform(-1.6,1.6)
                a.place(f'Spire {i}.{sign}.{j}',tower,
                    (rng.uniform(14,32)*sign,rng.uniform(-6,16),z),(0,rng.uniform(-.2,.2),0))
                scale=rng.uniform(1.48,3.87)
                a.document['nodes'][-1]['scale']=[scale]*3
    harbor(a,rng)
    a.oval('Orange',anchor,(0,0,0),(1.91,1.84,4.866),sides=36,stacks=16)
    for z in (-2,-1.88,1.88,2):
        a.ring('Ivory',anchor,(0,0,z),1.757,.048,Z,sides=32)
    a.block('Enamel',(0,-1.814,0),(1.562,.855,3.205),.208)
    a.block('Brass',(0,-1.829,0),(1.69,.122,3.32),.041)
    a.block('Sail',(0,.853,4.23),(.25,2.05,1.064),.086,(.42,0,0))
    a.block('Petrol',(0,.055,4.023),(3.228,.18,.827),.085)
    vessel=a.mesh('Post airship')
    for i,(x,y,z,angle) in enumerate([(9,7,-22,.38),(-8,8,-39,-.63),(11,5,-72,-.72),(-12,10,-109,.663),
            (-9,7,-148,-.573),(10,9,-174,1.161),(-9,8,-205,-1.04)]):
        a.place('Airship '+str(i),vessel,(x,y,z),(0,angle,.036))
    # A continuous dark water band below the suspended track.
    a.block('Ocean',(0,-7.2,-96),(175,.46,303),.08)
    a.place('Estuary',a.mesh('Tidal basin'))

def watch(a):
    for finish,r,z,h in [('Midnight',1.852,-.082,.222),('Bronze',1.793,.08,.105),
                         ('Ink',1.71,.134,.101),('Ocean',1.636,.187,.041)]:
        a.drum(finish,(0,0,z),r,h,.031,Z,80)
    for finish,r,z,w in [('Pewter',1.814,.021,.039),('Brass',1.731,.142,.019),
                        ('Cyan',1.61,.219,.013),('Bronze',1.356,.209,.017),('Brass',1.154,.218,.019)]:
        a.ring(finish,anchor,(0,0,z),r,w,Z,sides=88)
    for k in range(48):
        u=k*tau/48
        a.block('Ivory' if k%4==0 else 'Pewter',(1.48*sin(u),1.48*cos(u),.23),
                (.041 if k%4==0 else .024,.184 if k%4==0 else .077,.044),.008,(0,0,-u))
    for tilt in (.518,-.562):
        a.ring('Brass',anchor,(0,0,.236),1.033,.013,(pi/2,0,tilt),depth=.57,sides=68)
    for i,(x,y,r) in enumerate([(-.94,-.32,.1),(.78,.51,.119),(.87,-.58,.062),(-.68,.5,.042)]):
        a.oval(('Brass','Cyan','Pewter','Brass')[i],anchor,(x,y,.26),(r,r,.055))
        a.ring('Ivory',anchor,(x,y,.27),r+.028,.012,Z)
    dial=a.mesh('Star clock')
    a.place('Departures',dial,(0,1.42,-1.55))
    a.place('Arrivals',dial,(0,1.42,-193.55))

def polestar(a):
    # A folded five-point brass badge, viewed from the approaching train.
    def triangle(finish,p,q,r):
        x,y,z=[j-i for i,j in zip(p,q)]
        u,v,w=[j-i for i,j in zip(p,r)]
        normal=Mica.unit([y*w-z*v,z*u-x*w,x*v-y*u])
        vertices,indices=a.sections[finish]
        first=len(vertices)
        vertices.extend((vert,normal) for vert in (p,q,r))
        indices.extend([first,first+1,first+2])
    def edge(i,z):
        radius=.164 if i%2 else .348
        return (-radius*sin(tau*i/10),radius*cos(tau*i/10),z)
    for i in range(10):
        p,q=edge(i,.06),edge(i+1,.06)
        r,s=edge(i,-.06),edge(i+1,-.06)
        triangle('Citrine' if i%2 else 'Ivory',(0,0,.162),p,q)
        triangle('Citrine',(0,0,-.12),s,r)
        triangle('Brass',p,r,q)
        triangle('Brass',r,s,q)
    a.ring('Bronze',anchor,(0,0,.139),.071,.019,Z,sides=18)
    a.oval('Pearl',anchor,(0,0,.154),(.062,.062,.032),sides=14,stacks=8)

def fixtures(a):
    # Orbit ring with four enamel studs.
    a.ring('Brass',anchor,(0,0,0),.39,.033,Z,sides=36)
    a.ring('Citrine',anchor,(0,0,.023),.391,.018,Z,sides=36)
    for i in range(4):
        u=tau*i/4
        a.oval('Ivory',anchor,(.391*cos(u),.391*sin(u),0),(.05,.05,.058),sides=10,stacks=6)
    polestar(a)
    star=a.mesh('Pilot star')
    a.block('Midnight',(0,.31,0),(5.46,.63,.352),.053)
    a.block('Flare',(0,.327,.16),(5.315,.45,.11),.034)
    a.block('Poppy',(0,.61,-.019),(5.256,.065,.315),.029)
    for j in (-1,0,1):
        x=j*lane
        for sign in (-1,1):
            a.block('Ivory',(x+sign*.22,.326,.219),(.574,.11,.053),.019,(0,0,-sign*.464))
        for side in (-1,1):
            a.block('Flare',(x+.578*side,.015,.477),(.126,.025,.355),.008)
    jump=a.mesh('Jump signal')
    a.block('Aubergine',(0,1.273,0),(1.409,2.592,.624),.119)
    a.block('Poppy',(0,1.327,.323),(1.257,2.354,.124),.059)
    a.block('Midnight',(0,1.32,.387),(1.104,2.226,.075),.034)
    for sign in (-1,1):
        a.block('Flare',(0,1.256,.445),(.193,1.169,.087),.038,(0,0,sign*.774))
    for y in (.26,2.267):
        a.block('Ivory',(0,y,.439),(.934,.081,.037),.013)
    block=a.mesh('Closed lane')
    chart=json.loads(Path(__file__).with_name('Route.json').read_text())
    for i,sector in enumerate(chart['sectors']):
        for j,line in enumerate(sector['lines']):
            beat,x,*event=line
            z=-2*(beat+32*i)
            index=i*12+j
            a.place(f'Star {index+1:02}',star,(lane*x,2.133 if event==['jump'] else 1.03,z))
            if event==['jump']:
                a.place(f'Leap {index+1:02}',jump,(0,0,z))
            elif event:
                side={'left':-1,'middle':0,'right':1}[event[0]]
                assert side!=x
                a.place(f'Signal {index+1:02}',block,(lane*side,0,z))

def ground_curves(path):
    # A contact curve per foot. Grounded clips rotate only about the local
    # X axis on the leg chain. Linear angle interpolation is the short slerp.
    def key(pose):
        def angle(which):
            x,y,z,w=pose[which,'rotation']
            if abs(y)+abs(z)>1e-7: raise ValueError('Grounded leg must be planar')
            return 2*atan2(x,w)
        return (pose['Pelvis','translation'][1],*(angle(part+side)
            for side in ('R','L') for part in ('Thigh','Knee','Ankle')))
    def blend(a,b,w):
        if any(abs(x-y)>pi for x,y in zip(a,b)): raise ValueError('Unexpected rotation arc')
        return [x+(y-x)*w for x,y in zip(a,b)]
    def idle(tick):
        # The imported idle was authored at 60 fps, once per two fixed ticks.
        t=tick//2
        a,b=[key(Mica.animate('Idle',(i%180)/180)) for i in (t,t+1)]
        return blend(a,b,.5*(tick%2))
    def sprint(tick):
        return key(run((tick%60)/60))
    def record(data):
        hip=data[0]
        row=[]
        for i in (1,4):
            thigh,knee,ankle=data[i:i+3]
            shin=thigh+knee
            pitch=shin+ankle
            sole=hip-.414*(cos(thigh)+cos(shin))-.092*cos(pitch)-.047*sin(pitch)
            row.extend([round(sole*50000),round(abs(sin(pitch))*30000)])
        if any(abs(x)>32767 for x in row): raise ValueError('Boot contact table overflow')
        return ','.join(str(x) for x in row)+','
    rows=[record(sprint(t)) for t in range(60)]
    rows.extend(record(blend(idle(240+t),sprint(t),Mica.smooth(t/12))) for t in range(12))
    # Every arrival lies on a whole beat. If a vault was already landing
    # we may reach the ground up to twelve sprint ticks into the next beat.
    for offset in range(13):
        rows.extend(record(blend(sprint(offset+t),idle(t),Mica.smooth(t/26))) for t in range(26))
    with path.open('x',encoding='utf-8') as f:
        f.write('// Sole center height and pitch from the same leg keys as the GLB.\n')
        f.write('namespace Starline;\n\ninternal static partial class Footing\n{\n')
        f.write('    private static System.ReadOnlySpan<short> Curve => [\n')
        for i in range(0,len(rows),5):
            f.write('        '+' '.join(rows[i:i+5])+'\n')
        f.write('    ];\n}\n')
    print(f'{len(rows)} boot samples, {len(rows)*8} contact bytes')

if __name__=='__main__':
    verify_gait()
    a=Aster.Station()
    a.document['nodes'][a.station]['name']='Meridian Line'
    a.clip('Sprint',.5,240,run)
    a.clip('Vault',.8,240,lambda t:run(t,True))
    way(a)
    stations(a)
    watch(a)
    fixtures(a)
    city(a)
    a.write(Path(sys.argv[2]))
    ground_curves(Path(sys.argv[2]).with_name('Boots.cs'))
    print(len(a.document['meshes']),'meshes,',len(a.document['nodes']),'nodes')
