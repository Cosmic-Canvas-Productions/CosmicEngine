#nullable enable
using System;
[assembly: System.Reflection.AssemblyMetadata("Cosmic.PlayTuning", "1")]
namespace Cosmic;

/// <summary>Opt in one exposed float at a time. Sample from FixedUpdate.
/// For example PlayTuning.Sample(ctx, 9421, 2, thrust). The second and
/// third arguments are the stable script and field IDs.</summary>
public static class PlayTuning
{
    private static Func<ulong,ulong,ulong,uint,float,float>? sample;

    internal static void BindStudioV1(Func<ulong,ulong,ulong,uint,float,float> value)=>sample=value;

    public static float Sample(ScriptContext ctx,ulong script,uint field,float value)=>
        sample?.Invoke(ctx.Generation,ctx.ObjectId,script,field,value) ?? value;
}
