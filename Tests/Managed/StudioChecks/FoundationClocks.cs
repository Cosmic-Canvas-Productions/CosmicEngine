using Cosmic.Tools;
using Cosmic.Studio;
using System.Diagnostics;
using System.IO;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use the real Studio simulation clock and the MCP tool entry points on
    // the same Relay project. Transport and the WPF dispatcher are covered
    // separately so their latency cannot hide a race at the command lock.
    private static void FoundationClocks(string root,string bin,string output,int cycles)
    {
        if (cycles is <1 or >16384 || Path.Exists(output))
            throw new ArgumentException("Supply a new output directory and 1 to 16384 cycles");
        Directory.CreateDirectory(output);
        var script=Path.Combine(bin,"Relay",GameWorkspace.HostConfiguration,"Relay.dll");
        using var source=new ScriptSource(script);
        var scene=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        var catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        using var project=source.Open(scene,catalog,null);
        var tools=new SceneTools(project,null,null,project.Actions,null,source);
        using var stream=new PlayStream(project,tools);
        using var process=Process.GetCurrentProcess();
        using var racing=new Barrier(2);
        var samples=new List<object>();
        using var progress=new StreamWriter(new FileStream(Path.Combine(output,"Progress.jsonl"),
            FileMode.CreateNew,FileAccess.Write,FileShare.Read)){AutoFlush=true};
        long started=Stopwatch.GetTimestamp();
        ulong Digest()=>project.WorldDigest(project.State.Revision);
        var initial=tools.Status();
        ulong edit=Digest();
        ulong Reference(int ticks)
        {
            var play=tools.Play(tools.Status().Revision);
            var step=tools.Step(play.Revision,ticks);
            ulong world=Digest();
            tools.Stop(step.Revision);
            Require(Digest()==edit,"Reference run changed the edit world");
            return world;
        }
        ulong one=Reference(1), twelve=Reference(12);
        int agent=0,studio=0;
        void Record(int completed)
        {
            // Compare retained state at the start and end. Intermediate
            // observations use natural collections.
            long heap=GC.GetTotalMemory(completed==0 || completed==cycles);
            process.Refresh();
            var point=new {completed,agent,studio,elapsedMs=Stopwatch.GetElapsedTime(started).TotalMilliseconds,
                heap,privateBytes=process.PrivateMemorySize64,workingSet=process.WorkingSet64,
                peak=process.PeakWorkingSet64,handles=process.HandleCount,threads=process.Threads.Count};
            samples.Add(point);
            progress.WriteLine(JsonSerializer.Serialize(point));
        }
        void Rendezvous()
        {
            if (!racing.SignalAndWait(TimeSpan.FromSeconds(15)))
                throw new TimeoutException("Timed out synchronizing the two clock owners");
        }
        string? last=null;
        Record(0);
        for (int i=1;i<=cycles;++i)
        {
            var play=tools.Play(tools.Status().Revision);
            Require(play.Playing && play.Tick=="0" && !stream.Running,"Unexpected clock on entering play");
            stream.Resume(play.Revision);
            string? token=stream.RunFor(project.State.Revision);
            Require(token!=null && token!=last,"Reused a continuous run token");
            var manual=Task.Run(()=>
            {
                Rendezvous();
                try { return tools.Step(play.Revision).Tick=="1"; }
                catch (ModelContextProtocol.McpException e) when (e.Message.Contains("Stale scene revision"))
                { return false; }
            });
            Rendezvous();
            var batch=stream.Advance(8_333_334);
            bool stepped=manual.GetAwaiter().GetResult();
            Require(stepped ? batch.Count==0 && !stream.Running : batch.Count==1 && stream.Running,
                    "Both clocks won or lost the same update");
            if (stepped) ++agent;
            else ++studio;
            stream.Pause();
            var paused=tools.Status();
            Require(paused.Tick=="1" && stream.RunFor(project.State.Revision)==null &&
                    stream.Advance(100_000_000).Count==0 && tools.Status()==paused && Digest()==one,
                    "The paused world drifted or differed from the one-step reference");
            Reject(()=>tools.Stop(play.Revision),"Stale");
            stream.Resume(paused.Revision);
            last=stream.RunFor(project.State.Revision);
            Require(last!=null && last!=token,"A pause failed to retire the run token");

            // Stop and restart while the old clock thinks it owns play.
            var fresh=tools.Play(tools.Stop(paused.Revision).Revision);
            Require(stream.Advance(100_000_000).Count==0 && !stream.Running && tools.Status()==fresh,
                    "Old input or time escaped into a new game");
            Reject(()=>tools.Step(paused.Revision),"Stale");
            stream.Resume(fresh.Revision);
            Require(stream.Advance(100_000_000).Count==12,"Failed to restart Studio clock");
            stream.Pause();
            Require(Digest()==twelve,"The new game diverged from the agent replay");
            var restored=tools.Stop(tools.Status().Revision);
            Require(!restored.Playing && restored.Tick=="0" && restored.Selection==initial.Selection &&
                    restored.ObjectCount==initial.ObjectCount && restored.CanUndo==initial.CanUndo &&
                    restored.CanRedo==initial.CanRedo && Digest()==edit,"Stop damaged the authored scene");
            if (i%128==0 || i==cycles) Record(i);
        }
        using var result=File.Open(Path.Combine(output,"Report.json"),FileMode.CreateNew,FileAccess.Write);
        JsonSerializer.Serialize(result,new {cycles,agent,studio,edit=edit.ToString("x16"),one=one.ToString("x16"),
            twelve=twelve.ToString("x16"),samples});
        Console.WriteLine($"Relay clock contention passed. {cycles} races, {agent} manual and {studio} Studio wins, "+
            $"{2*cycles} play sessions and pauses, {cycles} restarts. Edit={edit:x16}");
    }
}
