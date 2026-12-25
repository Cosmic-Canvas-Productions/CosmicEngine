using System.Numerics;

namespace Cosmic;

/// <summary>
/// Builds a per-camera screen-space expression. The pass runs in linear RGB
/// after the lens and before the display transform, other views and UI.
/// Compile returns a portable .cfx asset for the Studio lighting panel.
/// </summary>
public sealed class FramePassBuilder
{
    // Match FrameProgram::Op and FrameProgram.slang. No loops, branches into
    // other expressions, shaders, paths or executable code are serialized.
    private enum Op:uint
    {
        Constant,Scene,Depth,History,UV,Texel,Seconds,Delta,HistoryValid,NearClip,FarClip,
        Sample,SampleHistory,Abs,Saturate,Sin,Cos,
        Add,Subtract,Multiply,Divide,Min,Max,Dot3,Pow,Step,
        Lerp,Smoothstep
    }
    private readonly record struct Node(Op Operation,int A,int B,int C,Vector4 Literal);
    private readonly List<Node> nodes=[];
    public const int MaximumNodes=64;

    /// <summary>A four-channel value in this expression. Scalars broadcast to all channels.</summary>
    public sealed class Value
    {
        internal readonly FramePassBuilder Owner;
        internal readonly int Index;
        internal Value(FramePassBuilder owner,int index) {Owner=owner;Index=index;}
        public static Value operator +(Value a,Value b)=>a.Owner.Emit(Op.Add,a,b);
        public static Value operator -(Value a,Value b)=>a.Owner.Emit(Op.Subtract,a,b);
        public static Value operator *(Value a,Value b)=>a.Owner.Emit(Op.Multiply,a,b);
        public static Value operator /(Value a,Value b)=>a.Owner.Emit(Op.Divide,a,b);
        public static Value operator +(Value a,float b)=>a+a.Owner.Constant(b);
        public static Value operator -(Value a,float b)=>a-a.Owner.Constant(b);
        public static Value operator *(Value a,float b)=>a*a.Owner.Constant(b);
        public static Value operator /(Value a,float b)=>a/a.Owner.Constant(b);
        public static Value operator +(float a,Value b)=>b+a;
        public static Value operator -(float a,Value b)=>b.Owner.Constant(a)-b;
        public static Value operator *(float a,Value b)=>b*a;
        public static Value operator /(float a,Value b)=>b.Owner.Constant(a)/b;
    }

    private Value Emit(Op op,Value? a=null,Value? b=null,Value? c=null,Vector4 literal=default)
    {
        int Input(Value? input,Op first)
        {
            if (op<first) return 0;
            if (input?.Owner!=this) throw new ArgumentException("All inputs must belong to this frame pass");
            return input.Index;
        }
        var node=new Node(op,Input(a,Op.Sample),Input(b,Op.Add),Input(c,Op.Lerp),literal);
        int index=nodes.IndexOf(node);
        if (index>=0) return new(this,index);
        if (nodes.Count==MaximumNodes) throw new InvalidOperationException("A frame pass supports 64 distinct expressions");
        nodes.Add(node);
        return new(this,nodes.Count-1);
    }

    /// <summary>Linear scene RGB. W contains axial depth in world units.</summary>
    public Value Scene=>Emit(Op.Scene);
    public Value Depth=>Emit(Op.Depth);
    /// <summary>Output from the prior sample on this camera. Falls back to Scene on a cut or reset.</summary>
    public Value History=>Emit(Op.History);
    public Value HistoryValid=>Emit(Op.HistoryValid);
    /// <summary>XY in [0,1], with origin at the top left of this camera.</summary>
    public Value UV=>Emit(Op.UV);
    public Value Texel=>Emit(Op.Texel);
    public Value Seconds=>Emit(Op.Seconds);
    public Value DeltaSeconds=>Emit(Op.Delta);
    public Value NearClip=>Emit(Op.NearClip);
    public Value FarClip=>Emit(Op.FarClip);
    public Value Constant(float value)=>Constant(new Vector4(value));
    public Value Constant(Vector4 value)
    {
        if (!float.IsFinite(value.X) || !float.IsFinite(value.Y) || !float.IsFinite(value.Z) || !float.IsFinite(value.W))
            throw new ArgumentOutOfRangeException(nameof(value));
        return Emit(Op.Constant,literal:value);
    }

    public Value Sample(Value uv)=>Emit(Op.Sample,uv);
    public Value SampleHistory(Value uv)=>Emit(Op.SampleHistory,uv);
    public Value Abs(Value x)=>Emit(Op.Abs,x);
    public Value Saturate(Value x)=>Emit(Op.Saturate,x);
    public Value Sin(Value x)=>Emit(Op.Sin,x);
    public Value Cos(Value x)=>Emit(Op.Cos,x);
    public Value Min(Value a,Value b)=>Emit(Op.Min,a,b);
    public Value Max(Value a,Value b)=>Emit(Op.Max,a,b);
    public Value Dot3(Value a,Value b)=>Emit(Op.Dot3,a,b);
    public Value Pow(Value a,Value b)=>Emit(Op.Pow,a,b);
    public Value Step(Value edge,Value x)=>Emit(Op.Step,edge,x);
    public Value Lerp(Value a,Value b,Value weight)=>Emit(Op.Lerp,a,b,weight);
    public Value Smoothstep(Value left,Value right,Value x)=>Emit(Op.Smoothstep,left,right,x);

    /// <summary>Compile the requested RGB result and its dependencies. Scene depth is preserved automatically.</summary>
    public byte[] Compile(Value result)
    {
        if (result?.Owner!=this) throw new ArgumentException("Choose a result from this frame pass",nameof(result));
        var used=new bool[nodes.Count];
        used[result.Index]=true;
        for (int i=result.Index;i>=0;--i)
        {
            if (!used[i]) continue;
            var node=nodes[i];
            if (node.Operation>=Op.Sample) used[node.A]=true;
            if (node.Operation>=Op.Add) used[node.B]=true;
            if (node.Operation>=Op.Lerp) used[node.C]=true;
        }
        using var buffer=new MemoryStream();
        using var writer=new BinaryWriter(buffer);
        writer.Write("COSFX\u0001\0\0"u8);
        var indices=new uint[nodes.Count];
        uint next=0;
        for (int i=0;i<nodes.Count;++i)
        {
            if (!used[i]) continue;
            var node=nodes[i];
            indices[i]=next++;
            writer.Write((uint)node.Operation);
            writer.Write(node.Operation>=Op.Sample ? indices[node.A] : 0u);
            writer.Write(node.Operation>=Op.Add ? indices[node.B] : 0u);
            writer.Write(node.Operation>=Op.Lerp ? indices[node.C] : 0u);
            for (int channel=0;channel<4;++channel) writer.Write(node.Literal[channel]);
        }
        return buffer.ToArray();
    }
}
