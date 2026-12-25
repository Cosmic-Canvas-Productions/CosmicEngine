using System.Security.Cryptography;
using System.Text.Json;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class PlacementBook
{
    internal sealed record Metadata(Record[] Records,uint? Level=null,string? LevelName=null);

    // A verified provenance ID affects play and export only. Ordinary file
    // identity and the selected project still govern all writes.
    internal Metadata Capture(Record[]? records=null,uint? level=null)
    {
        if (s.Game==null) return new([]);
        lock (s.Tools.Commands)
        {
            uint id=level ?? s.Project.EditLevel;
            string name=id==0 ? "Start" : s.Project.RegisteredLevels?.Get(id).Name ?? "#"+id;
            return new(records ?? Snapshot(),id,name);
        }
    }

    private (string Location,string File,string? Legacy) Files(DiskScene disk,bool recovery)
    {
        var game=s.Game!;
        string path=Path.GetRelativePath(game.Root,disk.FileName).Replace('\\','/');
        bool external=Path.IsPathRooted(path) || path.StartsWith("../",StringComparison.Ordinal);
        string key=(external ? Path.GetFullPath(disk.FileName) : path).ToUpperInvariant();
        string location=Hash(key);
        if (recovery)
            return (location,AssetOperations.Child(Path.GetDirectoryName(disk.FileName)!,
                Path.GetFileName(disk.FileName)+".editor.json"),null);
        // Keep external file paths private and never write project metadata
        // alongside an arbitrary document supplied by a user.
        string root=external ? s.Profile.Workspace : game.Root;
        string folder=(external ? "Placement/" : "Settings/Placement/")+location+"/";
        string current=AssetOperations.Child(root,folder+disk.Digest+".json");
        string? legacy=external ? null : AssetOperations.Child(game.Root,"Settings/Placement/"+
            Hash(key+"\n"+disk.Digest)+".json");
        return (location,current,legacy);
    }

    private static bool? LightCapture(Baseline[] rows)=>rows.Any(row=>row.Components.Light!=null) ? true : null;
    private static bool NeedsLights(Record record)=>record.ExactLights!=true && LightCapture(record.Members)==true;
    private static bool Pending(Record record)=>record.PendingNodes==true || NeedsLights(record);

    // Older v3 placements already record the node and mesh properties.
    // Merge only the missing light, or omit it to compare an old proof.
    private static Baseline WithLight(Baseline row,JsonElement? source)
    {
        if (row.Components.Light==null) return row;
        var fields=row.NodeData?.EnumerateObject().ToDictionary(p=>p.Name,p=>p.Value) ?? [];
        if (source is {} data && data.TryGetProperty("light",out var light))
        {
            // The sealed digest includes property order. Native placement
            // rows put the lamp between node flags and the optional mesh.
            var ordered=new Dictionary<string,JsonElement>();
            foreach (var (key,value) in fields)
                if (key is not ("mesh" or "light")) ordered.Add(key,value);
            ordered.Add("light",light);
            if (fields.TryGetValue("mesh",out var mesh)) ordered.Add("mesh",mesh);
            fields=ordered;
        }
        else if (!fields.Remove("light")) return row;
        return row with {NodeData=fields.Count==0 ? null : JsonSerializer.SerializeToElement(fields,Options)};
    }

    private Manifest ReadManifest(string file,string location,string digest,bool legacy=false)
    {
        var game=s.Game!;
        var doc=ReadSealed(game.Id,file,location,digest,legacy);
        if (doc.Version>=CurrentVersion && !doc.Records.Any(Pending)) return doc;
        // A placement may have been used many times. Recover each original
        // once, only after authenticating the old scene and placement bytes.
        var pending=Enumerable.Range(0,doc.Records.Length)
            .Where(i=>doc.Version<CurrentVersion || Pending(doc.Records[i]));
        foreach (var group in pending.GroupBy(i=>
        {
            var r=doc.Records[i];
            return (r.Prefab,r.Asset,r.Digest,r.Members.Length);
        }))
        {
            JsonElement?[]? nodes;
            try { nodes=game.OriginalPlacementNodes(doc.Records[group.First()],s.Token); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or
                                      InvalidDataException or InvalidOperationException or ArgumentException)
            {
                // Older baselines are still usable when the source has
                // changed or disappeared. Never borrow a replacement's data.
                if (doc.Version<CurrentVersion)
                    foreach (var index in group) doc.Records[index]=doc.Records[index] with {PendingNodes=true};
                continue;
            }
            foreach (var index in group)
            {
                var record=doc.Records[index];
                doc.Records[index]=record with {PendingNodes=null,ExactLights=LightCapture(record.Members)};
                if (nodes==null) continue;
                for (int i=0;i<record.Members.Length;++i)
                    if (nodes[i]!=null)
                        record.Members[i]=doc.Version<CurrentVersion || record.PendingNodes==true
                            ? record.Members[i] with {NodeData=nodes[i]} : WithLight(record.Members[i],nodes[i]);
            }
        }
        return doc;
    }

    internal Metadata Read(DiskScene? disk,bool recovery=false)
    {
        try
        {
            if (disk==null || s.Game==null) return new([]);
            var paths=Files(disk,recovery);
            bool old=!File.Exists(paths.File);
            string? file=old ? paths.Legacy : paths.File;
            if (file==null || !File.Exists(file)) return new([]);
            var doc=ReadManifest(file,paths.Location,disk.Digest,old);
            return old ? new(doc.Records) : new(doc.Records,doc.Level,doc.LevelName);
        }
        catch (Exception ex) {s.Report("Ignored placement metadata · "+ex.Message,true);return new([]);}
    }

    // Snapshot once under the command gate. The worker must not reach back
    // into the live project after capturing the scene bytes.
    internal Action<DiskScene,CancellationToken> CaptureCopy()
    {
        var captured=Capture();
        return (disk,cancel)=>Store(disk,captured,false,cancel);
    }

    internal Task Remember(DiskScene disk,Record[] records,uint level)=>Remember(disk,Capture(records,level));
    internal Task Remember(DiskScene disk,Metadata captured)=>Task.Run(()=>Store(disk,captured,false,s.Token));
    internal DiskScene? Store(DiskScene disk,Metadata captured,bool recovery,CancellationToken cancel)
    {
        if (s.Game is not { } game || captured.Level==null) return null;
        try
        {
            string relative=Path.GetRelativePath(game.Root,disk.FileName);
            if (!recovery && (Path.IsPathRooted(relative) || relative.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal)))
                Directory.CreateDirectory(s.Profile.Workspace);
            var (location,file,_)=Files(disk,recovery);
            var doc=new Manifest(CurrentVersion,game.Id,disk.Digest,captured.Records,location,captured.Level,captured.LevelName);
            var sealedDoc=doc with {Proof=Proof(doc)};
            var bytes=JsonSerializer.SerializeToUtf8Bytes(sealedDoc,Options);
            if (bytes.Length>64<<20) throw new IOException("Placement index exceeds 64 MiB.");
            DiskScene saved;
            if (File.Exists(file))
            {
                var old=ReadSealed(game.Id,file,location,disk.Digest);
                // An unchanged scene can gain fields its older baseline
                // could not encode. Compare every previously stored field
                // before replacing only a verified canonical version.
                bool upgrade=old.Version<CurrentVersion;
                var comparable=doc;
                if (doc.Records.Length==old.Records.Length &&
                    (upgrade || old.Records.Any(Pending)))
                {
                    var records=doc.Records.ToArray();
                    for (int i=0;i<records.Length;++i)
                    {
                        var prior=old.Records[i];
                        bool nodes=old.Version<CurrentVersion || prior.PendingNodes==true;
                        if (!nodes && !NeedsLights(prior)) continue;
                        if (nodes && records[i].PendingNodes!=true || records[i].ExactLights!=prior.ExactLights) upgrade=true;
                        records[i]=records[i] with {PendingNodes=prior.PendingNodes,ExactLights=prior.ExactLights,
                            Members=Array.ConvertAll(records[i].Members,row=>
                                nodes ? row with {NodeData=null} : WithLight(row,null))};
                    }
                    comparable=doc with {Version=old.Version,Records=records};
                }
                var expected=ReferenceEquals(comparable,doc) ? sealedDoc.Proof : Proof(comparable);
                if (old.Level!=doc.Level || Proof(old with {LevelName=doc.LevelName})!=expected)
                    throw new IOException("A different placement index exists. Review "+file);
                if (upgrade)
                {
                    var previous=Convert.ToHexString(SHA256.HashData(JsonSerializer.SerializeToUtf8Bytes(old,Options)));
                    var migrated=SceneStorage.Update(new(file,previous),stream=>stream.Write(bytes),cancel);
                    if (migrated.Warning!=null) throw new IOException(migrated.Warning);
                    saved=migrated.Scene;
                }
                else saved=SceneStorage.Read(file).Scene;
            }
            else
            {
                Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                if (Files(disk,recovery).File!=file) throw new IOException("Project path changed.");
                saved=SceneStorage.Create(file,stream=>stream.Write(bytes),cancel);
            }
            if (!recovery) RetainPrevious(disk,location,file,cancel);
            return saved;
        }
        catch (Exception ex)
        {
            s.Report("Scene saved. Placement metadata unavailable · "+ex.Message,true);
            return null;
        }
    }

    // Retain the current snapshot and its most recent predecessor. Never
    // remove a legacy index, an unknown file or metadata changed by another
    // writer. Interrupted sessions have their own bounded, paired retention.
    private void RetainPrevious(DiskScene disk,string location,string current,CancellationToken cancel)
    {
        string folder=Path.GetDirectoryName(current)!;
        var entries=new DirectoryInfo(folder).EnumerateFiles("*.json")
            .Where(item=>item.Name.Length==69 && item.Name[..64].All(char.IsAsciiHexDigit) &&
                !GameWorkspace.SameFile(item.FullName,current) && !item.Attributes.HasFlag(FileAttributes.ReparsePoint))
            .OrderByDescending(item=>item.LastWriteTimeUtc).Skip(1).ToArray();
        if (entries.Length==0 || !SceneStorage.Matches(disk)) return;
        foreach (var item in entries)
        {
            cancel.ThrowIfCancellationRequested();
            try
            {
                string key=item.Name[..64];
                if (item.FullName!=AssetOperations.Child(folder,item.Name)) continue;
                var stale=ReadSealed(s.Game!.Id,item.FullName,location,key);
                var digest=Convert.ToHexString(SHA256.HashData(JsonSerializer.SerializeToUtf8Bytes(stale,Options)));
                if (SceneStorage.Matches(new(item.FullName,digest))) File.Delete(item.FullName);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException or JsonException)
            {s.Report("Kept an unverified placement index · "+ex.Message,true);}
        }
    }
}
