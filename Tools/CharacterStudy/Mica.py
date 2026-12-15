"""Build the original Mica courier and its motion clips as a glTF 2.0 binary.
Python 3 standard library only. Writes a new file, with no external assets.
"""
from pathlib import Path
import argparse
import json
import math
import struct
from math import cos, sin, pi, tau, acos, atan2, sqrt


def add(a, b):
    return tuple(x+y for x, y in zip(a, b))


def turn(v, rotation):
    x, y, z = v
    a, b, c = rotation
    y, z = y*cos(a)-z*sin(a), y*sin(a)+z*cos(a)
    x, z = x*cos(b)+z*sin(b), -x*sin(b)+z*cos(b)
    return (x*cos(c)-y*sin(c), x*sin(c)+y*cos(c), z)


def quat(a=0, b=0, c=0):
    # Apply local X, Y, Z in order. glTF stores quaternion components xyzw.
    sx, sy, sz = sin(a/2), sin(b/2), sin(c/2)
    cx, cy, cz = cos(a/2), cos(b/2), cos(c/2)
    return (sx*cy*cz-cx*sy*sz, cx*sy*cz+sx*cy*sz,
            cx*cy*sz-sx*sy*cz, cx*cy*cz+sx*sy*sz)


def unit(v):
    scale = sqrt(sum(x*x for x in v))
    return tuple(x/scale for x in v)


def pad(data):
    data.extend(b'\0' * (-len(data) % 4))


# Linear albedo, metallic factor and roughness.
finishes = {
    'Midnight': ((.009, .024, .061), .36, .34),
    'Petrol': ((.012, .165, .265), .44, .31),
    'Lagoon': ((.021, .39, .475), .41, .31),
    'Porcelain': ((.92, .846, .697), .17, .30),
    'Brass': ((.91, .418, .097), .76, .28),
    'Poppy': ((.925, .076, .019), .1, .52),
    'Orange': ((.972, .254, .022), .13, .38),
    'Glass': ((.003, .022, .042), .25, .19),
    'Pearl': ((.58, .98, .937), .02, .27),
    'Slate': ((.065, .105, .17), .54, .38),
    'Rubber': ((.01, .014, .022), .03, .76),
}


class Asset:
    def __init__(self):
        self.binary = bytearray()
        self.document = {
            'asset': {'version': '2.0', 'generator': 'Cosmic Character Study'},
            'scene': 0, 'scenes': [{'nodes': [0, 1]}],
            'nodes': [{'name': 'Mica', 'mesh': 0, 'skin': 0}],
            'materials': [], 'buffers': [], 'bufferViews': [], 'accessors': [],
            'skins': [], 'meshes': [], 'animations': []
        }
        self.sections = {label: ([], []) for label in finishes}
        self.joints = {}
        self.rest = {}

    def joint(self, name, parent, position):
        if name in self.joints:
            raise ValueError(name)
        node = {'name': name, 'translation': position}
        nodes = self.document['nodes']
        if parent:
            nodes[self.joints[parent]].setdefault('children', []).append(len(nodes))
            node['translation'] = tuple(x-y for x, y in zip(position, self.rest[parent]))
        self.rest[name] = position
        self.joints[name] = len(nodes)
        nodes.append(node)

    def stream(self, data, kind, component=5126, bounds=False, target=0):
        """One typed, aligned view per accessor, with explicit element counts."""
        streams = self.document['accessors']
        views = self.document['bufferViews']
        width = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}[kind]
        element = struct.Struct('<'+str(width)+{5126: 'f', 5125: 'I', 5123: 'H', 5121: 'B'}[component])
        pad(self.binary)
        start = len(self.binary)
        for row in data:
            self.binary.extend(element.pack(*row))
        view = {'buffer': 0, 'byteOffset': start, 'byteLength': len(self.binary)-start}
        if target:
            view['target'] = target
        entry = {'bufferView': len(views), 'componentType': component, 'type': kind, 'count': len(data)}
        if bounds:
            entry['min'] = list(map(min, zip(*data)))
            entry['max'] = list(map(max, zip(*data)))
        views.append(view)
        streams.append(entry)
        return len(streams)-1

    def patch(self, material, joint, center, rotation, width, height, function, poles=False):
        vertices, indices = self.sections[material]
        first = len(vertices)
        for j in range(height+1):
            t = j/height
            for i in range(width):
                p, n = function(t, tau*i/width)
                p = add(center, turn(p, rotation))
                n = unit(turn(n, rotation))
                if isinstance(joint, tuple):
                    a, b = joint
                    # Soft bellows share the two segments, hard plating
                    # follows one transform. Weights stay in mesh space.
                    w = t*t*(3-2*t)
                    bones = (self.joints[a]-1, self.joints[b]-1, 0, 0)
                    weights = (1-w, w, 0, 0)
                else:
                    bones = (self.joints[joint]-1, 0, 0, 0)
                    weights = (1, 0, 0, 0)
                vertices.append((p, n, bones, weights))
        for j in range(height):
            for i in range(width):
                k = first+j*width+i
                l = first+j*width+(i+1) % width
                if not poles or j != height-1:
                    indices.extend((k, k+width, l+width))
                if not poles or j != 0:
                    indices.extend((k, l+width, l))

    def oval(self, material, joint, center, scale, rotation=(0, 0, 0), sides=24, stacks=14):
        x, y, z = scale

        def point(t, u):
            a = pi*(t-.5)
            i, j, k = cos(a)*cos(u), sin(a), cos(a)*sin(u)
            return ((i*x, j*y, k*z), (i/x, j/y, k/z))
        self.patch(material, joint, center, rotation, sides, stacks, point, True)

    def ring(self, material, joint, center, radius, thickness, rotation=(0, 0, 0), depth=1, sides=32):
        def point(t, u):
            a = t*tau
            r = radius+thickness*cos(a)
            return ((r*cos(u), thickness*sin(a), depth*r*sin(u)),
                    (cos(a)*cos(u), sin(a), cos(a)*sin(u)/depth))
        self.patch(material, joint, center, rotation, sides, 8, point)

    def form(self, material, joint, center, profile, rotation=(0, 0, 0), depth=1, sides=24):
        # A rounded surface of revolution defined by (height,radius).
        def point(t, u):
            k = round(t*(len(profile)-1))
            y, r = profile[k]
            lo, left = profile[max(k-1, 0)]
            hi, right = profile[min(k+1, len(profile)-1)]
            return ((r*cos(u), y, depth*r*sin(u)), ((hi-lo)*cos(u), left-right, (hi-lo)*sin(u)/depth))
        self.patch(material, joint, center, rotation, sides, len(profile)-1, point,
                   profile[0][1] == profile[-1][1] == 0)

    def assemble(self):
        inverse = []
        for x, y, z in self.rest.values():
            inverse.append((1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -x, -y, -z, 1))
        self.document['skins'].append({'name': 'Courier', 'joints': list(self.joints.values()),
            'skeleton': self.joints['Anchor'], 'inverseBindMatrices': self.stream(inverse, 'MAT4')})
        primitives = []
        for label, (vertices, indices) in self.sections.items():
            if not vertices:
                continue
            color, metal, rough = finishes[label]
            p, n, bones, weights = zip(*vertices)
            attrs = {'POSITION': self.stream(p, 'VEC3', bounds=True, target=34962),
                     'NORMAL': self.stream(n, 'VEC3', target=34962),
                     'JOINTS_0': self.stream(bones, 'VEC4', 5121, target=34962),
                     'WEIGHTS_0': self.stream(weights, 'VEC4', target=34962)}
            primitives.append({'attributes': attrs, 'material': len(primitives),
                'indices': self.stream([(x,) for x in indices], 'SCALAR', 5123 if len(p)<65535 else 5125,
                                       target=34963)})
            self.document['materials'].append({'name': label, 'pbrMetallicRoughness':
                {'baseColorFactor': [*color, 1], 'metallicFactor': metal, 'roughnessFactor': rough}})
        self.document['meshes'].append({'name': 'Mica courier', 'primitives': primitives})

    def clip(self, name, seconds, rate, generator):
        count = round(seconds*rate)
        tracks = {}
        for i in range(count+1):
            # One identical endpoint permits both clamped and looping playback.
            for key, value in generator((i % count)/count).items():
                tracks.setdefault(key, []).append(value)
        time = self.stream([(i/rate,) for i in range(count+1)], 'SCALAR', bounds=True)
        samplers, channels = [], []
        for (joint, path), rows in tracks.items():
            if len(rows) != count+1:
                raise ValueError('Incomplete track')
            channels.append({'sampler': len(samplers), 'target': {'node': self.joints[joint], 'path': path}})
            values = self.stream(rows, 'VEC4' if path == 'rotation' else 'VEC3')
            samplers.append({'input': time, 'output': values, 'interpolation': 'LINEAR'})
        self.document['animations'].append({'name': name, 'samplers': samplers, 'channels': channels})

    def write(self, file):
        pad(self.binary)
        self.document['buffers'] = [{'byteLength': len(self.binary)}]
        payload = json.dumps(self.document, separators=(',', ':'), allow_nan=False).encode()
        payload += b' '*(-len(payload) % 4)
        with file.open('xb') as f:
            f.write(struct.pack('<4sIIII', b'glTF', 2, len(payload)+len(self.binary)+28, len(payload), 0x4e4f534a))
            f.write(payload)
            f.write(struct.pack('<II', len(self.binary), 0x004e4942))
            f.write(self.binary)
        parts = [part for mesh in self.document['meshes'] for part in mesh['primitives']]
        streams = self.document['accessors']
        vertices = sum(streams[p['attributes']['POSITION']]['count'] for p in parts)
        triangles = sum(streams[p['indices']]['count']//3 for p in parts)
        print(file.name, len(self.joints), 'joints,', vertices, 'vertices,',
              triangles, 'triangles,', file.stat().st_size, 'bytes')


def courier(a, stage):
    a.joint('Anchor', None, (0, 0, 0))
    a.joint('Pelvis', 'Anchor', (0, .92, 0))
    a.joint('Spine', 'Pelvis', (0, 1.05, 0))
    a.joint('Chest', 'Spine', (0, 1.28, 0))
    a.joint('Neck', 'Chest', (0, 1.5, 0))
    a.joint('Head', 'Neck', (0, 1.64, 0))
    a.joint('Tail', 'Chest', (0, 1.457, -.194))

    # Weatherproof porcelain casing, lacquered inset face and a signal mast.
    a.oval('Porcelain', 'Head', (0, 1.708, 0), (.366, .272, .303), sides=48, stacks=28)
    a.oval('Midnight', 'Head', (0, 1.674, .144), (.34, .216, .197), sides=48, stacks=28)
    a.oval('Brass', 'Head', (0, 1.676, .166), (.331, .207, .182), sides=48, stacks=28)
    a.oval('Glass', 'Head', (0, 1.676, .188), (.318, .195, .174), sides=48, stacks=28)
    a.oval('Petrol', 'Head', (0, 1.95, -.033), (.087, .054, .081))
    a.oval('Midnight', 'Head', (0, 2.013, -.063), (.018, .112, .018), (-.4, 0, 0))
    a.oval('Brass', 'Head', (0, 2.106, -.103), (.044, .044, .044))
    a.oval('Pearl', 'Head', (0, 2.119, -.106), (.038, .046, .038))
    a.oval('Brass', 'Head', (0, 1.91, .195), (.042, .035, .031))
    a.oval('Petrol', 'Head', (0, 1.918, .206), (.022, .025, .02))
    a.oval('Midnight', 'Neck', (0, 1.48, 0), (.121, .109, .114))
    # Layered scarf and its two swallowtail ends.
    a.ring('Poppy', 'Chest', (0, 1.435, -.013), .198, .068, (.095, 0, .057), .88)
    a.ring('Orange', 'Chest', (0, 1.468, -.006), .202, .051, (-.095, 0, -.048), .88)
    a.oval('Poppy', 'Chest', (-.06, 1.391, .151), (.175, .104, .053), (.19, -.22, .28))
    a.oval('Poppy', 'Tail', (-.12, 1.426, -.47), (.085, .022, .328), (-.16, .43, .14))
    a.oval('Orange', 'Tail', (-.028, 1.435, -.409), (.063, .023, .264), (-.05, .16, -.09))
    # Torso, bellows, equipment belt, brass beacon on the breastplate.
    a.oval('Midnight', 'Pelvis', (0, .922, 0), (.231, .126, .161))
    a.oval('Petrol', ('Pelvis', 'Spine'), (0, 1.024, 0), (.199, .162, .154))
    a.oval('Lagoon', ('Spine', 'Chest'), (0, 1.208, 0), (.26, .252, .187), sides=36, stacks=20)
    a.oval('Petrol', 'Chest', (0, 1.253, .009), (.272, .184, .194))
    a.oval('Porcelain', 'Chest', (0, 1.207, .104), (.184, .142, .114))
    a.ring('Brass', 'Chest', (0, 1.205, .218), .064, .012, (pi/2, 0, 0))
    a.oval('Midnight', 'Chest', (0, 1.205, .213), (.066, .066, .022))
    a.oval('Pearl', 'Chest', (0, 1.205, .227), (.025, .05, .015), (0, 0, -.4))
    a.ring('Rubber', 'Pelvis', (0, .997, 0), .196, .034, depth=.8)
    a.oval('Brass', 'Pelvis', (0, .996, .174), (.062, .046, .023))
    a.oval('Midnight', 'Pelvis', (0, .996, .19), (.037, .025, .012))
    a.oval('Brass', 'Chest', (0, 1.224, -.199), (.207, .186, .112))
    a.oval('Midnight', 'Chest', (0, 1.221, -.237), (.191, .162, .089))
    a.oval('Petrol', 'Chest', (0, 1.249, -.259), (.177, .133, .081))
    for sign, side in ((-1, 'R'), (1, 'L')):
        x = sign*.165
        up, lo, foot = [name+side for name in ('Thigh', 'Knee', 'Ankle')]
        arm, fore, hand = [name+side for name in ('Arm', 'Elbow', 'Glove')]
        a.joint(up, 'Pelvis', (x, .92, 0))
        a.joint(lo, up, (x, .506, 0))
        a.joint(foot, lo, (x, .092, 0))
        xarm = sign*.351
        a.joint(arm, 'Chest', (xarm, 1.34, 0))
        a.joint(fore, arm, (xarm, 1.082, 0))
        a.joint(hand, fore, (xarm, .86, 0))

        a.oval('Pearl', 'Head', (sign*.119, 1.69, .346), (.037, .073, .021), (0, .247*sign, -.06*sign))
        a.oval('Lagoon', 'Head', (sign*.174, 1.608, .318), (.039, .01, .01), (.14, .396*sign, .13*sign))
        a.oval('Petrol', 'Head', (sign*.347, 1.692, 0), (.071, .129, .132))
        a.ring('Brass', 'Head', (sign*.389, 1.692, 0), .086, .022, (0, 0, pi/2))
        a.oval('Lagoon', 'Head', (sign*.39, 1.692, 0), (.04, .075, .075))
        a.oval('Pearl', 'Head', (sign*.423, 1.692, 0), (.01, .021, .021))
        a.oval('Poppy', 'Head', (sign*.219, 1.866, -.094), (.065, .082, .194), (.37, -.02, .78*sign))

        # Legs. The soles have a known contact at y=0 under the ankle.
        a.oval('Slate', up, (x, .739, 0), (.069, .214, .067))
        a.oval('Porcelain', up, (x, .727, 0), (.091, .164, .095))
        a.ring('Petrol', up, (x, .653, 0), .076, .012)
        a.oval('Midnight', (lo, up), (x, .506, 0), (.078, .116, .079))
        a.oval('Brass', lo, (x+sign*.058, .506, 0), (.027, .048, .048))
        a.oval('Slate', lo, (x, .296, 0), (.067, .209, .066))
        a.form('Petrol', lo, (x, .298, 0), [(-.153, 0), (-.149, .071), (-.139, .083),
               (.057, .109), (.092, .108), (.107, .099), (.108, 0)])
        a.ring('Orange', lo, (x, .361, 0), .105, .011)
        a.ring('Brass', lo, (x, .39, 0), .102, .013)
        a.oval('Rubber', (foot, lo), (x, .117, 0), (.082, .076, .08))
        a.form('Rubber', foot, (x, 0, .047), [(0, 0), (0, .093), (.007, .112),
               (.036, .119), (.052, .114), (.056, 0)], depth=1.49)
        a.oval('Lagoon', foot, (x, .078, .041), (.119, .073, .176))
        a.oval('Porcelain', foot, (x, .079, .123), (.11, .061, .104))
        a.ring('Brass', foot, (x, .139, .0), .084, .013)

        # The lower sleeves, mitts and thumbs follow distinct joints.
        a.oval('Midnight', arm, (xarm, 1.34, 0), (.103, .091, .093))
        a.oval('Slate', arm, (xarm, 1.208, 0), (.059, .162, .062))
        a.oval('Porcelain', arm, (xarm, 1.271, 0), (.097, .125, .104))
        a.ring('Poppy', arm, (xarm, 1.201, 0), .079, .012)
        a.oval('Rubber', (fore, arm), (xarm, 1.082, 0), (.069, .098, .069))
        a.oval('Brass', fore, (xarm+sign*.052, 1.082, 0), (.02, .039, .038))
        a.oval('Petrol', fore, (xarm, .949, 0), (.09, .148, .091))
        a.ring('Orange', fore, (xarm, .884, 0), .083, .013)
        a.ring('Brass', fore, (xarm, .858, 0), .081, .012)
        a.oval('Midnight', hand, (xarm, .782, .009), (.071, .095, .081))
        a.oval('Lagoon', hand, (xarm+sign*.031, .768, .007), (.051, .067, .078))
        a.oval('Slate', hand, (xarm-sign*.045, .796, .071), (.036, .053, .044), (-.34, 0, 0))
    if stage:
        a.form('Slate', 'Anchor', (0, 0, 0), [(-.178, 0), (-.178, .792), (-.17, .855),
               (-.102, .903), (-.044, .903), (-.022, .885), (-.005, .864),
               (0, .85), (0, .822), (0, 0)], sides=96)
        a.ring('Brass', 'Anchor', (0, -.061, 0), .901, .01, sides=96)
        a.ring('Lagoon', 'Anchor', (0, -.009, 0), .73, .013, sides=96)
        a.ring('Orange', 'Anchor', (0, -.006, 0), .67, .007, sides=96)
        for k in range(24):
            u = k*tau/24
            a.oval('Pearl' if k%3 == 0 else 'Petrol', 'Anchor', (.79*sin(u), -.003, .79*cos(u)),
                   (.01, .009, .036 if k%3 == 0 else .015), (0, u, 0), 12, 6)
    a.assemble()


def smooth(value):
    x = min(1., max(0., value))
    return x*x*(3-2*x)


def animate(mode, t):
    phase = tau*t
    pace = mode == 'Walk'
    wave = smooth(t*5)*smooth((1-t)*5) if mode == 'Wave' else 0
    hips = .858 + .029*sin(phase)**2 if pace else .897+.009*sin(phase)
    pose = {('Pelvis', 'translation'): (0, hips, 0)}

    def rotate(node, *angles):
        pose[node, 'rotation'] = quat(*angles)

    twist = cos(phase) if pace else 0.
    rotate('Spine', -.077 if pace else .012*sin(phase), .067*twist, .008*sin(phase))
    rotate('Chest', 0., .076*twist+.098*wave, .039*wave)
    rotate('Neck', .041 if pace else 0., -.085*twist, .032*wave)
    rotate('Head', .036+.023*sin(phase*2) if pace else .027*cos(phase),
           -.079*twist-.136*wave+.046*sin(phase), -.043*sin(phase)+.118*wave)
    rotate('Tail', (.144 if pace else -.007)+.068*sin(phase*2),
           .14*sin(phase), .06*cos(phase))
    for sign, side in ((-1, 'R'), (1, 'L')):
        # Heel strike to toe off covers half a metre at one metre per
        # second. A Hermite return preserves foot velocity at both ends.
        p = (t + (.5 if sign > 0 else 0.)) % 1.
        swing = max(0., 2*p-1.) if pace else 0.
        cycle = sin(pi*swing)**2
        z = (.25-p+smooth(swing)) if pace else 0.
        h = hips-.092-.154*cycle
        half = acos(sqrt(h*h+z*z)/.828)
        thigh = -atan2(z, h)-half
        rotate('Thigh'+side, thigh)
        rotate('Knee'+side, 2*half)
        rotate('Ankle'+side, -thigh-2*half+.21*cycle*cos(pi*swing))

        reach = cos(tau*p) if pace else .035*sin(phase)*sign
        lift = wave if sign < 0 else 0.
        rotate('Arm'+side, .12+.51*reach-.27*lift, -.24*lift,
               sign*(.129+.03*sin(phase)+1.407*lift))
        rotate('Elbow'+side, -.334+.117*reach-.043*lift, 0.,
               sign*(.006+lift*(1.106+.351*sin(phase*4))))
        rotate('Glove'+side, .07-.2*lift, .15*sign, sign*lift*(.22+.23*sin(phase*4-.48)))
    return pose


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', type=Path)
    parser.add_argument('--stage', action='store_true', help='Add a stationary turntable for close inspection')
    args = parser.parse_args()
    model = Asset()
    courier(model, args.stage)
    for name, duration in (('Idle', 3), ('Walk', 1), ('Wave', 2)):
        model.clip(name, duration, 60, lambda t: animate(name, t))
    model.write(args.file)


if __name__ == '__main__':
    main()
