using Cosmic;
using Cosmic.UI;
using System;
using System.Numerics;

// Per-level state only. The camera, pickup sculptures and runner share one instance.
public sealed class Voyage
{
    public readonly Vector3[] Route=new Vector3[6];
    public int Markers,Passed,Score,Hits,Elapsed,LastChange=-500,Best;
    public bool Running,Finished;
    public Vector3 Position;
    public float Speed;
}

[Script(26841)]
public sealed class Skipper : Behaviour, IPlayReady, IAfterPhysics
{
    [Expose(1, Minimum=3, Maximum=6)] public float Cruise=4;
    [Expose(2, Minimum=0, Maximum=3)] public float Boost=1.5f;
    [Observe(10)] public int Bells;
    [Observe(11)] public bool Arrived;
    [Observe(12)] public Vector3 Position;
    [Observe(13)] public int TimeTicks;

    private Voyage course=null!;
    private BodyHandle marble;
    private Vector3 origin;
    private bool restart;

    public override void OnStart(ScriptContext item)
    {
        course=item.Shared<Voyage>();
        course.Position=Position=origin=item.World.Translation;
    }

    public void OnReady(ScriptContext item)
    {
        if (!item.Physics.TryGetBody(item.ObjectId,out marble))
            throw new InvalidOperationException("Skipper needs an authored dynamic sphere.");
        if (course.Markers!=course.Route.Length)
            throw new InvalidOperationException("Place six Bell components down the causeway.");
        Array.Sort(course.Route,(a,b)=>b.Z.CompareTo(a.Z));
        for (int i=0;i<course.Route.Length;i++)
            if (course.Route[i].Z>=(i==0 ? origin.Z : course.Route[i-1].Z))
                throw new InvalidOperationException("Each bell needs its own crossing along negative Z.");
        item.Log("Bellwater is ready. Press Space to start.");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var world=item.Physics;
        if (restart)
        {
            world.Resume(marble,origin,Quaternion.Identity);
            restart=false;
        }
        else if (item.Buttons.Pressed(1) && !course.Running)
        {
            restart=course.Finished;
            course.Finished=Arrived=false;
            course.Running=true;
            course.Score=course.Passed=course.Hits=course.Elapsed=Bells=TimeTicks=0;
            course.LastChange=-500;
            item.Sound.OneShot(1,.48f);
            if (restart)
            {
                world.Suspend(marble,origin,Quaternion.Identity);
                return;
            }
        }
        var state=world.Pose(marble);
        float lane=course.Running ? 1.48f*item.Move.X : 0;
        float speed=course.Running ? Cruise+(item.Buttons.Down(1) ? Boost : 0) : 0;
        float steering=Math.Clamp((lane-state.Position.X)*10,-6,6);
        course.Speed=speed;
        world.SetLinearVelocity(marble,new Vector3(steering,state.LinearVelocity.Y,-speed));
        world.SetAngularVelocity(marble,new Vector3(-2*speed,0,-2*steering));
    }

    public void AfterPhysics(ScriptContext item)
    {
        Position=course.Position=item.Physics.Pose(marble).Position;
        if (!course.Running || restart) return;
        TimeTicks=++course.Elapsed;
        int i=course.Passed;
        if (i<course.Route.Length && Position.Z<=course.Route[i].Z)
        {
            if (MathF.Abs(Position.X-course.Route[i].X)<.70f)
            {
                Bells=++course.Score;
                course.Hits|=1<<i;
                item.Sound.OneShot((ulong)(2+i),.64f);
            }
            else item.Sound.OneShot(8,.35f);
            course.Passed++;
            course.LastChange=TimeTicks;
        }
        if (Position.Z<=course.Route[^1].Z-2)
        {
            course.Running=false;
            course.Finished=Arrived=true;
            if (Bells==6 && (course.Best==0 || TimeTicks<course.Best)) course.Best=TimeTicks;
            item.Sound.OneShot(Bells==6 ? 9UL : 1UL,.65f);
            item.Log($"Crossing complete in {TimeTicks} ticks with {Bells} bells.");
        }
    }
}

[Script(26842)]
public sealed class Bell : Behaviour
{
    private Voyage course=null!;
    private Vector3 position;
    private Matrix4x4 shape;
    public override void OnStart(ScriptContext item)
    {
        course=item.Shared<Voyage>();
        if (course.Markers>=course.Route.Length) throw new InvalidOperationException("Too many bells.");
        position=item.World.Translation;
        shape=item.Local;
        shape.Translation=Vector3.Zero;
        course.Route[course.Markers++]=position;
    }
    public override void FixedUpdate(ScriptContext item)
    {
        item.Visible=course.Position.Z>position.Z;
        if (!item.Visible) return;
        float t=(float)(item.Time.Tick%1440)*(MathF.Tau/1440);
        item.Local=shape*Matrix4x4.CreateRotationY(3*t+.2f*position.Z);
        item.Local.Translation=position+new Vector3(0,.09f*MathF.Sin(7*t+position.Z),0);
    }
}

public sealed partial class Screen_Voyage
{
    private Voyage course=null!;
    private Vector3 eye;
    private int state=-1;
    private static readonly UiColor Pearl=new(0xF9F4DDFF),Gold=new(0xFFCA63FF),Mint=new(0x78F5CFFF);
    partial void Start(ScriptContext item,GameSurface surface)
    {
        surface.InputMode=UiInputMode.Shared;
        course=item.Shared<Voyage>();
        eye=item.Local.Translation;
    }
    partial void Update(ScriptContext item,GameSurface surface)
    {
        item.Local.Translation=eye+new Vector3(course.Position.X*.12f,0,course.Position.Z);
        int next=course.Finished ? 2 : course.Running ? 1 : 0;
        if (state==next) return;
        state=next;
        surface.Bind("launch",next switch {1=>"Hold to boost",2=>"Race again",_=>"Start crossing"});
        surface.Bind("help",next switch {
            1=>"Hold A or D for the outer lanes. Release for the middle.",
            2=>course.Score==6 ? "All six bells are ringing. Can you beat your time?" : "Try again to complete the melody.",
            _=>"Collect six bells. Press Space or select Start crossing."
        });
    }
    partial void Overlay(GameUI ui)
    {
        ui.Counter(new(1124,40,44,40),course.Score,30,Gold);
        for (int i=0;i<6;i++)
        {
            bool heard=(course.Hits&(1<<i))!=0;
            var fill=heard ? Mint : i<course.Passed ? new UiColor(0xDF8372FF) : new UiColor(0x506B72FF);
            ui.Panel(new(526+42*i,53,18,18),fill,9);
            if (i==course.Passed) ui.Arc(new(521+42*i,48,28,28),1,2,Gold);
        }
        if (course.Running && course.Passed>0 && course.Elapsed-course.LastChange<70)
        {
            bool heard=(course.Hits&(1<<(course.Passed-1)))!=0;
            ui.Panel(new(552,138,176,43),new UiColor(0x102733E8),18);
            ui.Label(new(552,138,176,43),heard ? "+1   In tune" : "Missed",20,heard ? Mint : Pearl,UiFont.Medium,UiAlign.Center);
        }
        if (!course.Finished) return;
        ui.Panel(new(423,184,434,226),new UiColor(0x0C2635F7),20,1,new UiColor(0xBDE9D948));
        ui.Label(new(447,208,386,56),course.Score==6 ? "Perfect crossing" : "On the far shore",34,Pearl,UiFont.Bold,UiAlign.Center);
        ui.Label(new(447,267,386,30),"TIME    /    SECONDS",14,Mint,UiFont.Bold,UiAlign.Center);
        Clock(ui,course.Elapsed,307,40,Gold);
        if (course.Best>0)
        {
            ui.Label(new(529,359,78,28),"BEST",15,Pearl,UiFont.Bold);
            Clock(ui,course.Best,355,20,Pearl);
        }
    }
    private static void Clock(GameUI ui,int ticks,float y,float size,UiColor ink)
    {
        int value=ticks*100/120;
        Span<char> digits=stackalloc char[5];
        digits[0]=(char)('0'+value/1000%10);
        digits[1]=(char)('0'+value/100%10);
        digits[2]='.';
        digits[3]=(char)('0'+value/10%10);
        digits[4]=(char)('0'+value%10);
        ui.Counter(new(544,y,192,size+14),digits,size,ink,UiAlign.Center);
    }
}
