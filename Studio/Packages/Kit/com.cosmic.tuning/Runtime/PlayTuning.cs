#nullable enable
using System;
using System.Numerics;
[assembly: System.Reflection.AssemblyMetadata("Cosmic.PlayTuning", "2")]
namespace Cosmic;

/// <summary>Call Sample during FixedUpdate for an exposed field of the current
/// script. Use its result for this update and keep the original value separate.
/// Outside a tuning session every call returns its input unchanged.</summary>
public static class PlayTuning
{
    private static Func<ulong,ulong,ScriptField,AssetKind,ScriptField>? sample;

    internal static void BindStudioV2(Func<ulong,ulong,ScriptField,AssetKind,ScriptField> callback)=>sample=callback;

    private static ScriptField Read(ScriptContext ctx,ScriptField field,AssetKind asset=0)=>
        field.Script==ctx.ScriptId && sample!=null ? sample(ctx.Generation,ctx.ObjectId,field,asset) : field;

    public static float Sample(ScriptContext ctx,ulong script,uint field,float value)=>
        sample==null ? value : Read(ctx,new(script,field,value)).Number;
    public static bool Sample(ScriptContext ctx,ulong script,uint field,bool value)=>
        sample==null ? value : Read(ctx,new(script,field,value)).Boolean;
    public static int Sample(ScriptContext ctx,ulong script,uint field,int value)=>
        sample==null ? value : Read(ctx,new(script,field,value)).Integer;
    public static Vector3 Sample(ScriptContext ctx,ulong script,uint field,Vector3 value)=>
        sample==null ? value : Read(ctx,new(script,field,value)).Vector;
    public static string Sample(ScriptContext ctx,ulong script,uint field,string value)=>
        sample==null ? value : Read(ctx,new(script,field,value)).Text!;
    public static AssetReference Sample(ScriptContext ctx,ulong script,uint field,AssetReference value)
    {
        if (sample==null || value.Kind==0) return value;
        var original=ScriptField.Asset(script,field,value.Id);
        var next=Read(ctx,original,value.Kind);
        return next.Text==original.Text ? value :
            new(value.Kind,ulong.Parse(next.Text!,System.Globalization.CultureInfo.InvariantCulture));
    }
    public static T Sample<T>(ScriptContext ctx,ulong script,uint field,T value) where T:struct,Enum
    {
        if (sample==null) return value;
        var original=ScriptField.Choice(script,field,value);
        int next=Read(ctx,original).Integer;
        return next==original.Integer ? value : (T)Enum.ToObject(typeof(T),next);
    }
}
