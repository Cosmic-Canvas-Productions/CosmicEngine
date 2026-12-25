using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record MoveRequest(float[] Position,float[] Velocity,float Radius,float HalfCylinderLength,
    string Ignore="0",uint Mask=255,float SlopeDegrees=46,float StepUp=.30f,float SnapDown=.26f,
    float[]? Up=null,bool IncludeDynamic=false,uint MaxHits=0);

internal sealed record MoveReading(float[] Position,string Support,string Surface,bool Ceiling,
    float[] Point,float[] Normal,float[] SurfaceVelocity,bool DynamicSupport,string DynamicBody,
    float[] DynamicPoint,float[] DynamicNormal,float ClosingSpeed);
internal sealed record MovePage(Snapshot State,MoveReading[] Results);
internal sealed record TraceStep(int Step,MoveReading Result);
internal sealed record TracePage(Snapshot State,int Steps,int PeakStep,int LandingStep,TraceStep[] Samples);

internal sealed partial class SceneTools
{
    private static CapsuleMove ReadMove(MoveRequest? move)
    {
        var m=move ?? throw new McpException("Each move requires a position and velocity");
        return new CapsuleMove(QueryVector(m.Position),QueryVector(m.Velocity),m.Radius,m.HalfCylinderLength,
            Id(m.Ignore),m.Mask,m.SlopeDegrees,m.StepUp,m.SnapDown,m.Up==null ? null : QueryVector(m.Up),
            m.IncludeDynamic,m.MaxHits);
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
            Coordinates(proposed.Point),Coordinates(proposed.Normal),Coordinates(proposed.SurfaceVelocity),
            proposed.DynamicSupport,Number(proposed.DynamicBodyId),Coordinates(proposed.DynamicPoint),
            Coordinates(proposed.DynamicNormal),proposed.ClosingSpeed);
    }

    [McpServerTool(Name="play_test_moves",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Predict 1 to 32 independent capsule moves on a frozen world. Supply XYZ centre in metres and velocity in m/s including any jump and gravity. Up is a unit vector, default +Y. Static and kinematic solids block movement. Set includeDynamic to include dynamic obstacles and their strongest closing contact. Set maxHits to 1..4096 contacts per pass or zero for 256. Set ignore to the owner's decimal ID. Returns position, support type and ID, surface point, normal, velocity and ceiling flag.")]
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
    [Description("Preview 1..240 fixed steps of an oriented capsule on a frozen world. Supply the same first move as play_test_moves. Its velocity includes the first gravity increment. Later steps apply gravity as XYZ in m/s² or gravityY on the Y axis, default −9.81. Up defines height. Returns 1-based first and last samples, the peak, the first landing after flight and every stride steps (60 regular samples maximum). A zero peak is the start and zero landing means no landing in the window.")]
    public TracePage TraceCapsule(string revision,MoveRequest move,int steps=120,float? gravityY=null,int stride=4,
                                  float[]? gravity=null) =>
        Access(() =>
        {
            var state=Expected(revision);
            if (steps is <1 or >CapsuleTrace.Limit || stride is <1 or >CapsuleTrace.Limit || steps/stride>60)
                throw new McpException("Use 1 to 240 steps and a stride from 1 to 240 giving at most 60 regular samples");
            var first=ReadMove(move);
            Span<CapsuleResult> path=stackalloc CapsuleResult[steps];
            if (gravity!=null && gravityY.HasValue)
                throw new McpException("Choose gravity or gravityY");
            var acceleration=gravity==null ? new System.Numerics.Vector3(0,gravityY ?? -9.81f,0) : QueryVector(gravity);
            var trace=project.TraceCapsule(state.Revision,first,acceleration,path);
            var samples=new List<TraceStep>(steps/stride+4);
            for (int step=1;step<=steps;++step)
                if (step==1 || step==steps || step==trace.PeakStep || step==trace.LandingStep || step%stride==0)
                    samples.Add(new(step,ReadMoveResult(in path[step-1])));
            return new TracePage(Describe(state),steps,trace.PeakStep,trace.LandingStep,samples.ToArray());
        });
}
