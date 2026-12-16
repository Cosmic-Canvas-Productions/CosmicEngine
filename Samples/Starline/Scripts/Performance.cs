using Cosmic;
using System.Numerics;
using static System.MathF;
using M=System.Numerics.Matrix4x4;

[assembly: GameAction(1,"Launch","Key.Space","Key.Enter","Key.Up","Key.W","Pad.South")]
[assembly: GameAction(2,"Port","Key.A","Key.Left","Pad.Left","Pad.LeftShoulder")]
[assembly: GameAction(3,"Starboard","Key.D","Key.Right","Pad.Right","Pad.RightShoulder")]
[assembly: GameAction(4,"Hold","Key.P","Pad.Start")]
[assembly: GameAction(5,"Retry","Key.R","Pad.North")]
[assembly: GameAction(6,"Sound","Key.M","Pad.West")]
[assembly: GameAction(7,"Station","Key.H","Pad.East")]
[assembly: SaveOnExit(0)]
[assembly: SaveOnCheckpoint(0)]

namespace Starline;

internal sealed class Crew
{
    internal Transit? Driver;
    internal ulong Stars;
    internal int Camera,Departures;
}

[Script(47001)]
public sealed partial class Transit : AnimatedBehaviour, IPlayReady, IGameUI
{
    internal const int Welcome=0, Boarding=1, Run=2, Held=3, End=4;
    internal const int Length=5760, Countdown=240, Vault=96;
    private const float LaneWidth=1.65f;
    private const int Target=24;
    [Observe(1)] public int Phase;
    [Observe(2)] public int CourseTick;
    [Observe(3)] public int Stars;
    [Observe(4)] public int Hits;
    [Observe(5)] public int Score;
    [Observe(6)] public int Chain;
    [Observe(7)] public int Record;
    [Observe(8)] public int Lane;
    [Observe(9)] public bool Won;
    [Observe(10)] public bool Muted;
    [Observe(11)] public Vector3 Position;
    [Observe(12)] public int Jumps;
    [Observe(13)] public int Crossed;

    private Crew crew=null!;
    internal int Age,Count,Finish;
    internal ulong Collected;
    private ulong faults;
    private int stick,shift,air,inputBuffer;
    private float from;
    internal int LastHit;
    private bool loaded;
    private int TickToLane=>Math.Max(1,(int)Ceiling(20*Abs(Lane*LaneWidth-from)));
    private float PhaseX=>Math.Clamp((float)shift/TickToLane,0,1);
    private float X=>float.Lerp(from,LaneWidth*Lane,Ease(PhaseX));
    internal static float Ease(float t)=>t*t*(3-2*t);
    internal float Travel=>Phase==Welcome?0:Phase==Boarding?Ease((float)Count/Countdown):
        Phase==End?1-Ease(Min(Finish/136f,1)):1;
    internal float Clock=>Tau*Age/2880f;
    private float Height
    {
        get
        {
            if (air==0) return 0;
            float t=1-(float)air/Vault;
            return 5.24f*t*(1-t);
        }
    }

    public override void OnStart(ScriptContext item)
    {
        if(item.Animation.Character is not {Clips.Count:5} || !item.Sound.Available ||
           item.Sound.Catalog?.Clips.Count!=16 || item.IsRestoring!=loaded)
            throw new InvalidDataException("Open Starline with its character, course and sound bank");
        crew=item.Shared<Crew>();
        if(crew.Driver!=null || item.ObjectId!=1 || Route.Cues.Length!=36)
            throw new InvalidDataException("Expected Mica first and exactly 36 stars");
        crew.Driver=this;
        if(!loaded)
        {
            item.Animation.Play(0);
            item.Sound.Play(1,true,.63f,bus:SoundBus.Music,priority:252,fadeFrames:4800);
        }
    }

    public void OnReady(ScriptContext item)
    {
        if(crew.Stars!=(1ul<<36)-1 || crew.Camera!=1 || crew.Departures!=1)
            throw new InvalidDataException("Incomplete route, opening clock or camera");
        Publish(item);
    }

    private void Reset(ScriptContext item,bool launch)
    {
        Phase=launch?Boarding:Welcome;
        Count=Age=CourseTick=Finish=LastHit=0;
        Score=Chain=Hits=Stars=Crossed=Lane=Jumps=0;
        air=shift=inputBuffer=stick=0;
        Collected=faults=0;
        from=0;
        Won=false;
        item.Animation.Play(0);
        if(launch)
        {
            // The first bell takes over the music voice even on a retry
            // from the results screen, where the song has already ended.
            item.Sound.Play(6,false,.5f,bus:SoundBus.Music,priority:252,fadeFrames:96);
        }
        else item.Sound.Play(1,true,.63f,bus:SoundBus.Music,priority:252,fadeFrames:2400);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var buttons=item.Buttons;
        bool start=buttons.Pressed(1);
        if(buttons.Pressed(6))
        {
            Muted=!Muted;
            item.Sound.Master(Muted?0:1,960);
        }
        if(buttons.Pressed(7) && Phase!=Welcome) Reset(item,false);
        else if(buttons.Pressed(5) || (start && Phase is Welcome or End)) Reset(item,true);
        else if(Phase==Held)
        {
            if(start || buttons.Pressed(4))
            {
                Phase=Run;
                item.Animation.Resume();
                item.Sound.Resume();
            }
        }
        else if(Phase==Run && buttons.Pressed(4))
        {
            Phase=Held;
            item.Animation.Pause();
            item.Sound.Pause();
        }
        else
        {
            Age=(Age+1)%14400;
            switch(Phase)
            {
                case Welcome:
                    if(Age%720==90) item.Animation.TryCrossFade(2,22,false);
                    if(Age%720==314) item.Animation.TryCrossFade(0,25);
                    break;
                case Boarding:
                    ++Count;
                    if(Count<Countdown && Count%60==0) item.Sound.OneShot(6,.49f);
                    if(Count==Countdown)
                    {
                        Phase=Run;
                        item.Animation.TryCrossFade(3,12);
                        item.Sound.Play(2,true,.69f,bus:SoundBus.Music,priority:252);
                    }
                    break;
                case Run: Advance(item); break;
                case End:
                    // A finish or a third strike may occur during a vault.
                    // Complete the arc before bringing both feet to rest.
                    if(air>0)
                    {
                        --air;
                        if(air==12) item.Animation.TryCrossFade(3,12,true,48);
                        if(air==0)
                        {
                            item.Animation.TryCrossFade(0,26);
                            item.Sound.OneShot(4,.25f,X*.23f);
                        }
                    }
                    else if(Finish<600) ++Finish;
                    if(LastHit>0) --LastHit;
                    if(Finish==117 && Won) item.Animation.TryCrossFade(2,21,false);
                    if(Finish==342) item.Animation.TryCrossFade(0,29);
                    break;
            }
        }
        Publish(item);
    }

    private void Advance(ScriptContext item)
    {
        ++CourseTick;
        float axis=item.Move.X;
        int direction=axis>.62f?1:axis<-.62f?-1:Abs(axis)<.31f?0:stick;
        int step=(item.Buttons.Pressed(3)?1:0)-(item.Buttons.Pressed(2)?1:0);
        if(step==0 && direction!=stick) step=direction;
        stick=direction;
        int next=Math.Clamp(Lane+step,-1,1);
        if(next!=Lane)
        {
            from=X;
            Lane=next;
            shift=0;
        }
        if(shift<TickToLane) ++shift;
        if(LastHit>0) --LastHit;
        if(air>0)
        {
            --air;
            if(air==12) item.Animation.TryCrossFade(3,12,true,(ulong)(CourseTick%60));
            if(air==0) item.Sound.OneShot(4,.29f,X*.23f);
        }
        if(item.Buttons.Pressed(1)) inputBuffer=12;
        else if(inputBuffer>0) --inputBuffer;
        if(air==0 && inputBuffer>0)
        {
            if(item.Animation.TryCrossFade(4,8,false))
            {
                inputBuffer=0;
                air=Vault;
                ++Jumps;
                item.Sound.OneShot(3,.38f,X*.23f);
            }
        }
        if(air==0 && CourseTick%30==0) item.Sound.OneShot(4,.118f,CourseTick%60==0?-.2f:.2f);

        if(Crossed<Route.Cues.Length && Route.Cues[Crossed].Tick==CourseTick)
        {
            var cue=Route.Cues[Crossed];
            ulong bit=1ul<<Crossed;
            bool high=Height>.735f;
            bool struck=cue.Barrier==2?!high:cue.Barrier!=3 && Abs(X-cue.Barrier*LaneWidth)<.964f;
            if(struck)
            {
                faults|=bit;
                ++Hits;
                LastHit=62;
                Chain=0;
                item.Sound.OneShot(5,.56f,priority:215);
            }
            else if(Abs(X-cue.Lane*LaneWidth)<=.672f && (cue.Barrier==2 || Height<1.097f))
            {
                Collected|=bit;
                ++Stars;
                Score+=100+Math.Min(Chain,10)*20;
                ++Chain;
                item.Sound.OneShot((ulong)(10+cue.Note),.61f,cue.Lane*.27f,priority:212);
            }
            else Chain=0;
            ++Crossed;
        }
        if(Hits==3 || CourseTick==Length)
        {
            Phase=End;
            Won=Hits<3 && Stars>=Target;
            if(Won) Score+=500*(3-Hits);
            Record=Math.Max(Record,Score);
            item.Sound.Play(Won?7ul:8ul,false,.76f,bus:SoundBus.Music,priority:253,fadeFrames:192);
            if(air==0 && !item.Animation.TryCrossFade(0,26)) item.Animation.Play(0);
            inputBuffer=0;
            item.TryRequestCheckpoint();
        }
        else if(CourseTick is 1920 or 3840) item.TryRequestCheckpoint();
    }

    private void Publish(ScriptContext item)
    {
        float forward=Travel;
        float coast=Phase==End?1-forward:0;
        float tilt=Sin(PI*PhaseX)*Sign(Lane*LaneWidth-from)*forward;
        float bump=LastHit/62f;
        Position=new(X*(1-coast),Height,-CourseTick/30f+(Hits==3?1.52f*coast:0));
        float heading=PI*forward-.24f*tilt+.14f*(1-forward);
        var bank=M.CreateRotationZ(.116f*tilt+.114f*bump*Sin(LastHit*.42f));
        var visual=Position;
        if(air is 0 or Vault) visual.Y+=Footing.Offset(item.Animation.Current,bank.M12,bank.M22);
        item.Local=bank*M.CreateRotationY(heading)*M.CreateTranslation(visual);
    }

    protected override void WriteState(StateWriter w)
    {
        w.Write(Phase); w.Write(CourseTick); w.Write(Age); w.Write(Count); w.Write(Finish);
        w.Write(Collected); w.Write(faults); w.Write(Record); w.Write(Muted);
        w.Write(Lane); w.Write(from); w.Write(shift); w.Write(stick); w.Write(air);
        w.Write(inputBuffer); w.Write(Jumps); w.Write(LastHit);
    }

    protected override void ReadState(ref StateReader r,uint version,ulong savedTick)
    {
        if(version!=1) throw new InvalidDataException("Incompatible Starline route");
        Phase=r.ReadInt32(); CourseTick=r.ReadInt32(); Age=r.ReadInt32(); Count=r.ReadInt32(); Finish=r.ReadInt32();
        Collected=r.ReadUInt64(); faults=r.ReadUInt64(); Record=r.ReadInt32(); Muted=r.ReadBoolean();
        Lane=r.ReadInt32(); from=r.ReadSingle(); shift=r.ReadInt32(); stick=r.ReadInt32(); air=r.ReadInt32();
        inputBuffer=r.ReadInt32(); Jumps=r.ReadInt32(); LastHit=r.ReadInt32();
        if(Phase is <Welcome or >End || CourseTick is <0 or >Length || (ulong)CourseTick>savedTick ||
           Age is <0 or >=14400 || Count is <0 or >Countdown || Finish is <0 or >600 ||
           (Phase==Welcome && Count!=0) || (Phase<Run && (CourseTick!=0 || Count==Countdown)) ||
           (Phase>=Run && Count!=Countdown) || (Phase!=End && Finish!=0) ||
           Record is <0 or >11200 || Lane is <-1 or >1 || !(Abs(from)<=LaneWidth) ||
           shift<0 || shift>TickToLane || stick is <-1 or >1 || air is <0 or >Vault ||
           inputBuffer is <0 or >12 || Jumps<0 || Jumps>(CourseTick+Vault-1)/Vault ||
           LastHit is <0 or >62 || (Collected&faults)!=0)
            throw new InvalidDataException("Damaged railway save");
        foreach(var cue in Route.Cues)
        {
            if(cue.Tick>CourseTick) break;
            ulong bit=1ul<<Crossed++;
            if((faults&bit)!=0)
            {
                if(cue.Barrier==3 || ++Hits>3 || (Hits==3 && cue.Tick!=CourseTick))
                    throw new InvalidDataException("Invalid collision");
                Chain=0;
            }
            else if((Collected&bit)!=0)
            {
                ++Stars;
                Score+=100+Math.Min(Chain,10)*20;
                ++Chain;
            }
            else Chain=0;
        }
        Won=Phase==End && Stars>=Target && Hits<3;
        if(Won) Score+=500*(3-Hits);
        if(((Collected|faults)>>Crossed)!=0 || (Phase==End)!=(Hits==3 || CourseTick==Length)
              || (Phase==End && (Score>Record || (air!=0 && Finish!=0))))
            throw new InvalidDataException("Inconsistent Starline result");
        loaded=true;
    }
}
