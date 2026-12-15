"""Generate the original Aster Station character scene. Python 3, no dependencies.
Put this script next to Mica.py. The hull, platform and instruments are rigid
glTF instances. The courier is the only object with a skeleton and clips.
"""
import argparse
from math import cos, sin, pi, tau
from pathlib import Path
import Mica

Mica.finishes.update({
    'Enamel': ((.009, .062, .089), .29, .41),
    'Ink': ((.006, .019, .032), .36, .51),
    'Pewter': ((.11, .185, .217), .71, .31),
    'Bronze': ((.54, .222, .056), .74, .36),
    'Ensign': ((.032, .32, .33), .26, .29),
    'Ivory': ((.962, .743, .38), .08, .27),
    'Dusk': ((.023, .087, .13), .04, .61),
    'Steel': ((.083, .123, .174), .43, .32),
})
Z = (pi/2, 0, 0)
anchor = 'Anchor'


class Station(Mica.Asset):
    def __init__(self):
        super().__init__()
        Mica.courier(self, False)
        for name, length in (('Idle', 3), ('Walk', 1), ('Wave', 2)):
            self.clip(name, length, 60, lambda t: Mica.animate(name, t))
        self.sections = {label: ([], []) for label in Mica.finishes}
        self.surfaces = {m['name']: i for i, m in enumerate(self.document['materials'])}
        self.station = len(self.document['nodes'])
        self.document['nodes'].append({'name': 'Aster Station', 'children': []})
        self.document['scenes'][0]['nodes'].append(self.station)

    def mesh(self, name):
        # Rigid meshes get no weights. Repeated placements reference the
        # same index. Keep even the actor's shared finishes interned.
        sections = []
        for label, (vertices, indices) in self.sections.items():
            if not vertices:
                continue
            if label not in self.surfaces:
                self.surfaces[label] = len(self.surfaces)
                color, metal, rough = Mica.finishes[label]
                self.document['materials'].append({'name': label, 'pbrMetallicRoughness':
                    {'baseColorFactor': [*color, 1], 'metallicFactor': metal, 'roughnessFactor': rough}})
            p, n = zip(*(v[:2] for v in vertices))
            attributes = {'POSITION': self.stream(p, 'VEC3', bounds=True, target=34962),
                          'NORMAL': self.stream(n, 'VEC3', target=34962)}
            sections.append({'attributes': attributes, 'material': self.surfaces[label],
                'indices': self.stream([(x,) for x in indices], 'SCALAR', 5123 if len(p)<65535 else 5125,
                                       target=34963)})
            vertices.clear()
            indices.clear()
        if not sections:
            raise ValueError(name)
        self.document['meshes'].append({'name': name, 'primitives': sections})
        return len(self.document['meshes'])-1

    def place(self, name, mesh, location=(0, 0, 0), rotation=(0, 0, 0)):
        i = len(self.document['nodes'])
        self.document['nodes'].append({'mesh': mesh, 'name': name, 'translation': location,
                                       'rotation': Mica.quat(*rotation)})
        self.document['nodes'][self.station]['children'].append(i)

    def block(self, label, center, size, radius=.015, rotation=(0, 0, 0)):
        # Round all twelve edges with a surface projected from a box.
        vertices, indices = self.sections[label]
        h = [x*.5 for x in size]
        r = min(radius, min(h)*.8)
        inner = [x-r for x in h]
        for k in range(3):
            u, v = (k+1)%3, (k+2)%3
            for sign in (-1, 1):
                first = len(vertices)
                for j, b in enumerate((-h[v],-inner[v],inner[v],h[v])):
                    for i, a in enumerate((-h[u],-inner[u],inner[u],h[u])):
                        q = [0.]*3
                        q[k], q[u], q[v] = sign*h[k], a, sign*b
                        c = [min(d,max(-d,x)) for x,d in zip(q,inner)]
                        n = Mica.unit([x-y for x,y in zip(q,c)])
                        p = [x+f*r for x,f in zip(c,n)]
                        vertices.append((Mica.add(center, Mica.turn(p,rotation)), Mica.turn(n,rotation)))
                        if i and j:
                            end = first+j*4+i
                            indices.extend((end-5,end-4,end,end-5,end,end-1))

    def drum(self, label, center, radius, height, bevel, rotation=(0, 0, 0), sides=64):
        h = height/2
        r = min(bevel,h*.75,radius*.34)
        self.form(label,anchor,center,[(-h,0),(-h,radius-r),(-h+.3*r,radius-.27*r),
            (-h+r,radius),(h-r,radius),(h-.3*r,radius-.27*r),(h,radius-r),(h,0)],
            rotation,sides=sides)


def deck(a):
    a.block('Ink',(0,-.31,0),(14,.25,12),.04)
    for k in range(11):
        x = (k-5)*.84
        a.block('Steel' if k%2 else 'Slate',(x,-.21,0),(.832,.08,9),.012)
    for sign in (-1,1):
        for x in (1.43,1.51,2.4):
            a.block('Bronze',(sign*x,-.17,0),(.027,.013,8.5),.004)
        for i in range(-4,5):
            a.block('Ensign',(sign*1.72,-.16,i*.7),(.18,.018,.036),.005)
    a.place('Flight deck',a.mesh('Deck'))
    a.drum('Midnight',(0,-.112,0),1.04,.136,.04,sides=128)
    a.drum('Rubber',(0,-.053,0),.97,.057,.011,sides=128)
    a.drum('Pewter',(0,-.036,0),.919,.072,.013,sides=128)
    for color,r,y,t in [('Brass',1.031,-.098,.013),('Bronze',.92,-.027,.007),
                        ('Ensign',.858,-.002,.013),('Brass',.704,-.004,.008)]:
        a.ring(color,anchor,(0,y,0),r,t,sides=112)
    for k in range(36):
        u=k*tau/36
        a.block('Ivory' if k%3==0 else 'Enamel',(.787*sin(u),0,.787*cos(u)),
                (.014,.01,.067 if k%3==0 else .024),.003,(0,u,0))
    a.place('Courier lift',a.mesh('Docking rings'))


def observatory(a):
    a.block('Dusk',(0,1.9,-2.62),(13,5,.3),.12)
    a.block('Ink',(0,.09,-2.3),(11,.43,.48),.04)
    a.block('Bronze',(0,.31,-2.23),(11,.045,.36))
    a.place('Instrument wall',a.mesh('Bulkhead'))
    for finish,r,z,h in [('Midnight',1.77,-2.36,.24),('Bronze',1.71,-2.22,.14),
                         ('Ink',1.66,-2.12,.14),('Enamel',1.5,-2.037,.04)]:
        a.drum(finish,(0,1.33,z),r,h,.033,Z,112)
    for finish,r,z,w in [('Pewter',1.748,-2.232,.026),('Brass',1.69,-2.137,.017),
                         ('Bronze',1.56,-2.05,.011),('Brass',1.482,-2.01,.021),
                         ('Ensign',1.413,-2.02,.022),('Pewter',1.226,-2.01,.014)]:
        a.ring(finish,anchor,(0,1.33,z),r,w,Z,sides=112)
    for k in range(60):
        u=k*tau/60
        major=k%5==0
        a.block('Brass' if major else 'Pewter',
                (-1.326*sin(u),1.33+1.326*cos(u),-1.998),
                (.041 if major else .019,.134 if major else .05,.026),.008,(0,0,u))
        if major:
            a.oval('Pewter',anchor,(1.608*sin(u),1.33+1.608*cos(u),-2.039),(.047,.047,.027),sides=12,stacks=8)
    a.place('Ephemeris dial',a.mesh('Astronomical clock'))
    # Thin tilted orbital tracks with hand-set brass markers.
    for tilt,r,depth in [(.48,1.135,.51),(-.39,1.09,.68)]:
        a.ring('Bronze',anchor,(0,1.33,-1.967),r,.008,(pi/2,0,tilt),depth=depth,sides=120)
    for i,(x,y,r) in enumerate([(-.94,1.02,.1),(.78,1.84,.119),(.87,.75,.062),(-.68,1.83,.042)]):
        a.oval(('Brass','Ensign','Pewter','Brass')[i],anchor,(x,y,-1.944),(r,r,.055))
        a.ring('Ivory',anchor,(x,y,-1.922),r+.028,.006,Z)
    a.place('Star chart',a.mesh('Planetary orbits'))
    for sign in (-1,1):
        a.block('Midnight',(.25*sign,1.45,0),(.38,3.8,.48),.08)
        a.block('Bronze',(.27*sign,1.36,.24),(.22,3.5,.04))
        for x in (.215,.27,.325):
            a.block('Enamel',(x*sign,1.38,.262),(.037,3.4,.039))
    a.drum('Pewter',(0,1.36,.26),.079,3.34,.021,sides=32)
    a.drum('Ivory',(0,1.48,.26),.119,1.84,.036,sides=32)
    for y in (.39,.51,2.45,2.57):
        a.drum('Brass',(0,y,.26),.194,.058,.02,sides=32)
    for sign in (-1,1):
        a.block('Enamel',(.23*sign,1.44,.289),(.315,2.1,.12),.048)
    column=a.mesh('Navigation light')
    for sign,name in [(-1,'West'),(1,'East')]:
        a.place(name+' beacon',column,(sign*2.08,0,-1.86))
    a.block('Enamel',(0,1.4,0),(1.2,3.6,.36),.06)
    for i in range(16):
        a.block('Pewter',(0,.68+i*.106,.174),(.978,.054,.096),.018,(.18,0,0))
    for y in (.53,2.464):
        a.block('Bronze',(0,y,.15),(1.12,.086,.2),.023)
    panel=a.mesh('Vent')
    for sign,name in [(-1,'West'),(1,'East')]:
        for i in range(3):
            a.place(name+' grille '+str(i+1),panel,(sign*(3.16+.94*i),0,-1.81+.8*i),(0,-.72*sign,0))


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file',type=Path)
    scene=Station()
    deck(scene)
    observatory(scene)
    scene.write(parser.parse_args().file)
    print(len(scene.document['meshes']),'meshes,',len(scene.document['nodes']),'nodes')
