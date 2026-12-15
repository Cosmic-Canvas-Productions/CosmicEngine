using Cosmic.Tools;
using ModelContextProtocol;
using System.IO;
using System.Numerics;
using System.Security.Cryptography;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task PrefabProject(string output)
    {
        if (Directory.Exists(output)) throw new IOException("Use a new prefab check directory");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.Create(Path.Combine(output,"Workshop & Ω"),"Workshop",ProjectTemplate.DeskFan);
        var other=GameWorkspace.Open(game.Manifest);
        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=source.Open(game.Scene,game.Assets,null,game.Id);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source);
        string Now()=>tools.Status().Revision;
        static string Hash(string file)=>Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(file)));
        int failures=0;
        async Task Fail(Func<Task> action,string message="")
        {
            try { await action(); }
            catch (Exception e) when (e is IOException or ArgumentException or InvalidOperationException or
                                           OperationCanceledException or McpException or InvalidDataException)
            {
                if (!e.Message.Contains(message,StringComparison.OrdinalIgnoreCase)) throw;
                ++failures;
                return;
            }
            throw new InvalidOperationException("Prefab operation unexpectedly succeeded. "+message);
        }

        string original=Hash(game.Scene);
        string sources=game.Capture().Digest;
        var built=await game.Start(tools);
        Require(built.Succeeded,"Script build failed. "+built.Issue);
        var initial=await game.ListPrefabs();
        Require(initial.Names.Length==0 && !Directory.Exists(game.Prefabs),"Reading a new library wrote to disk");
        const string label="Rotor & Ω";
        string file=Path.Combine(game.Prefabs,label+".cosmicprefab");
        foreach (string invalid in new[]{"","..","../escape","A/B","A\\B",".hidden","name."," Rotor","Rotor ",
                    "CON","cOn.txt","LPT²","COM4.car","NUL","Console:stream","trail\n","A*B","A?B","e\u0301",new string('A',81)})
            await Fail(()=>game.SavePrefab(tools,Now(),1,invalid,"new"),"prefab");
        Require(!Directory.Exists(game.Prefabs),"Rejected names created library");
        using var canceled=new CancellationTokenSource();
        canceled.Cancel();
        await Fail(()=>game.SavePrefab(tools,Now(),1,label,"new",canceled.Token));

        var old=Now();
        project.Select(project.State.Revision,1);
        await Fail(()=>game.SavePrefab(tools,old,1,label,"new"),"stale");
        var before=project.State;
        bool blocked=false;
        var saved=await game.SavePrefab(tools,Now(),1,label,"new",staged:()=>
        {
            try {using var lease=other.Lease();}
            catch (IOException) {blocked=true;}
        });
        Require(blocked && saved.Changed && saved.Warning==null && saved.Backup==null &&
                project.State==before && saved.State.Revision==Now() && saved.Asset.Digest==Hash(file) &&
                saved.Asset.Objects>1 && saved.Asset.Meshes>0 && saved.Asset.Scripts==1 &&
                saved.Asset.RootName=="Rotor" && saved.Asset.Inputs.Count==0,"Capture did not preserve the scene and asset");
        var bytes=File.ReadAllBytes(file);
        var list=await other.ListPrefabs();
        var digest=saved.Asset.Digest;
        var asset=await other.InspectPrefab(label,digest);
        Require(list.Version!=initial.Version && list.Names is [label] && asset.Id==saved.Asset.Id &&
                asset.Local==project.Find(1).Local && asset.Bytes==bytes.Length,"Different project windows saw different assets");
        long capacity;
        using (var proto=Prefab.Decode(bytes)) capacity=proto.StorageBytes;
        using (var tiny=game.ReusePrefabs(capacity-1))
        {
            await game.InspectPrefab(label,digest);
            await game.InspectPrefab(label);
            Require(tiny.Hits==0 && tiny.RetainedBytes==0,"Cache admitted a prefab over its budget");
        }
        using (var exact=game.ReusePrefabs(capacity))
        {
            await Fail(()=>Task.FromResult(game.ReusePrefabs()),"already open");
            var readers=await Task.WhenAll(Enumerable.Range(0,12).Select(_=>game.InspectPrefab(label,digest)));
            Require(exact.RetainedBytes==capacity && exact.Hits==11 && readers.All(row=>row.Id==asset.Id),
                    "Concurrent inspections decoded the same asset repeatedly");
            var borrowed=exact.Borrow(label,bytes.Length) ?? throw new InvalidOperationException("No decoded asset");
            exact.Dispose();
            Require(exact.RetainedBytes==0 && borrowed.Asset.Encode().SequenceEqual(bytes),"Close revoked a borrowed prefab");
            exact.Return(borrowed);
            bool disposed=false;
            try { borrowed.Asset.Encode(); }
            catch (ObjectDisposedException) {disposed=true;}
            Require(disposed,"A closed library leaked the last returned prefab");
        }
        using var cache=game.ReusePrefabs();
        await game.InspectPrefab(label,digest);
        var modified=bytes.ToArray();
        int mark=modified.AsSpan().IndexOf("\"Rotor\""u8);
        Require(mark>0,"Expected a rotor name in the fixture");
        modified[mark+1]=(byte)'M';
        DateTime time=File.GetLastWriteTimeUtc(file);
        void Replace(byte[] next)
        {
            File.WriteAllBytes(file,next);
            File.SetLastWriteTimeUtc(file,time);
            Require(File.GetLastWriteTimeUtc(file)==time && new FileInfo(file).Length==bytes.Length,
                    "Expected the same timestamp and length");
        }
        Replace(modified);
        try
        {
            var next=await game.InspectPrefab(label);
            Require(next.Digest==Hash(file) && next.Digest!=digest && next.RootName=="Motor" &&
                    next.Id==asset.Id && cache.Hits==0,"A replacement with identical file metadata reused stale data");
        }
        finally { Replace(bytes); }
        var restored=await game.InspectPrefab(label,digest);
        Require(restored.RootName=="Rotor" && cache.RetainedBytes==capacity && cache.Hits==0,"Failed to recover original prefab");
        Replace(modified);
        try { await Fail(()=>game.PlacePrefab(tools,Now(),label,digest,[new()]),"changed"); }
        finally { Replace(bytes); }
        Require(project.State==before && cache.RetainedBytes==0 && cache.Hits==0,"Stale data was retained or placed");
        int io=0;
        try
        {
            foreach (int total in new[]{65535,65536,65537,131072,131073})
            {
                var image=new byte[total];
                bytes.CopyTo(image,0);
                image.AsSpan(bytes.Length).Fill((byte)' ');
                File.WriteAllBytes(file,image);
                var current=await game.InspectPrefab(label);
                Require(current.Digest==Hash(file) && current.Bytes==total && current.Id==asset.Id,
                        "Wrong size or digest at a read boundary");
                int prior=cache.Hits;
                await game.InspectPrefab(label,current.Digest);
                Require(cache.Hits==prior+1,"Boundary read skipped the cache");
                image[^1]=(byte)'\n';
                File.WriteAllBytes(file,image);
                var next=await game.InspectPrefab(label);
                Require(next.Id==asset.Id && next.Digest==Hash(file) && next.Digest!=current.Digest &&
                        cache.Hits==prior+1,"The last byte was ignored");
                image[^1]=(byte)'?';
                File.WriteAllBytes(file,image);
                await Fail(()=>game.PlacePrefab(tools,Now(),label,next.Digest,[new()]),"changed");
                Require(cache.RetainedBytes==0 && project.State==before,"Invalid input entered the cache or the scene");
                ++io;
            }
        }
        finally { File.WriteAllBytes(file,bytes); }
        Console.WriteLine($"Verified {io} boundary sizes and full digest checks");
        var duplicate=await game.SavePrefab(tools,Now(),1,label,digest);
        Require(!duplicate.Changed && !Directory.EnumerateFiles(game.Prefabs,"*.bak").Any(),"Redundant write created a backup");
        await Fail(()=>game.SavePrefab(tools,Now(),1,label,"new"),"already exists");
        await Fail(()=>game.SavePrefab(tools,Now(),1,label.ToLowerInvariant(),"new"),"already exists");
        await Fail(()=>game.SavePrefab(tools,Now(),1,label,"obsolete"),"changed");

        var position=asset.Local;
        position.M41-=2;
        PrefabPlacement[] pair=[new(Local:position,Name:"Left"),new(3,Name:"Right")];
        await Fail(()=>game.PlacePrefab(tools,old,label,digest,pair),"stale");
        await Fail(()=>game.PlacePrefab(tools,Now(),label,"stale",pair),"changed");
        await Fail(()=>game.PlacePrefab(tools,Now(),label,digest,[pair[0],pair[1] with {Parent=ulong.MaxValue}]));
        Require(project.State==before,"Invalid batch published a partial change");
        int hits=cache.Hits;
        var added=await game.PlacePrefab(tools,Now(),label,digest,pair);
        Require(cache.Hits==hits+1,"Placement reparsed a verified prefab");
        var left=added.Instances.RootAt(0);
        var right=added.Instances.RootAt(1);
        Require(added.Instances.Stride==asset.Objects && project.Find(left).Local==position &&
                project.Find(right).Parent==3 && project.Find(right).Local==asset.Local &&
                project.State.Count==before.Count+2*asset.Objects && added.State.Revision==Now(),"Wrong project placement");
        tools.Undo(Now());
        Require(project.State.Count==before.Count && project.State.CanRedo,"Batch undo did not restore the scene");
        tools.Redo(Now());
        tools.Play(Now());
        await Fail(()=>game.PlacePrefab(tools,Now(),label,digest,pair),"stop play");
        await Fail(()=>game.SavePrefab(tools,Now(),1,label,digest),"stop play");
        tools.Step(Now(),120);
        Require(project.Find(left).Local.M11!=position.M11 && project.Find(left).Local.M11==project.Find(right).Local.M11,
                "Copies did not run the same behaviour");
        tools.Stop(Now());
        Require(project.Find(left).Local==position,"Leaving play changed the prefab instance");

        // A scene edit or cancellation after the file has been flushed
        // must never publish an out-of-date branch or lose the original.
        await Fail(()=>game.SavePrefab(tools,Now(),left,label,digest,
            staged:()=>tools.Rename(Now(),left.ToString(),"Port")),"stale");
        using var stop=new CancellationTokenSource();
        await Fail(()=>game.SavePrefab(tools,Now(),left,label,digest,stop.Token,stop.Cancel));
        await Fail(()=>game.SavePrefab(tools,Now(),left,"Unpublished","new",
            staged:()=>tools.Select(Now(),"3")),"stale");
        Require(Hash(file)==digest && Directory.EnumerateFiles(game.Prefabs).Count()==1,"A stale write left data behind");
        var changed=await other.SavePrefab(tools,Now(),left,label,digest);
        string backup=Path.Combine(game.Prefabs,changed.Backup!);
        Require(changed.Changed && changed.Asset.Id==asset.Id && changed.Asset.Digest!=digest &&
                changed.Asset.RootName=="Port" && File.ReadAllBytes(backup).SequenceEqual(bytes) &&
                Hash(file)==changed.Asset.Digest && changed.Warning==null && project.Find(1).Name=="Rotor",
                "Update lost identity, modified an independent instance or lost the prior version");
        await Fail(()=>game.PlacePrefab(tools,Now(),label,digest,pair),"changed");
        await Fail(()=>game.SavePrefab(tools,Now(),right,label,digest),"changed");
        // A modified backup belongs to the user. Do not retire it.
        File.AppendAllText(backup," ");
        var reverted=await other.SavePrefab(tools,Now(),1,label,changed.Asset.Digest);
        Require(File.Exists(backup) && reverted.Asset.Digest==digest && reverted.Asset.Id==asset.Id,
                "Replacing a prefab retired a foreign backup or changed its UUID");
        File.AppendAllText(file,"\n");
        await Fail(()=>game.PlacePrefab(tools,Now(),label,digest,pair),"changed");
        File.WriteAllBytes(file,bytes);
        var writable=File.GetAttributes(file);
        try
        {
            File.SetAttributes(file,writable|FileAttributes.ReadOnly);
            Require((await game.InspectPrefab(label)).Id==asset.Id,"Cannot inspect a read-only prefab");
        }
        finally { File.SetAttributes(file,writable); }
        var outsider=GameWorkspace.Create(Path.Combine(output,"Other"),"Other",ProjectTemplate.Empty);
        Directory.CreateDirectory(outsider.Prefabs);
        File.Copy(file,Path.Combine(outsider.Prefabs,Path.GetFileName(file)));
        await Fail(()=>outsider.InspectPrefab(label),"project");
        await Fail(()=>outsider.SavePrefab(tools,Now(),1,"Other","new"),"project");
        var manifest=File.ReadAllBytes(game.Manifest);
        File.Copy(outsider.Manifest,game.Manifest,true);
        await Fail(()=>game.PlacePrefab(tools,Now(),label,digest,pair),"project changed");
        File.WriteAllBytes(game.Manifest,manifest);
        Require(game.Capture().Digest==sources && Hash(game.Scene)==original && Hash(file)==digest &&
                !Directory.EnumerateFiles(game.Prefabs,"*.part").Any() && !File.Exists(Path.Combine(game.Root,".authoring.cosmic-lock")),
                "Prefab work changed the startup scene, build inputs, or left partial files or a lease");
        Console.WriteLine($"Prefab {asset.Id:N}, {asset.Objects} objects, {asset.Meshes} meshes, {asset.Bytes} bytes. "+
            $"Two clients, {cache.Hits} warm reads, {capacity} charged bytes, {failures} rejected requests, 120 ticks, stable identity, version checks, lease and recovery passed.");
    }
}
