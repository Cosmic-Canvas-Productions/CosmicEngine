"""Exercise the same trusted C# project through Studio's public MCP interface.
Uses a local test cache, the normal read-only project grants and no input hooks.
"""
import base64
import csv
import hashlib
import json
from pathlib import Path
import queue
import struct
import subprocess
import sys
import threading

def require(condition, msg):
    if not condition:
        raise ValueError(msg)

def mix(n, word):
    return ((n ^ word)*1099511628211)&0xffffffffffffffff

class Agent:
    def __init__(self, studio, project, dest, graphics, *, save=False, export=False):
        require(graphics or not (save or export),'Only Studio can edit or export a project')
        require((project.parent/'API/Cosmic.dll').read_bytes()==studio.with_name('Cosmic.dll').read_bytes(),
                'Project API differs from the selected host')
        self.save, self.export = save, export
        self.graphics=graphics
        self.project=project
        self.dest = dest
        self.calls = 0
        self.events = []
        self.pending = queue.Queue()
        self.log = (dest/'Studio.log').open('xb')
        assets=project.parent/'Assets'
        command=['dotnet',str(studio)]
        if graphics:
            command+=['--project',str(project),'--trust-project',
                '--cache',str(dest/'Cache'),'--stdio','--validation','--check',str(dest/'Review')]
            if save: command.append('--allow-level-writes')
            if export: command.append('--allow-project-export')
        else:
            command+=['--scene',str(assets/'Game.scene.json'),'--library',str(assets/'Game.cpack'),
                      '--motion',str(assets/'Game.crig'),'--pose-slots','1','--audio',str(assets/'Audio/Game.caudio'),
                      '--scripts',str(project.parent/'bin/Release/net10.0/Game.dll'),'--stdio']
        self.process = subprocess.Popen(command,
            stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=self.log,
            creationflags=subprocess.CREATE_NO_WINDOW)
        def output():
            try:
                for data in self.process.stdout:
                    self.pending.put(data)
            finally:
                self.pending.put(None)
        self.reader = threading.Thread(target=output,daemon=True)
        self.reader.start()

    def close(self):
        try:
            self.process.stdin.close()
            try:
                code = self.process.wait(timeout=45)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=10)
                raise
            self.reader.join(15)
            self.process.stdout.close()
            require(code==0,f'Studio terminated with {code}')
        finally:
            self.log.close()
            with (self.dest/'Calls.json').open('x') as out:
                json.dump(self.events,out,indent=2)

    def send(self, method, params, notify=False):
        data = dict(jsonrpc='2.0',method=method,params=params)
        if not notify:
            self.calls += 1
            data['id'] = self.calls
        self.process.stdin.write(json.dumps(data).encode()+b'\n')
        self.process.stdin.flush()
        if notify: return
        while True:
            data = self.pending.get(timeout=135)
            require(data is not None,'Studio closed before its reply')
            # Preserve the sign bit of IEEE negative zero. Python would normally
            # convert an unadorned JSON -0 token to the integer zero.
            reply = json.loads(data,parse_int=lambda token: -0.0 if token=='-0' else int(token))
            if 'id' not in reply: continue
            require(reply['id']==self.calls, 'Unexpected RPC order')
            if 'error' in reply: raise ValueError(reply['error'])
            return reply['result']

    def start(self):
        info = self.send('initialize',dict(protocolVersion='2025-06-18',capabilities={},
                     clientInfo=dict(name='Starline checks',version='1')))
        self.send('notifications/initialized',{},True)
        tools = self.send('tools/list',{})
        names = {t['name'] for t in tools['tools']}
        require({'scene_status','play_step','play_begin','play_observe',
                'play_ui','play_audio','play_end'}<=names,'Missing game tools')
        if self.graphics: require({'studio_frame','studio_animations'}<=names,'Missing Studio capabilities')
        for tool in tools['tools']:
            if tool['name'] in ('play_ui','play_audio','studio_animations'):
                require(tool['annotations']['readOnlyHint'],'Unexpected write permissions')
        require(('studio_export_game' in names)==self.export and
                ('studio_save_level' in names)==self.save,'Wrong export or save grant')
        require(not {'studio_write_script','checkpoint_save','checkpoint_restore',
                     'scene_save_copy','model_import','prefab_save'} & names,'Excess grants')
        print('MCP',info['protocolVersion'],len(names),'tools',flush=True)
        self.state = self.call('scene_status')

    def call(self, tool, raw=False, reject=False, **args):
        reply = self.send('tools/call',dict(name=tool,arguments=args))
        ok = not reply.get('isError',False)
        self.events.append(dict(id=self.calls,name=tool,ok=ok,arguments=args))
        if reject:
            require(not ok,'Unexpectedly accepted '+tool)
            return
        if not ok: raise ValueError((tool,reply['content'][0]['text'][:600]))
        return reply if raw else reply['structuredContent']

    def change(self, tool, **args):
        self.state=self.call(tool,revision=self.state['revision'],**args)

    def frame(self, name):
        view=self.call('studio_status')['view']
        reply=self.call('studio_frame',raw=True,revision=self.state['revision'],view=view)
        info = json.loads(next(i['text'] for i in reply['content'] if i['type']=='text'))
        image=base64.b64decode(next(i['data'] for i in reply['content'] if i['type']=='image'),validate=True)
        require(info['view']==view and info['state']['revision']==self.state['revision'],'View drift')
        require(image.startswith(b'\x89PNG\r\n\x1a\n'),'Unexpected capture format')
        (self.dest/(name+'.png')).write_bytes(image)
        return hashlib.sha256(image).hexdigest()

    def pose(self):
        objects=[]
        for offset in range(0,self.state['objectCount'],64):
            data=self.call('scene_list',offset=offset,limit=64)
            require(data['state']['revision']==self.state['revision'],'Revision drift')
            objects.extend(data['objects'])
        visibility={row['id']:row['visibleInHierarchy'] for row in objects}
        require(len(visibility)==self.state['objectCount'],'Unexpected object page')
        pose=14695981039346656037
        for row in objects:
            hidden=int(not row['visible'])
            if row['parent']!='0' and not visibility[row['parent']]:
                hidden|=2
            require(row['visibleInHierarchy']==(hidden==0),'Visibility drift')
            for n in struct.unpack('<16I',struct.pack('<16f',*row['world'])):
                pose=mix(pose,n)
            if hidden: pose=mix(pose,0x56495300|hidden)
        return pose

    def read(self, tick, row):
        rev=self.state['revision']
        motor=self.call('play_observe',revision=rev,id='1',script='47001')
        values={v['name']:v['value'][v['type']] for v in motor['fields']}
        require(len(values)==13,'Missing inspector fields')
        if row:
            for field in ('Phase','CourseTick','Stars','Hits','Score','Chain','Record','Lane','Jumps','Crossed','Won','Muted'):
                column={'CourseTick':'course'}.get(field,field.lower())
                require(str(values[field])==row[column],f'{field} disagrees at tick {tick}')
        sound=self.call('play_audio',revision=rev)
        meter=sound['mix']
        require(sound['revision']==rev and sound['total']==16 and sound['rate']==48000 and
                meter['ticks']==str(tick) and meter['clipped']==meter['ignored']==meter['stolen']==meter['refused']=='0',
                'Unexpected bank, clock or mixer activity')
        if row: require(meter['hash']==row['audio'],'Incorrect cumulative PCM digest')
        phase=values['Phase']
        anchor={0:(251,535,'Launch'),1:(1200,55,'Station'),2:(1170,664,'Launch'),
                3:(251,535,'Launch'),4:(251,535,'Launch')}[phase]
        commands=[]
        while True:
            page=self.call('play_ui',revision=rev,offset=len(commands),limit=17,
                           width=1280,height=720,x=anchor[0],y=anchor[1])
            require(page['tick']==str(tick) and page['revision']==rev and page['hit']==anchor[2],
                    'Wrong control or UI tick')
            if row: require(page['hash']==row['ui'],'Incorrect HUD digest')
            require(0<len(page['commands'])<=17,'Empty UI page')
            commands.extend(page['commands'])
            if len(commands)>=page['total']: break
        require(len(commands)==page['total'] and all(i==r['index'] and r['owner']=='1' and r['script']=='47001'
                for i,r in enumerate(commands)),'Disordered UI')
        buttons={c['action'] for c in commands if c['actionId']}
        expected={0:{'Launch','Sound'},1:{'Station'},2:{'Launch','Hold','Port','Starboard'},
                  3:{'Launch','Station','Sound'},4:{'Launch','Station','Sound'}}
        require(buttons==expected[phase] and len(buttons)==page['buttons'],'Controls disagree with phase')
        if phase==2:
            require(self.call('play_ui',revision=rev,limit=1,width=640,height=360,x=33,y=330)['hit']=='Port',
                    'Reduced viewport lost the lane action')
        world=self.pose()
        pose=f'{world:016x}'
        animation=None
        if self.graphics:
            anim=self.call('studio_animations',revision=rev,id='1',offset=0,limit=5)
            require(anim['revision']==rev and anim['gameTick']==str(tick) and anim['active']==1 and
                    anim['joints']==19 and [c['name'] for c in anim['clips']]==['Idle','Walk','Wave','Sprint','Vault'],
                    'Missing character information')
            animation=anim['playback']
            require(animation['paused']==(phase==3),'Pause and pose clocks disagree')
            if row: require(animation['to']['clip']==int(row['clip']),'Animation differs from headless play')
            world=character(world,animation)
            if row and f'{world:016x}'!=row['world']:
                with (self.dest/'Difference.json').open('x') as out:
                    json.dump(dict(tick=tick,pose=pose,actual=f'{world:016x}',expected=row['world'],animation=animation),out,indent=2)
                raise ValueError(f'Pose digest mismatch at {tick}: {world:016x} vs {row["world"]}')
        return dict(values=values,pose=pose,world=(f'{world:016x}' if self.graphics else None),
                    ui=page['hash'],audio=meter['hash'],animation=animation,commands=commands)

def character(pose,frame):
    value=pose
    def add(n):
        nonlocal value
        value=mix(value,int(n))
    add(0x414e494d0001)
    add(1)
    add(frame['objectId'])
    add(frame['script'])
    flags=4 if frame['paused'] else 0
    for bit,label in [(1,'from'),(2,'to')]:
        cursor=frame[label]
        add(cursor['clip']+1)
        add(cursor['tick'])
        if cursor['loop']:flags|=bit
    add(frame['elapsedTicks'])
    add(frame['fadeTicks'])
    add(flags)
    return value

def run(agent,source):
    agent.start()
    original=agent.pose()
    if agent.graphics: agent.frame('Editor')
    before=agent.state['revision']
    agent.call('play_ui',revision=before,reject=True)
    agent.change('play_begin')
    for tool in ['play_step','play_audio','play_ui']:
        agent.call(tool,revision=before,reject=True,**({'ticks':1} if tool=='play_step' else {}))
    require(agent.call('scene_status')['revision']==agent.state['revision'],'Rejected edit advanced time')
    with (source/'Trace.csv').open() as f:
        timeline=list(csv.DictReader(f))
    steps=json.loads((source/'Input.json').read_text())
    marks={0:'Ready',106:'Welcome',186:'Boarding',364:'Leaving',534:'Sprint',685:'Turn',
           1201:'Flying',1287:'Landing',1886:'Vault',2390:'Copper',3450:'Lane',
           4311:'Light',5396:'Approach',5990:'Jump',6121:'Arrival',6261:'Clock',6420:'Wave'}
    if source.name=='pause':
        marks={0:'Ready',802:'Running',811:'Held',832:'Quiet',861:'Resumed',1244:'Takeoff',
               1267:'HeldAbove',1345:'Above',2424:'Quiet2',5601:'Homebound',6652:'Wave'}
    if source.name=='practice':
        marks={0:'Ready',2522:'Stopped',2691:'Retry',2950:'Right',3049:'Station',3050:'Muted',3051:'ReadyAgain'}
    if source.name=='miss':
        marks={0:'Ready',1202:'Impact',1802:'ImpactAgain',4200:'Rally',6420:'Alive'}
    cursor=0
    evidence=[]
    def capture():
        row=timeline[cursor-1] if cursor else None
        name=marks[cursor]
        observed=agent.read(cursor,row)
        image=agent.frame(name) if agent.graphics else None
        evidence.append(dict(frame=name,tick=cursor,**observed,sha256=image))
        print(cursor,name,observed['values']['Stars'],observed['ui'],observed['audio'],flush=True)
    capture()
    for step in steps:
        stop=cursor+step['ticks']
        a=step.copy()
        while cursor<stop:
            end=min([stop,cursor+120]+[n for n in marks if cursor<n<stop])
            a['ticks']=end-cursor
            agent.change('play_step',**a)
            a['taps']=[]
            require(agent.state['tick']==str(end),'Input accounting drift')
            cursor=end
            if end in marks: capture()
    require(len(timeline)==cursor and len(evidence)==len(marks),'Missing step or view')
    agent.change('play_end')
    require(original==agent.pose(),'Editor changed after play')
    with (agent.dest/'Review.json').open('x') as f:json.dump(evidence,f,indent=2)
    print(f'Passed {agent.calls} RPC requests, {cursor} ticks, {len(marks)} observations and restored edit scene.')

if __name__=='__main__':
    studio,project,source,dest=(Path(p).resolve() for p in sys.argv[1:5])
    require(project.name=='Game.cosmicproject' and json.loads(project.read_text(encoding="utf-8-sig"))['name']=='Starline',
            'Wrong project')
    require(studio.name in ('Cosmic.Studio.dll','Cosmic.Tools.dll'),'Wrong host')
    require(source.name in ('clean','practice','pause','miss'),'Unknown route')
    dest.mkdir()
    client=Agent(studio,project,dest,studio.name=='Cosmic.Studio.dll')
    try: run(client,source)
    finally: client.close()
