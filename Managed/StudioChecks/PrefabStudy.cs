using Cosmic.Tools;
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // One project file and one live scene per case. Compare the same
    // asset through the asynchronous project API with and without reuse.
    private static async Task PrefabStudy(string output,int samples)
    {
        if (Directory.Exists(output)) throw new IOException("Use a new directory");
        if (samples is <1 or >100) throw new ArgumentOutOfRangeException(nameof(samples));
        Directory.CreateDirectory(output);
        using var report=File.CreateText(Path.Combine(output,"Operations.csv"));
        report.WriteLine("Objects,FileBytes,Charge,Digest,World,Run,Reuse,Admitted,Iteration,Action,Ms,ProcessBytes,Gen0,Gen1,Gen2,Hit");
        foreach (int count in new[]{1,66,8192,32768,98304})
            await StudyLibrary(Path.Combine(output,$"Test{count}"),count,samples,report);
    }

    private static async Task StudyLibrary(string path,int count,int samples,StreamWriter report)
    {
        var game=GameWorkspace.Create(path,"Workshop",ProjectTemplate.Empty);
        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=source.Open(game.Scene,game.Assets,null,game.Id);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source);
        string Now()=>tools.Status().Revision;
        const string label="Assembly";
        ulong root=project.CreateBatch(project.State.Revision,[new(label)]);
        for (int first=1;first<count;first+=1024)
        {
            var rows=new NewObject[Math.Min(1024,count-first)];
            for (int i=0;i<rows.Length;i++) rows[i]=new($"Part {first+i}",root);
            project.CreateBatch(project.State.Revision,rows);
        }
        var state=project.State;
        ulong world=project.WorldDigest(state.Revision);
        var saved=await game.SavePrefab(tools,Now(),root,label,"new");
        var asset=saved.Asset;
        Require(asset.Objects==count && asset.Inputs.Count==0 && asset.RootName==label,"Wrong measurement asset");
        string file=Path.Combine(game.Prefabs,label+".cosmicprefab");
        // Sibling order in a captured branch follows traversal, which
        // can differ from creation order. Check the stored mapping.
        var order=new int[count];
        using (var json=System.Text.Json.JsonDocument.Parse(File.ReadAllBytes(file)))
        {
            var rows=json.RootElement.GetProperty("objects");
            var found=new bool[count];
            Require(rows.GetArrayLength()==count,"Wrong number of stored objects");
            for (int i=1;i<count;++i)
            {
                var item=rows[i];
                string name=item.GetProperty("name").GetString()!;
                int part=int.Parse(name.AsSpan(5),System.Globalization.CultureInfo.InvariantCulture);
                Require(item.GetProperty("id").GetString()==(i+1).ToString() &&
                    item.GetProperty("parent").GetString()=="1" && part>0 && part<count && !found[part] &&
                    name==$"Part {part}","Lost or duplicated a child in storage");
                found[part]=true;
                order[i]=part;
            }
        }
        long charge;
        using (var proto=Prefab.Decode(File.ReadAllBytes(file))) charge=proto.StorageBytes;
        PrefabPlacement[] batch=[new(Name:"Instance")];
        int run=0;
        foreach (bool reuse in new[]{false,true,true,false})
        {
            using var cache=reuse ? game.ReusePrefabs() : null;
            var checkedAsset=await game.InspectPrefab(label,asset.Digest);
            bool admitted=cache is {RetainedBytes:>0};
            Require(checkedAsset.Id==asset.Id && (!admitted || cache!.RetainedBytes==charge),"Incorrect charge");
            for (int step=-4;step<samples;++step)
            {
                var watch=new PrefabTimer(cache);
                var view=await game.InspectPrefab(label,asset.Digest);
                var inspection=watch.Finish(cache);
                Require(view.Digest==asset.Digest && view.Objects==count && view.Id==asset.Id,"Changed inspection");
                string revision=Now();
                watch=new(cache);
                var edit=await game.PlacePrefab(tools,revision,label,asset.Digest,batch);
                var elapsed=watch.Finish(cache);
                ulong first=edit.Instances.FirstId;
                Require(edit.Instances.Count==1 && edit.Instances.Stride==count && project.State.Count==state.Count+count &&
                    project.Find(first).Name=="Instance" && project.Find(first).Parent==0,"Invalid placement");
                // Check every child in the first warmup, then vary the
                // inspected child across subsequent placements.
                if (count>1)
                {
                    int start=step==-4 ? 1 : 1+((step+3)*7919+run)%(count-1);
                    int stop=step==-4 ? count : start+1;
                    for (int i=start;i<stop;++i)
                    {
                        var item=project.Find(first+(ulong)i);
                        Require(item.Parent==first && item.Name==$"Part {order[i]}","Wrong child");
                    }
                }
                tools.Undo(Now());
                Require(project.State.Count==state.Count && project.WorldDigest(project.State.Revision)==world &&
                        inspection.Hit==admitted && elapsed.Hit==admitted,"Wrong reuse or undo");
                void Record(string action,PrefabElapsed row)=>report.WriteLine(FormattableString.Invariant(
                    $"{count},{asset.Bytes},{charge},{asset.Digest},{world:x16},{run},{reuse},{admitted},{step},{action},{row.Ms:F7},{row.Bytes},{row.Gen0},{row.Gen1},{row.Gen2},{row.Hit}"));
                Record("Inspect",inspection);
                Record("Place",elapsed);
            }
            report.Flush();
            run++;
        }
        using var stream=File.OpenRead(file);
        Require(Convert.ToHexString(SHA256.HashData(stream))==asset.Digest,"Measurement wrote to the library");
        Console.WriteLine($"Objects {count}, file {asset.Bytes}, charge {charge}, {run} runs of {samples} pairs plus warmups");
    }

    private readonly record struct PrefabElapsed(double Ms,long Bytes,int Gen0,int Gen1,int Gen2,bool Hit);
    private readonly struct PrefabTimer(GameWorkspace.PrefabCache? cache)
    {
        private readonly int hits=cache?.Hits ?? 0;
        private readonly int gen0=GC.CollectionCount(0),gen1=GC.CollectionCount(1),gen2=GC.CollectionCount(2);
        // Work may resume on a different worker. Include managed allocations
        // across the entire process and keep the accounting outside the timer.
        private readonly long bytes=GC.GetTotalAllocatedBytes(precise:true);
        private readonly long start=Stopwatch.GetTimestamp();

        internal PrefabElapsed Finish(GameWorkspace.PrefabCache? current)
        {
            var elapsed=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            return new(elapsed,GC.GetTotalAllocatedBytes(precise:true)-bytes,
                GC.CollectionCount(0)-gen0,GC.CollectionCount(1)-gen1,GC.CollectionCount(2)-gen2,
                (current?.Hits ?? 0)>hits);
        }
    }
}
