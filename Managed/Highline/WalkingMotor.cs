using Cosmic;
using System.Numerics;

namespace Highline;

// Integration state belongs to one courier in one play. Every prediction
// reads the last completed world. Only the chosen target is submitted.
internal struct WalkingMotor
{
    internal Vector2 Speed;
    internal float Vertical;
    internal bool Grounded;
    internal Vector3 Platform;
    internal Vector3 Normal;
    internal ulong Support;
    internal bool Jumped;
    private float grace, buffer;

    internal void SupportAt(CapsuleResult hit)
    {
        Grounded=hit.Grounded && Vertical<=0;
        Support=Grounded ? hit.SurfaceId : 0;
        Platform=Grounded ? hit.SurfaceVelocity : Vector3.Zero;
        Normal=Grounded ? hit.Normal : Vector3.Zero;
        if (Grounded || hit.Ceiling && Vertical>0) Vertical=0;
    }

    internal Vector3 Integrate(Vector2 stick,bool pressed,float dt,float speed,float jump)
    {
        // Preserve analogue input and cap diagonals to the same top speed.
        if (stick.LengthSquared()>1) stick=Vector2.Normalize(stick);
        var delta=stick*speed-Speed;
        float reach=dt*(Grounded ? 36 : 17);
        Speed+=delta.LengthSquared()>reach*reach ? Vector2.Normalize(delta)*reach : delta;

        // Both windows are simulation time. Pause, frame rate and replay
        // speed have no impact on the number of chances to launch.
        grace=Grounded ? .085f : MathF.Max(0,grace-dt);
        buffer=pressed ? .103f : MathF.Max(0,buffer-dt);
        Jumped=grace>0 && buffer>0;
        if (Jumped)
        {
            grace=buffer=0;
            // Inherit the lift's vertical motion through the whole jump.
            // Horizontal carry applies only while a foot is on the deck.
            Vertical=jump+Platform.Y;
            Platform.Y=0;
        }
        Vertical=MathF.Max(-19,Vertical-18*dt);
        return new Vector3(Speed.X,Vertical,-Speed.Y)+Platform;
    }
}
