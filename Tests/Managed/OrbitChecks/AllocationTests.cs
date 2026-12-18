using System.Collections.Concurrent;
using System.Diagnostics.Tracing;
using System.Text.Json;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Diagnostic runs only. Runtime allocation ticks are statistical and
    // attribute a sampling interval to its last type. Do not mix their
    // overhead or totals with the clean timing runs.
    private sealed class AllocationProbe:EventListener
    {
        private readonly ConcurrentDictionary<string,long> types=new(StringComparer.Ordinal);
        protected override void OnEventSourceCreated(EventSource source)
        {
            if (source.Name=="Microsoft-Windows-DotNETRuntime") EnableEvents(source,EventLevel.Verbose,(EventKeywords)1);
        }
        protected override void OnEventWritten(EventWrittenEventArgs item)
        {
            if (item.EventId!=10 || item.PayloadNames==null || item.Payload==null || types==null) return;
            int name=item.PayloadNames.IndexOf("TypeName");
            int amount=item.PayloadNames.IndexOf("AllocationAmount64");
            if (name<0 || amount<0 || item.Payload[name] is not string key) return;
            long bytes=Convert.ToInt64(item.Payload[amount]);
            types.AddOrUpdate(key,bytes,(_,value)=>value+bytes);
        }
        internal async Task Save(string directory,string name)
        {
            await Task.Delay(200);
            var results=types.ToArray().OrderByDescending(entry=>entry.Value).Select(entry=>new{type=entry.Key,bytes=entry.Value}).ToArray();
            File.WriteAllText(Path.Combine(directory,name+".json"),JsonSerializer.Serialize(results,Json));
            Require(results.Length>0,"No runtime allocation ticks received.");
        }
    }

    private static async Task AllocationTrials(StudioWindow host)
    {
        var s=host.Session;
        var samples=new List<object>();
        var folder=s.Options.Check!;
        void Measure(string name,Action fn)
        {
            long all=GC.GetTotalAllocatedBytes(true),ui=GC.GetAllocatedBytesForCurrentThread();
            int requested=host.ProjectPane.Pictures.Requested;
            fn();
            long local=GC.GetAllocatedBytesForCurrentThread()-ui,total=GC.GetTotalAllocatedBytes(true)-all;
            samples.Add(new{name,local,total,thumbnails=host.ProjectPane.Pictures.Requested-requested});
        }
        async Task Switch(bool play)
        {
            var view=play ? host.Game : host.Scene;
            int count=view.Presentations;
            string label=play ? "Play" : "Stop";
            Measure(label+" session",s.PlayStop);
            Measure(label+" tab",()=>host.Dock.Show(view.Id));
            Measure(label+" layout",host.Shell.UpdateLayout);
            await Until(()=>view.Failed || view.Presentations>count && view.Shown.Stamp.Generation==s.Project.State.Revision.Generation,
                "Missing viewport in allocation test.");
            Require(!view.Failed && s.State.Playing==play,"Steady switch failed.");
            await Flush();
        }
        await Switch(true);
        await Switch(false);
        samples.Clear();
        using var listener=new AllocationProbe();
        for (int i=0;i<12;i++)
        {
            await Switch(true);
            await Switch(false);
        }
        var groups=samples.ToArray();
        File.WriteAllText(Path.Combine(folder,"Transitions.json"),JsonSerializer.Serialize(groups,Json));
        await listener.Save(folder,"Types");
    }
}
