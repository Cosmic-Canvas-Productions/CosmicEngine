using Cosmic;
using System.Runtime.InteropServices;
using System.Numerics;

sealed partial class Trial
{
    private sealed record Mark(int Tick,SaveSnapshot Progress,Status Frame,SceneObject[] Items,UiSummary UI,
                               AnimatedObject Motion,SoundReport Meter,ulong World);
    private static Mark Inspect(Project w)
    {
        var state=w.State;
        var entries=new SceneObject[state.Count];
        for(uint i=0;i<state.Count;i++) entries[i]=w.At(i);
        var save=w.CaptureState(state.Revision);
        Require(save.Count==2 && save.Tick==state.GameTick,"Incorrect character or sound checkpoint");
        Require(w.TryReadAnimation(state.Revision,1,out var motion),"Missing motion");
        return new((int)state.GameTick,save,Read(w),entries,w.ReadUI(state.Revision)!.Value,motion,
            w.ReadSound(state.Revision),w.WorldDigest(state.Revision));
    }

    private static bool Equal(in Matrix4x4 left,in Matrix4x4 right)
        =>MemoryMarshal.AsBytes(new ReadOnlySpan<Matrix4x4>(in left)).SequenceEqual(
          MemoryMarshal.AsBytes(new ReadOnlySpan<Matrix4x4>(in right)));

    private static void Compare(Mark observed,Mark expected,int source)
    {
        string context=$"resume {source} at {expected.Tick}";
        Require(observed.Tick==expected.Tick && observed.Frame==expected.Frame &&
            observed.Items.Length==expected.Items.Length,"Different motor "+context);
        Require(observed.UI==expected.UI,"Different HUD "+context);
        Require(observed.Motion==expected.Motion,"Different animation "+context);
        // Reopening retains cumulative sound history. Old samples must
        // never appear as newly generated output at the restored tick.
        var reference=expected.Meter;
        var resumed=reference.Last with { BlockHash=0,Peak=0,Submitted=0,Clipped=0,Ignored=0 };
        var meter=source==expected.Tick ? new SoundReport(reference.Ticks,reference.Hash,reference.Ignored,
            reference.Clipped,reference.Peak,resumed) : reference;
        Require(observed.Meter==meter,$"Different sound {context} {observed.Meter} expected {meter}");
        for(int i=0;i<expected.Progress.Count;i++)
        {
            var a=expected.Progress[i];
            var b=observed.Progress[i];
            Require(a.Key==b.Key && a.Version==b.Version && a.Payload.SequenceEqual(b.Payload),
                $"Different save record {a.Key} on {context}");
        }
        for(int i=0;i<expected.Items.Length;i++)
        {
            var a=expected.Items[i];
            var b=observed.Items[i];
            if(a.Id!=b.Id || a.Visible!=b.Visible || a.VisibleInHierarchy!=b.VisibleInHierarchy ||
                !Equal(a.World,b.World) || !Equal(a.Local,b.Local))
                throw new InvalidDataException($"Different pose or visibility on {context} of {a.Name}, {a.World.Translation} vs {b.World.Translation}");
        }
        Require(observed.World==expected.World,"Different world digest "+context);
    }

    private void RoundTrips(InputReplay replay)
    {
        var report=new List<string>{"resume,target,phase,objects,records,world,ui,audio"};
        var slot=new GameSaveSlot(Directory.CreateDirectory(Path.Combine(results,"Saves")).FullName,id,7);
        using var baseline=Open(1);
        int checkedPoses=0;
        for(int i=0;i<captures.Count;i++)
        {
            var source=captures[i];
            var receipt=slot.Commit(slot.Read().Revision,source.Progress);
            var read=slot.Read();
            Require(receipt.Revision==read.Revision && !read.Revision.Recovered,"Failed to publish the slot");
            int begin=source.Tick;
            baseline.Play(baseline.State.Revision,read.Snapshot!);
            int end=(i%21==0 || captures.Count<40)?captures.Count:Math.Min(captures.Count,i+9);
            // Copy only the input window that this restore will replay.
            var last=captures[end-1];
            var rest=begin==last.Tick?null:InputReplay.Capture(baseline.Actions,replay.Samples[begin..last.Tick],last.World);
            for (int j=i;j<end;j++)
            {
                var point=captures[j];
                int steps=point.Tick-(int)baseline.State.GameTick;
                if(steps>0) baseline.AdvanceRecorded(baseline.State.Revision,rest!,steps);
                Compare(Inspect(baseline),point,begin);
                checkedPoses+=point.Items.Length;
                report.Add($"{begin},{point.Tick},{point.Frame.Phase},{point.Items.Length},{point.Progress.Count},{point.World:x16},{point.UI.Hash:x16},{point.Meter.Hash:x16}");
                if(baseline.ScriptAllocatedBytes!=0)
                    throw new InvalidDataException($"Callbacks allocated {baseline.ScriptAllocatedBytes} bytes after restoring tick {begin} through {point.Tick}");
            }
            baseline.Stop(baseline.State.Revision);
        }
        File.WriteAllLines(Path.Combine(results,"Restored.csv"),report);
        Console.WriteLine($"Passed {captures.Count} saves, {report.Count-1} comparisons and {checkedPoses} complete pose pairs");
    }
}
