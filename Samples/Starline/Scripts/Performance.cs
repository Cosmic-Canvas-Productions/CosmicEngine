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

[Script(47001)]
public sealed partial class Transit : AnimatedBehaviour, IPlayReady, IGameUI
{
    internal const int Welcome=0, Boarding=1, Run=2, Held=3, End=4;
    internal const int Length=5760, Countdown=240, Vault=96;
    internal const float LaneWidth=1.65f;
    [Expose(101)] public string IdleClip="Idle";
    [Expose(102)] public string SprintClip="Sprint";
    [Expose(103)] public string WaveClip="Wave";
    [Expose(104)] public string VaultClip="Vault";
    [Expose(105,Minimum=0,Maximum=Crew.Slots)] public int RequiredStars=24;
    [Expose(113,Minimum=0)] public int StationTrack=1;
    [Expose(114,Minimum=0)] public int RunTrack=2;
    [Expose(115,Minimum=0)] public int JumpSound=3;
    [Expose(116,Minimum=0)] public int StepSound=4;
    [Expose(117,Minimum=0)] public int ImpactSound=5;
    [Expose(118,Minimum=0)] public int BellSound=6;
    [Expose(119,Minimum=0)] public int WinSound=7;
    [Expose(120,Minimum=0)] public int LossSound=8;
    private int idle,sprint,wave,vault,gate;
    private int Target=>Math.Min(RequiredStars,crew.Stars.Count);
    private string totalText="",goalText="",goalHint="",missedGoal="";
    private int lastImpact=-1;
    private int sprintPeriod;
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
        if(item.IsRestoring!=loaded) throw new InvalidDataException("Missing runner save data");
        var rig=item.Animation.Character??throw new InvalidDataException("Transit requires an animated character");
        idle=rig.Clip(IdleClip);
        sprint=SprintClip.Length==0 ? idle : rig.Clip(SprintClip);
        wave=WaveClip.Length==0 ? idle : rig.Clip(WaveClip);
        vault=VaultClip.Length==0 ? sprint : rig.Clip(VaultClip);
        sprintPeriod=(int)Math.Clamp(Math.Round(rig.Clips[sprint].DurationSeconds*120),1,int.MaxValue);
        BindFeet(rig);
        crew=item.Shared<Crew>();
        if(crew.Driver!=null) throw new InvalidDataException("This single-runner game already has a Transit controller");
        crew.Driver=this;
        if(!loaded)
        {
            item.Animation.Play(idle);
            Track(item.Sound,StationTrack,true,.63f,4800);
        }
    }

    private static void Track(SoundControl sound,int id,bool loop,float gain,uint fade=0,byte priority=252)
    {
        if(sound.Catalog?.TryFind((ulong)id,out _)==true)
            sound.Play((ulong)id,loop,gain,bus:SoundBus.Music,priority:priority,fadeFrames:fade);
        else if(sound.Available) sound.Stop(fade);
    }

    private static void Effect(SoundControl sound,int id,float gain,float pan=0,byte priority=128)
    {
        if(sound.Catalog?.TryFind((ulong)id,out _)==true)
            sound.OneShot((ulong)id,gain,Math.Clamp(pan,-1,1),priority:priority);
    }

    public void OnReady(ScriptContext item)
    {
        crew.Prepare();
        Publish(item);
    }

    internal void BindCourse()
    {
        totalText=$"/{crew.Stars.Count}";
        goalText=$"/{Target}";
        goalHint=Target==0 ? "Reach the end of the line." : $"Collect at least {Target} of {crew.Stars.Count} stars.";
        missedGoal=$"You need {Target} stars to arrive.";
        if(loaded) RestoreRoute();
        Locate();
    }

    private void Reset(ScriptContext item,bool launch)
    {
        Phase=launch?Boarding:Welcome;
        Count=Age=CourseTick=Finish=LastHit=0;
        Score=Chain=Hits=Stars=Crossed=Lane=Jumps=0;
        air=shift=inputBuffer=stick=0;
        Collected=faults=0;
        gate=0;
        lastImpact=-1;
        from=0;
        Won=false;
        item.Animation.Play(idle);
        if(launch)
        {
            // The first bell takes over the music voice even on a retry
            // from the results screen, where the song has already ended.
            Track(item.Sound,BellSound,false,.5f,96);
        }
        else Track(item.Sound,StationTrack,true,.63f,2400);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var buttons=item.Buttons;
        bool start=buttons.Pressed(1);
        if(buttons.Pressed(6))
        {
            Muted=!Muted;
            if(item.Sound.Available) item.Sound.Master(Muted?0:1,960);
        }
        if(buttons.Pressed(7) && Phase!=Welcome) Reset(item,false);
        else if(buttons.Pressed(5) || (start && Phase is Welcome or End)) Reset(item,true);
        else if(Phase==Held)
        {
            if(start || buttons.Pressed(4))
            {
                Phase=Run;
                item.Animation.Resume();
                if(item.Sound.Available) item.Sound.Resume();
            }
        }
        else if(Phase==Run && buttons.Pressed(4))
        {
            Phase=Held;
            item.Animation.Pause();
            if(item.Sound.Available) item.Sound.Pause();
        }
        else
        {
            Age=(Age+1)%14400;
            switch(Phase)
            {
                case Welcome:
                    if(Age%720==90) item.Animation.TryCrossFade(wave,22,false);
                    if(Age%720==314) item.Animation.TryCrossFade(idle,25);
                    break;
                case Boarding:
                    ++Count;
                    if(Count<Countdown && Count%60==0) Effect(item.Sound,BellSound,.49f);
                    if(Count==Countdown)
                    {
                        Phase=Run;
                        item.Animation.TryCrossFade(sprint,12);
                        Track(item.Sound,RunTrack,true,.69f);
                    }
                    break;
                case Run: Advance(item); break;
                case End:
                    // A finish or a third strike may occur during a vault.
                    // Complete the arc before bringing both feet to rest.
                    if(air>0)
                    {
                        --air;
                        if(air==12) item.Animation.TryCrossFade(sprint,12,true,(ulong)Math.Max(sprintPeriod-12,0));
                        if(air==0)
                        {
                            item.Animation.TryCrossFade(idle,26);
                            Effect(item.Sound,StepSound,.25f,X*.23f);
                        }
                    }
                    else if(Finish<600) ++Finish;
                    if(LastHit>0) --LastHit;
                    if(Finish==117 && Won) item.Animation.TryCrossFade(wave,21,false);
                    if(Finish==342) item.Animation.TryCrossFade(idle,29);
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
            if(air==12) item.Animation.TryCrossFade(sprint,12,true,(ulong)(CourseTick%sprintPeriod));
            if(air==0) Effect(item.Sound,StepSound,.29f,X*.23f);
        }
        if(item.Buttons.Pressed(1)) inputBuffer=12;
        else if(inputBuffer>0) --inputBuffer;
        if(air==0 && inputBuffer>0)
        {
            if(item.Animation.TryCrossFade(vault,8,false))
            {
                inputBuffer=0;
                air=Vault;
                ++Jumps;
                Effect(item.Sound,JumpSound,.38f,X*.23f);
            }
        }
        if(air==0 && CourseTick%30==0) Effect(item.Sound,StepSound,.118f,CourseTick%60==0?-.2f:.2f);

        while(gate<crew.Gates.Count && crew.Gates[gate].Tick==CourseTick)
        {
            var obstacle=crew.Gates[gate++];
            if(Hits<3 && (obstacle.Leap ? Height<obstacle.Position.Y+.735f :
                Abs(X-obstacle.Position.X)<.964f && Height<obstacle.Position.Y+1.6f))
            {
                faults|=obstacle.Bit;
                ++Hits;
                LastHit=62;
                lastImpact=CourseTick;
                Chain=0;
                Effect(item.Sound,ImpactSound,.56f,priority:215);
            }
        }
        while(Crossed<crew.Stars.Count && crew.Stars[Crossed].Tick==CourseTick)
        {
            var star=crew.Stars[Crossed++];
            if(lastImpact!=CourseTick && Abs(X-star.Position.X)<=.672f &&
               star.Position.Y>=Height-.067f && star.Position.Y<=Height+1.398f)
            {
                Collected|=star.Bit;
                Award();
                Effect(item.Sound,star.Sound,.61f,star.Position.X/LaneWidth*.27f,priority:212);
            }
            else Chain=0;
        }
        if(Hits==3 || CourseTick==Length)
        {
            Phase=End;
            Won=Hits<3 && Stars>=Target;
            if(Won) Score+=500*(3-Hits);
            Record=Math.Max(Record,Score);
            Track(item.Sound,Won ? WinSound : LossSound,false,.76f,192,253);
            if(air==0 && !item.Animation.TryCrossFade(idle,26)) item.Animation.Play(idle);
            inputBuffer=0;
            item.TryRequestCheckpoint();
        }
        else if(CourseTick is 1920 or 3840) item.TryRequestCheckpoint();
    }

    private void Locate()
    {
        float coast=Phase==End ? 1-Travel : 0;
        Position=new(X*(1-coast),Height,-CourseTick/30f+(Hits==3?1.52f*coast:0));
    }

    private void Publish(ScriptContext item)
    {
        Locate();
        float forward=Travel;
        float tilt=Sin(PI*PhaseX)*Sign(Lane*LaneWidth-from)*forward;
        float bump=LastHit/62f;
        float heading=PI*forward-.24f*tilt+.14f*(1-forward);
        var bank=M.CreateRotationZ(.116f*tilt+.114f*bump*Sin(LastHit*.42f));
        var visual=Position;
        if(air is 0 or Vault) visual.Y+=FootOffset(item.Animation,bank.M12,bank.M22);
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
           Record is <0 or >19600 || Lane is <-1 or >1 || !(Abs(from)<=LaneWidth) ||
           shift<0 || shift>TickToLane || stick is <-1 or >1 || air is <0 or >Vault ||
           inputBuffer is <0 or >12 || Jumps<0 || Jumps>(CourseTick+Vault-1)/Vault ||
           LastHit is <0 or >62)
            throw new InvalidDataException("Damaged railway save");
        loaded=true;
    }

    private void Award()
    {
        ++Stars;
        Score+=100+Math.Min(Chain,10)*20;
        ++Chain;
    }

    private void RestoreRoute()
    {
        // Replay just the stable decisions against the sorted authored
        // arrivals. A gate and its original star may now be far apart.
        ulong seenStars=0,seenGates=0;
        while(true)
        {
            int obstacle=gate<crew.Gates.Count ? crew.Gates[gate].Tick : int.MaxValue;
            int star=Crossed<crew.Stars.Count ? crew.Stars[Crossed].Tick : int.MaxValue;
            if(Math.Min(star,obstacle)>CourseTick) break;
            if(obstacle<=star)
            {
                var item=crew.Gates[gate++];
                seenGates|=item.Bit;
                if((faults&item.Bit)==0) continue;
                if(++Hits>3 || (Hits==3 && obstacle!=CourseTick))
                    throw new InvalidDataException("Invalid collision");
                lastImpact=obstacle;
                Chain=0;
            }
            else
            {
                var item=crew.Stars[Crossed++];
                seenStars|=item.Bit;
                if((Collected&item.Bit)==0) Chain=0;
                else if(item.Tick==lastImpact) throw new InvalidDataException("Collected during a collision");
                else Award();
            }
        }
        Won=Phase==End && Stars>=Target && Hits<3;
        if(Won) Score+=500*(3-Hits);
        if((Collected&~seenStars)!=0 || (faults&~seenGates)!=0 || (Phase==End)!=(Hits==3 || CourseTick==Length)
              || (Phase==End && (Score>Record || (air!=0 && Finish!=0))))
            throw new InvalidDataException("Inconsistent Starline result");
    }
}
