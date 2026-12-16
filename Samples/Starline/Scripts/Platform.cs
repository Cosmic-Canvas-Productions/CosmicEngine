using Cosmic;
using System.Numerics;
using static System.MathF;
using M=System.Numerics.Matrix4x4;

namespace Starline;

[Script(47002)]
public sealed class Platform : Behaviour,IPlayReady
{
    [Expose(1,Minimum=1,Maximum=6)] public int Part=1;
    [Expose(2,Minimum=0,Maximum=35)] public int Slot;
    private Crew crew=null!;
    private Transit train=null!;
    private M authored;
    private bool visible;

    public override void OnStart(ScriptContext item)
    {
        authored=item.Local;
        visible=item.Visible;
        crew=item.Shared<Crew>();
        switch(Part)
        {
            case 1: ++crew.Camera; break;
            case 2: ++crew.Departures; break;
            case 3: break;
            case 4:
                ulong bit=1ul<<Slot;
                if((uint)Slot>=36 || (crew.Stars&bit)!=0)
                    throw new InvalidDataException("A pilot star is missing or duplicated");
                var cue=Route.Cues[Slot];
                var home=new Vector3(cue.Lane*1.65f,cue.Barrier==2?2.133f:1.03f,-cue.Tick/30f);
                if(Vector3.DistanceSquared(home,authored.Translation)>.0001f)
                    throw new InvalidDataException("A pilot star is off the timed course");
                crew.Stars|=bit;
                break;
            case 5: break;
            case 6 when (uint)Slot<6: break;
            default: throw new InvalidDataException("Unknown railway role");
        }
    }

    public void OnReady(ScriptContext item)
    {
        train=crew.Driver??throw new InvalidDataException("Mica is missing");
        FixedUpdate(item);
    }

    private void Visible(ScriptContext item,bool now)
    {
        if(visible!=now) item.Visible=visible=now;
    }

    private M Camera()
    {
        float a=train.Clock,travel=train.Travel;
        var pos=train.Position;
        float hit=train.LastHit/62f;
        Vector3 home=new(1.73f+.23f*Sin(a*3),1.56f+.053f*Sin(a*4),3.74f+.154f*Sin(a*2));
        Vector3 platform=new(-1.02f,1.052f,.08f);
        Vector3 follow=new(pos.X*.45f+hit*.082f*Sin(train.LastHit*.71f),
                           3.9f+pos.Y*.264f+hit*.046f*Cos(train.LastHit),5.33f);
        Vector3 track=new(pos.X*.4f,.74f+pos.Y*.215f,-2.4f);
        var basePoint=new Vector3(0,0,pos.Z);
        var eye=basePoint+Vector3.Lerp(home,follow,travel);
        var target=basePoint+Vector3.Lerp(platform,track,travel);
        return M.CreateWorld(eye,target-eye,Vector3.UnitY);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var p=train.Position;
        float a=train.Clock;
        switch(Part)
        {
            case 1:
                item.Local=Camera();
                break;
            case 2:
                float t=Transit.Ease(Min(train.Count/143f,1));
                Visible(item,t<1);
                item.Local=M.CreateRotationZ(t*.68f)*authored*M.CreateTranslation(0,5*t,0);
                break;
            case 3:
                item.Local=authored*M.CreateTranslation(p.X*.719f,p.Y*.31f,p.Z);
                break;
            case 4:
                int remaining=Route.Cues[Slot].Tick-train.CourseTick;
                bool taken=(train.Collected&(1ul<<Slot))!=0;
                bool inView=remaining is >-96 and <1240;
                if(!inView)
                {
                    if(visible) item.Local=authored;
                    Visible(item,false);
                    break;
                }
                float t1=taken?Min(1,-remaining/41f):0;
                Visible(item,t1<1);
                if(t1>=1)
                {
                    item.Local=authored;
                    break;
                }
                float phase=a*12+Slot*1.231f;
                float appear=Transit.Ease(Math.Clamp((1240-remaining)/90f,0f,1f));
                item.Local=M.CreateScale(Max(.026f,appear)*(1-.94f*Transit.Ease(t1)))
                         *M.CreateRotationZ(.461f*Sin(phase)+4*t1)
                         *M.CreateRotationY(.434f*Cos(phase*.5f))
                         *M.CreateTranslation(0,.104f*Sin(phase*2)+1.55f*t1,0)*authored;
                break;
            case 5:
                float bob=a*2+Slot*2.013f;
                item.Local=M.CreateRotationZ(.059f*Sin(bob))*authored
                           *M.CreateTranslation(1.77f*Cos(bob*.5f),.659f*Sin(bob),2.86f*Sin(bob*.5f));
                break;
            case 6:
                int index=Slot;
                while(index<Route.Cues.Length && Route.Cues[index].Tick<train.CourseTick-130) index+=6;
                if(index>=Route.Cues.Length)
                {
                    item.Local=M.CreateTranslation(Slot,-16,-200);
                    break;
                }
                var front=Route.Cues[index];
                item.Local=M.CreateTranslation(1.65f*front.Lane-.273f,
                    (front.Barrier==2?2.133f:1.03f)+.319f,-front.Tick/30f+.815f);
                break;
        }
    }
}
