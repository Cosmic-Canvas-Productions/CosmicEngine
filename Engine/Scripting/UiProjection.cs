using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

[assembly: InternalsVisibleTo("Cosmic.UI")]

namespace Cosmic;

// No renderer code calls a game component. Each committed frame retains
// only engine data, independent of the lifetime of a script assembly.
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct UiBox(float X,float Y,float Width,float Height)
{
    internal UiRect Rect()=>new(X,Y,Width,Height);
}
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct UiPlacement(UiBox Bounds,UiBox Clip);

internal static unsafe partial class Native
{
    [LibraryImport(Library)]
    internal static partial int cosmic_ui_layout_v1(void* rules,int count,UiBox box,void* regions);
    [LibraryImport(Library)]
    internal static partial int cosmic_ui_target_v1(void* rules,void* regions,int count,int direction,int current,float x,float y);
}

internal sealed class UiPlan
{
    internal const int Stride=92;
    private readonly byte[] data;
    internal int Count=>data.Length/Stride;
    internal UiPlan(ReadOnlySpan<byte> rules)
    {
        if (rules.Length%Stride!=0 || rules.Length is <Stride or >Stride*2048)
            throw new InvalidDataException("Invalid portable layout buffer.");
        data=rules.ToArray();
    }
    internal unsafe void Place(UiBox area,UiPlacement[] output)
    {
        if (output.Length<Count) throw new InvalidOperationException("Insufficient layout storage.");
        fixed (byte* rules=data)
        fixed (UiPlacement* rows=output)
            if (Native.cosmic_ui_layout_v1(rules,Count,area,rows)==0)
                throw new InvalidDataException("The portable layout could not be resolved.");
    }
}

internal readonly ref struct UiProjection(ReadOnlySpan<UiCommand> commands,ReadOnlySpan<UiTarget> targets)
{
    internal ReadOnlySpan<UiCommand> Commands {get;}=commands;
    internal ReadOnlySpan<UiTarget> Targets {get;}=targets;
}

internal sealed partial class UiFrame
{
    private Reflow? reflow;

    // Begin a preorder layout range once. Each emitted element owns one
    // clipped sequence, possibly interleaved with ordinary IGameUI draws.
    internal void Layout(UiPlan plan,float safe)
    {
        reflow??=new();
        reflow.Begin(plan,safe);
    }
    internal (int Command,int Target) Cursor=>(count,regions);
    internal void Place(int index,(int Command,int Target) from,float progress=-1)
        =>reflow!.Add(index,from,count,regions,progress);
    internal UiProjection Present(int width,int height)
    {
        if (width is <1 or >32768 || height is <1 or >32768) throw new ArgumentOutOfRangeException(nameof(width));
        return reflow is {Used:true} ? reflow.Present(this,width,height) : new(Commands,Targets);
    }

    private sealed class Reflow
    {
        private readonly record struct Range(int Node,int First,int End,int Target,int Last,float Progress);
        private readonly Range[] ranges=new Range[GameUI.CommandLimit];
        private readonly UiCommand[] output=new UiCommand[GameUI.CommandLimit];
        private readonly UiTarget[] targets=new UiTarget[GameUI.CommandLimit];
        private int nodes,blocks,used;
        private readonly List<Block> layers=[];
        internal bool Used=>used!=0;
        internal void Reset() {nodes=blocks=used=0;}
        private sealed class Block
        {
            internal UiPlan? Plan;
            internal float Safe;
            internal int First,End;
            // Small per-surface cache. Unchanged geometry stays valid across
            // paint updates, hit tests and alternating desktop monitors.
            private sealed class Cache
            {
                internal UiPlacement[] Positions=[];
                internal UiBox Box;
                internal UiPlan? Key;
            }
            private readonly Cache[] slots=[new(),new()];
            private int replace;
            internal UiPlacement[] Resolve(float width,float height)
            {
                var box=new UiBox(Safe,Safe,width-2*Safe,height-2*Safe);
                foreach (var slot in slots) if (slot.Key==Plan && slot.Box==box) return slot.Positions;
                var entry=slots[replace];
                replace=1-replace;
                entry.Key=null;
                if (entry.Positions.Length<Plan!.Count) entry.Positions=new UiPlacement[Plan.Count];
                Plan.Place(box,entry.Positions);
                entry.Box=box;
                entry.Key=Plan;
                return entry.Positions;
            }
        }

        internal void Begin(UiPlan plan,float safe)
        {
            if (!(safe>=0 && safe<GameUI.Height*.5f) || nodes+plan.Count>2048 || blocks>=32)
                throw new InvalidOperationException("Frame layout capacity or safe area exceeded.");
            if (blocks==layers.Count) layers.Add(new());
            var layer=layers[blocks++];
            layer.Plan=plan;
            layer.Safe=safe;
            layer.First=layer.End=used;
            nodes+=plan.Count;
        }
        internal void Add(int node,(int Command,int Target) from,int end,int last,float progress)
        {
            var layer=layers[blocks-1];
            if ((uint)node>=layer.Plan!.Count || used>=ranges.Length ||
                from.Command<0 || from.Command>=end || from.Target<0 || from.Target>last)
                throw new InvalidOperationException("Invalid UI element range.");
            ranges[used++]=new(node,from.Command,end,from.Target,last,progress);
            layer.End=used;
        }

        internal UiProjection Present(UiFrame source,int width,int height)
        {
            float scale=Math.Min(width/GameUI.Width,height/GameUI.Height);
            float w=Math.Min(32768,width/scale),h=Math.Min(32768,height/scale);
            source.Commands.CopyTo(output);
            source.Targets.CopyTo(targets);
            for (int k=0;k<blocks;k++)
            {
                var block=layers[k];
                var places=block.Resolve(w,h);
                for (int i=block.First;i<block.End;i++)
                {
                    ref readonly var span=ref ranges[i];
                    var region=places[span.Node];
                    var area=region.Bounds;
                    int painted=0;
                    for (int j=span.First;j<span.End;j++)
                    {
                        ref var cmd=ref output[j];
                        if (cmd.Kind==UiShape.EndClip) continue;
                        var r=cmd.Kind==UiShape.Clip ? region.Clip : area;
                        if (cmd.Kind!=UiShape.Clip && painted++>0 && span.Progress>=0)
                            r=r with {Width=r.Width*span.Progress};
                        cmd.X=r.X;cmd.Y=r.Y;cmd.Width=r.Width;cmd.Height=r.Height;
                    }
                    if (source.buttons==0) continue;
                    for (int j=span.Target;j<span.Last;j++)
                    {
                        ref var t=ref targets[j];
                        if (t.Action!=UiTarget.Pop) t=t with {Area=(t.Action==UiTarget.Push ? region.Clip : area).Rect()};
                    }
                }
            }
            return new(output.AsSpan(0,source.count),targets.AsSpan(0,source.Targets.Length));
        }
    }
}
