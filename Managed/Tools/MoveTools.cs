using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record MoveRequest(float[] Position,float[] Velocity,float Radius,float HalfCylinderLength,
    string Ignore="0",uint Mask=255,float SlopeDegrees=46,float StepUp=.30f,float SnapDown=.26f);

internal sealed record MoveReading(float[] Position,string Support,string Surface,bool Ceiling,
    float[] Point,float[] Normal,float[] SurfaceVelocity);
internal sealed record MovePage(Snapshot State,MoveReading[] Results);
internal sealed record TraceStep(int Step,MoveReading Result);
internal sealed record TracePage(Snapshot State,int Steps,int PeakStep,int LandingStep,TraceStep[] Samples);

internal sealed partial class SceneTools
{
    private static CapsuleMove ReadMove(MoveRequest? move)
    {
        var m=move ?? throw new McpException("Each move requires a position and velocity");
        return new CapsuleMove(QueryVector(m.Position),QueryVector(m.Velocity),m.Radius,m.HalfCylinderLength,
            Id(m.Ignore),m.Mask,m.SlopeDegrees,m.StepUp,m.SnapDown);
    }

    private static MoveReading ReadMoveResult(in CapsuleResult proposed)
    {
        string support=proposed.Support switch
        {
            SurfaceSupport.None=>"none",
            SurfaceSupport.Floor=>"floor",
            SurfaceSupport.Steep=>"steep",
            SurfaceSupport.Touching=>"touching",
            _=>throw new InvalidOperationException("Unknown surface support")
        };
        return new(Coordinates(proposed.Position),support,Number(proposed.SurfaceId),proposed.Ceiling,
            Coordinates(proposed.Point),Coordinates(proposed.Normal),Coordinates(proposed.SurfaceVelocity));
    }

    [McpServerTool(Name="play_test_moves",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Predict 1 to 32 independent upright capsule moves at one completed tick. Each uses XYZ centre position in metres and XYZ world velocity in metres per second for one fixed step. Include gravity and any jump in velocity. Solid static and kinematic bodies block movement. Set ignore to the character's decimal ID. Motion does not alter the world. The result gives a proposed position, support (none, floor, steep or touching), surface ID, point, normal, surface velocity and ceiling flag.")]
    public MovePage TestMoves(string revision, MoveRequest[] moves) => Access(() =>
    {
        var state=Expected(revision);
        if (moves is not { Length:>=1 and <=32 }) throw new McpException("Supply 1 to 32 proposed moves");
        var result=new MoveReading[moves.Length];
        for (int i=0;i<result.Length;i++)
        {
            var input=ReadMove(moves[i]);
            result[i]=ReadMoveResult(project.TestMove(state.Revision,in input));
        }
        return new MovePage(Describe(state),result);
    });

    [McpServerTool(Name="play_trace_capsule",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Preview 1..240 fixed steps of an upright capsule on a frozen world. Supply the same first move as play_test_moves. Its velocity already includes the first gravity increment. Later steps keep horizontal velocity and apply gravityY in m/s². Moving obstacles stay in place. Does not advance scripts or simulation. Returns 1-based samples at the first and last steps, the peak, the first landing after flight, and every stride steps (60 regular samples maximum). A zero peak is the start and zero landing means no landing in the window.")]
    public TracePage TraceCapsule(string revision,MoveRequest move,int steps=120,float gravityY=-9.81f,int stride=4) =>
        Access(() =>
        {
            var state=Expected(revision);
            if (steps is <1 or >CapsuleTrace.Limit || stride is <1 or >CapsuleTrace.Limit || steps/stride>60)
                throw new McpException("Use 1 to 240 steps and a stride from 1 to 240 giving at most 60 regular samples");
            var first=ReadMove(move);
            Span<CapsuleResult> path=stackalloc CapsuleResult[steps];
            var trace=project.TraceCapsule(state.Revision,first,gravityY,path);
            var samples=new List<TraceStep>(steps/stride+4);
            for (int step=1;step<=steps;++step)
                if (step==1 || step==steps || step==trace.PeakStep || step==trace.LandingStep || step%stride==0)
                    samples.Add(new(step,ReadMoveResult(in path[step-1])));
            return new TracePage(Describe(state),steps,trace.PeakStep,trace.LandingStep,samples.ToArray());
        });
}
