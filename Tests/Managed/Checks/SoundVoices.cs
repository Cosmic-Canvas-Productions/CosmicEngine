using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

// Two attachments on one vehicle. Both levels deliberately reuse the
// same object ID for a different vehicle, including the same two scripts.
[Script(3975321)]
public sealed class VehicleSound : Behaviour
{
    [Expose(31)] public bool Occlusion;
    private static SoundEmitter Wheel(ulong tick) => new(new Vector3(2+tick,0,0),Near:1,Far:24);

    public override void OnStart(ScriptContext item)
    {
        if (item.GameTick!=0) return;
        for (uint bus=0;bus<3;++bus)
        {
            item.Sound.Channel(bus).Play(2,true,bus:(SoundBus)bus);
            item.Sound.Persistent(bus+1).Play(2,true,bus:(SoundBus)bus);
        }
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var tick=item.GameTick;
        var emitter=Wheel(tick);
        Span<SoundListener> seats=stackalloc SoundListener[2];
        seats[0]=new(new Vector3(-4,0,0),Vector3.UnitX);
        seats[1]=new(new Vector3(12,0,0),Vector3.UnitX);
        Check(item.Physics.Available==Occlusion,"The vehicle scene opened the wrong physics configuration");
        var both=Occlusion ? new SoundField(seats,item.Physics) : new SoundField(seats);
        var open=new SoundField(seats[..1]).Sample(emitter);
        var clear=new SoundField(seats[1..]).Sample(emitter);
        var mixed=both.Sample(emitter);
        Check(open.Pan==1 && clear.Pan==-1 && open.Gain>0 &&
              open.Gain<new SoundField(seats[..1]).Sample(Wheel(tick-1)).Gain,"Invalid distance or pan");
        if (Occlusion)
        {
            var blocked=new SoundField(seats[..1],item.Physics).Sample(emitter);
            Check(blocked.Gain==open.Gain*.25f && mixed.Pan<0 && mixed.Gain<clear.Gain && mixed.Gain>blocked.Gain,
                  "Invalid occlusion");
            Check(new SoundField(seats[..1],item.Physics).Sample(emitter with { Occluders=0 })==open,
                  "Opting out of occlusion changed projection");
        }
        else Check(mixed.Gain>=Math.Min(open.Gain,clear.Gain) && mixed.Gain<=Math.Max(open.Gain,clear.Gain),
                   "Listener weights changed total energy");
        for (uint bus=0;bus<3;++bus)
        {
            var local=item.Sound.Channel(bus);
            var shared=item.Sound.Persistent(bus+1);
            bool playing=local.TryPosition(out var current);
            bool continuous=shared.TryPosition(out var travel);
            if (tick<=3)
            {
                Check(playing && current.Sound==2 && current.Frame==400*(tick-1) && !current.Paused &&
                      continuous && travel==current,"Default channel, subchannel or persistent cursor collided");
                local.AdjustAt(both,emitter,.75f);
            }
            else if (tick==4)
            {
                Check(!playing && continuous && travel.Frame==1200 && travel.Sound==2,
                      "New level inherited a colliding voice or lost an explicit game channel");
                local.PlayAt(ulong.MaxValue,both,emitter,true,bus:(SoundBus)bus);
                shared.Play(ulong.MaxValue,true,bus:(SoundBus)bus);
            }
            else if (tick==5)
            {
                Check(playing && continuous && current.Sound==ulong.MaxValue && current==travel &&
                      current.Frame==400,"Replacement lost its channel");
                local.Stop(0);
                shared.Stop(0);
            }
            else Check(!playing && !continuous,"Stopped voice survived");
        }
        if (tick==2) item.Sound.OneShotAt(ulong.MaxValue,both,emitter,.3f);
        if (tick==3) Check(item.Levels.TryEnter(1),"Vehicle travel request");
    }
}

[Script(3975322)]
public sealed class VehicleHorn : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        if (item.GameTick==0) item.Sound.Play(ulong.MaxValue,true,bus:SoundBus.Interface);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        bool horn=item.Sound.TryPosition(out var position);
        switch (item.GameTick)
        {
            case 1:
                Check(horn && position.Sound==ulong.MaxValue,"Second attachment stole the engine channel");
                item.Sound.Pause();
                break;
            case 2:
                Check(horn && position.Paused && position.Frame==0,"Horn did not pause independently");
                item.Sound.Resume();
                break;
            case 3:
                Check(horn && !position.Paused && position.Frame==400,"Horn did not resume independently");
                break;
            default:
                Check(!horn,"Second attachment crossed into a different vehicle");
                break;
        }
    }
}

[Script(3975323,PoolSize=1)]
public sealed class PooledEngine : Behaviour,ISpawnListener
{
    public void OnSpawn(ScriptContext item)
    {
        Check(!item.Sound.TryPosition(out _) && !item.Sound.Channel(1).TryPosition(out _),
              "A previous pool occupant still controls the sound");
        item.Sound.Play(2,true,bus:SoundBus.Music);
        item.Sound.Channel(1).Play(2,true);
    }
    public void OnDespawn(ScriptContext item)
    {
        Check(item.Sound.TryPosition(out _),"Missing engine on despawn");
        // Even a final control submitted during the callback belongs to this occupant.
        item.Sound.Channel(1).Play(ulong.MaxValue,true,bus:SoundBus.Interface);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Spawns.AgeTicks==1) Check(item.Spawns.TryRetire(item.Spawns.Current),"Pool retire failed");
    }
}

[Script(3975324)]
public sealed class Garage : Behaviour,IPlayReady
{
    [Expose(1)] public ObjectReference Template;
    public void OnReady(ScriptContext item)
    {
        item.Sound.Persistent(1).Play(2,true);
        Issue(item);
    }
    private void Issue(ScriptContext item) =>
        Check(item.Spawns.TrySpawn(Template,Vector3.Zero,Quaternion.Identity,out _),"Pool spawn failed");

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick%4==0) Issue(item);
    }
}

internal static partial class SoundChecks
{
    private static void Occupants(string dir)
    {
        using var game=Open(Path.Combine(dir,"Empty.json"),Path.Combine(dir,"Game.caudio"));
        game.CreateBatch(game.State.Revision,[
            new("Garage",Scripts:[3975324],Fields:[ScriptField.Draft(3975324,1,1)]),
            new("Engine",Scripts:[3975323])
        ]);
        game.Play(game.State.Revision);
        for (int tick=1;tick<=24;++tick)
        {
            game.Advance(game.State.Revision,1);
            var report=game.ReadSound(game.State.Revision);
            Check(report.Last.Active==(tick%4 is 1 or 2 ? 3 : 1) && report.Ignored==0,
                  "Pool retirement leaked a voice or stopped the shared channel");
        }
        game.Stop(game.State.Revision);
    }

    private static void Vehicles(string dir)
    {
        var field=new SoundField([new SoundListener(Matrix4x4.Identity),new SoundListener(Vector3.Zero,-Vector3.UnitX)]);
        Check(field.Sample(new SoundEmitter(Vector3.UnitX))==new SoundLevel(1,0) &&
              field.Sample(new SoundEmitter(Vector3.Zero))==new SoundLevel(1,0) &&
              field.Sample(new SoundEmitter(100*Vector3.UnitX))==default,"Listener energy normalization");
        Reject(()=>new SoundField([]));
        Reject(()=>default(SoundField).Sample(new SoundEmitter(Vector3.Zero)));
        Reject(()=>new SoundField([new SoundListener(Matrix4x4.Identity)],default(PhysicsContext)));
        Reject(()=>new SoundField([default(SoundListener)]).Sample(new SoundEmitter(Vector3.Zero)));
        Reject(()=>new SoundField([new SoundListener(Matrix4x4.Identity)]).Sample(new SoundEmitter(Vector3.Zero,Near:0)));

        Vehicles(dir,false);
        // The build also supports a headless, audio-only game kit.
        if (File.Exists(Path.Combine(AppContext.BaseDirectory,"CosmicPhysics.dll"))) Vehicles(dir,true);
    }

    private static void Vehicles(string dir,bool occlusion)
    {
        var root=Directory.CreateDirectory(Path.Combine(dir,occlusion ? "VehiclePhysics" : "Vehicles")).FullName;
        var folder=Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName;
        var home=Path.Combine(root,"Game.scene.json");
        var target=Path.Combine(folder,"1.scene.json");
        foreach (var scene in new[]{home,target})
        {
            using var edit=Open(Path.Combine(dir,"Empty.json"));
            edit.CreateBatch(edit.State.Revision,[
                new(scene==home ? "Delivery van" : "Fire engine",Camera:new(1.05f),Scripts:[3975321,3975322],
                    Fields:[new ScriptField(3975321,31,occlusion)]),
                new("Barrier") { Body=occlusion ? BodyDefinition.Static(Collider.Box(new(.5f,1,1))) : null }
            ]);
            edit.SaveNew(edit.State.Revision,scene);
        }
        File.WriteAllText(Path.Combine(root,"Game.levels.json"),"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"Depot"}]}
            """);
        using var game=Open(home,Path.Combine(dir,"Game.caudio"),4);
        game.Play(game.State.Revision);
        var states=new SaveSnapshot[7];
        for (int tick=0;tick<states.Length;++tick)
        {
            if (tick!=0) game.Advance(game.State.Revision,1);
            Check(game.State.LevelId==(tick<3 ? 0u : 1u),"Incorrect vehicle destination");
            Check(game.ReadSound(game.State.Revision).Ignored==0,"Vehicle address was unavailable");
            states[tick]=game.CaptureState(game.State.Revision);
        }
        Check(game.ScriptAllocatedBytes==0,"Spatial control allocated during a tick");
        game.Stop(game.State.Revision);
        for (int restored=0;restored<states.Length;++restored)
        {
            game.Play(game.State.Revision,states[restored]);
            for (int tick=restored;tick<states.Length;++tick)
            {
                if (tick!=restored) game.Advance(game.State.Revision,1);
                Equal(states[tick],game.CaptureState(game.State.Revision));
            }
            game.Stop(game.State.Revision);
        }
        Console.WriteLine($"Vehicle loops passed two listeners, {(occlusion ? "solid occlusion" : "free field")}, all buses and seven travel restarts");
    }
}
