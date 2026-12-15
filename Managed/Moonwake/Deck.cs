using Cosmic;
using System.Numerics;
using static System.Numerics.Matrix4x4;

namespace Moonwake;

// Animation is local to visual children. The collection volume stays level
// regardless of which direction the boat leans or how the skipper jumps.
public abstract class DeckPart : Behaviour,IPlayReady
{
    protected Ferry Boat { get; private set; }=null!;
    protected Matrix4x4 Rest { get; private set; }

    public void OnReady(ScriptContext item)
    {
        Boat=item.Shared<Harbor>().Ferry ?? throw new InvalidOperationException("Add a ferry");
        Rest=item.Local;
        Draw(item,true);
    }
    // A restart is a cut to the empty scoreboard. Animating the previous
    // bank through the first frame would leave its lighting in history.
    public override void FixedUpdate(ScriptContext item)=>Draw(item,item.Buttons.Pressed(2));
    protected abstract void Draw(ScriptContext item,bool snap);
}

[Script(7404)]
public sealed class Deck : DeckPart
{
    protected override void Draw(ScriptContext item,bool snap)
    {
        double t=item.Time.Seconds;
        item.Local=CreateRotationZ(Boat.Lean*.085f+.018f*(float)Math.Sin(3.2*t))*
            CreateTranslation(0,.026f*(float)Math.Sin(3.11*t)-.05f*Boat.Flash,0)*Rest;
    }
}

[Script(7405)]
public sealed class Skipper : DeckPart
{
    protected override void Draw(ScriptContext item,bool snap)
    {
        double t=item.Time.Seconds;
        float cheer=MathF.Sin(Boat.Flash*MathF.PI);
        float sway=Boat.Lean*.08f+.032f*(float)Math.Sin(5*t);
        item.Local=CreateRotationY(Boat.Lean*.55f)*CreateRotationZ(-sway)*
            CreateTranslation(0,.16f*cheer,0)*Rest;
    }
}

[Script(7406)]
public sealed class Tally : DeckPart
{
    [Expose(1,Minimum=1,Maximum=6)] public int Number=1;
    private float turn;

    protected override void Draw(ScriptContext item,bool snap)
    {
        int bit=1<<(Number-1);
        float target=(Boat.LitMask&bit)!=0 ? MathF.PI/2 : (Boat.MissMask&bit)!=0 ? -MathF.PI/2 : 0;
        if (!snap && turn==target) return;
        float step=13*(float)item.Time.DeltaSeconds;
        turn=snap ? target : turn+Math.Clamp(target-turn,-step,step);
        item.Local=CreateRotationY(turn)*Rest;
    }
}

[Script(7407)]
public sealed class Crest : DeckPart
{
    [Expose(1,Minimum=1,Maximum=3)] public int Number=1;
    private float turn;

    protected override void Draw(ScriptContext item,bool snap)
    {
        float target=Boat.Cleared>=Number ? MathF.PI : 0;
        if (!snap && turn==target) return;
        float step=12*(float)item.Time.DeltaSeconds;
        turn=snap ? target : turn+Math.Clamp(target-turn,-step,step);
        item.Local=CreateRotationY(turn)*Rest;
    }
}

[Script(7408)]
public sealed class Notice : DeckPart
{
    private float turn;
    protected override void Draw(ScriptContext item,bool snap)
    {
        float target=Boat.Complete ? MathF.PI : Boat.Retry ? -MathF.PI/2 : Boat.Playing ? MathF.PI/2 : 0;
        if (!snap && turn==target) return;
        float step=15*(float)item.Time.DeltaSeconds;
        turn=snap ? target : turn+Math.Clamp(target-turn,-step,step);
        item.Local=CreateRotationX(turn)*Rest;
    }
}

[Script(7409)]
public sealed class Current : Behaviour,IPlayReady
{
    private Matrix4x4 rest;
    public void OnReady(ScriptContext item)=>rest=item.Local;
    public override void FixedUpdate(ScriptContext item)
    {
        double angle=item.ObjectId+item.Time.Seconds*1.83;
        item.Local=rest*CreateTranslation(.115f*(float)Math.Cos(angle),.007f*(float)Math.Sin(angle),0);
    }
}

// A catch lights the canopy over the skipper for one third of a second.
// The stars follow the ferry but have no collision or score of their own.
[Script(7410)]
public sealed class WishingStars : DeckPart
{
    protected override void Draw(ScriptContext item,bool snap)
    {
        float flash=Boat.Flash;
        item.Visible=flash>0;
        if (!item.Visible) return;
        float age=1-flash;
        float size=.36f+.74f*MathF.Sin(age*MathF.PI);
        float y=.61f*age-.22f*age*age;
        item.Local=CreateScale(size)*CreateRotationZ(-.14f*Boat.Lean)*
            CreateTranslation(0,y,0)*Rest;
    }
}
