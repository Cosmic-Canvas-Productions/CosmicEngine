using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

// All transformations read their inputs in order and run against a private
// copy. No project assembly is loaded to decide which fields are assets.
internal sealed record ModelBinding(string Kind,ulong Id,string Name);
internal sealed record SlotBinding(ulong Mesh,int[] From);
internal sealed record ModelChange(string Source,string Replacement,ModelBinding[]? Bindings=null,
    string[]? Meshes=null,uint? Scene=null,SlotBinding[]? Slots=null);
internal sealed record VariantChange(ulong Material,ulong ReplaceWith);
internal sealed record AssetFieldRule(ulong Script,uint Field,bool Material);
internal sealed record AssetChange(int CosmicAssetChange,ModelChange? Model=null,VariantChange? Retire=null,
    AssetFieldRule[]? Fields=null);

internal sealed record SlotChange(ulong Mesh,ulong[] Previous,ulong[] Current,int[] From)
{
    // Computed once per mesh for reviewing overrides in every saved instance.
    internal (int[] PreviousSlots,bool AddsSlot)[] Repeated { get; init; }=[];
}
internal sealed record AssetReferenceChange(string File,string Object,string Name,string Kind,string Before,string After);
internal sealed record AssetCopyPlan(string Source,string Destination,Guid ProjectId,string Name,
    string SourceDigest,string Generator,string Importer,long CopyBytes,string[] RetainedAtSource,
    AssetChange Change,string RevisionDigest,string[] Files,SlotChange[] Slots,AssetReferenceChange[] References,
    string[] Conflicts,string[] Notes)
{
    internal string Id=>Digest(this);
}

internal sealed partial class AssetCopy
{
    private readonly CancellationToken cancel;
    private readonly ProjectInspection project;
    private readonly ProjectInventory files;
    private readonly Dictionary<string,ProjectInventory.Entry> byPath;
    private readonly GameWorkspace game;
    private readonly string target,assets;
    private readonly JsonObject recipe;
    private readonly JsonArray sources;
    private readonly AssetChange change;
    private readonly Dictionary<ulong,SlotChange> slots=[];
    private readonly Dictionary<(ulong,uint),bool> fields=[];
    private readonly HashSet<string> conflicts=new(StringComparer.Ordinal);
    private readonly List<AssetReferenceChange> references=[];
    private readonly List<string> notes=[];
    private readonly Dictionary<string,string> writes=new(Paths);
    private readonly HashSet<string> added=new(Paths);
    private readonly string? candidate;
    private const int GraphLimit=8<<20;

    internal static AssetChange ReadChange(string file)
    {
        file=Path.GetFullPath(file);
        var request=Decode<AssetChange>(Bytes(file,1<<20));
        if (request.Model is {} model)
        {
            Require(!string.IsNullOrWhiteSpace(model.Replacement),"Choose a replacement model file.");
            request=request with {Model=model with {Replacement=Path.GetFullPath(model.Replacement,Path.GetDirectoryName(file)!)}};
        }
        return request;
    }

    private static JsonObject Object(string path,int limit)=>JsonNode.Parse(Bytes(path,limit),
        documentOptions:new(){MaxDepth=48,AllowDuplicateProperties=false}) as JsonObject ??
        throw new InvalidDataException("Expected a JSON object in "+path);
    private static T Value<T>(JsonObject item,string key) where T:notnull=>
        item[key] is JsonValue scalar && scalar.TryGetValue<T>(out var value) && value!=null ? value :
        throw new InvalidDataException($"Missing or invalid {key} value.");
    private static JsonArray Values(JsonObject item,string key)=>
        item[key] as JsonArray ?? throw new InvalidDataException($"Missing or invalid {key} array.");
    private static IEnumerable<JsonObject> Objects(JsonArray items,string key)
    {
        for (int i=0;i<items.Count;i++)
            yield return items[i] as JsonObject ?? throw new InvalidDataException($"Expected an object at {key}[{i}].");
    }
    private static ulong Id(JsonNode? node)
    {
        var value=node?.GetValue<string>();
        Require(ulong.TryParse(value,NumberStyles.None,CultureInfo.InvariantCulture,out ulong number) &&
            number!=0 && value==number.ToString(CultureInfo.InvariantCulture),"Invalid asset ID.");
        return number;
    }
    private static string Key(ulong id)=>id.ToString(CultureInfo.InvariantCulture);
    private static JsonArray ArrayOf(IEnumerable<ulong> ids)=>
        new(ids.Select(id=>(JsonNode?)JsonValue.Create(Key(id))).ToArray());
    private static JsonObject[] Rows(JsonObject item,string key)=>
        Objects(Values(item,key),key).ToArray();

    private AssetCopy(string source,string destination,AssetChange request,bool publish,CancellationToken cancel)
    {
        this.cancel=cancel;
        Require(request.CosmicAssetChange==1 && (request.Model!=null || request.Retire!=null),
            "An asset change needs a model replacement or a material to retire.");
        project=ProjectInspection.Inspect(source);
        game=GameWorkspace.Open(project.Root);
        Require(game.EditableLibrary,"Choose an editable library project.");
        target=CopyUpgrade.NewDestination(destination,game.Root,DirectoryPath(GameWorkspace.RuntimeRoot));
        assets=Path.GetDirectoryName(game.Assets)!;
        files=new ProjectInventory(game.Root,cancel);
        byPath=files.Entries.ToDictionary(e=>e.Relative,Paths);
        recipe=Object(game.Assets,Project.MaximumRecipeBytes);
        sources=Values(recipe,"sources");
        change=request;
        foreach (var field in request.Fields ?? [])
            Require(field is {Script:>0,Field:>0} && fields.TryAdd((field.Script,field.Field),field.Material),
                "Use one field rule per script and field.");
        if (publish) candidate=Path.Combine(Path.GetDirectoryName(target)!,".cosmic-assets-"+Guid.NewGuid().ToString("N"));
    }

    private void Write(string relative,byte[] content,bool isNew=false)
    {
        cancel.ThrowIfCancellationRequested();
        Require(writes.TryAdd(relative,Hash(content)),"An asset was written twice. "+relative);
        if (isNew) added.Add(relative);
        if (candidate==null) return;
        string path=Path.Combine(candidate,relative);
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        DirectoryPath(Path.GetDirectoryName(path)!);
        if (!isNew) Regular(path);
        using var stream=new FileStream(path,isNew ? FileMode.CreateNew : FileMode.Truncate,FileAccess.Write,FileShare.None);
        stream.Write(content);
        stream.Flush(true);
    }

    private void WriteJson(string file,JsonObject value,bool isNew=false,int limit=GraphLimit)
    {
        var bytes=JsonSerializer.SerializeToUtf8Bytes(value,Json);
        Require(bytes.Length<=limit,$"The revised asset document exceeds {limit>>20} MiB.");
        Write(file,bytes,isNew);
    }

    private async Task<AssetCopyPlan> Prepare()
    {
        if (change.Model is {} replacement) await Replace(replacement).ConfigureAwait(false);
        if (change.Retire is {} variant) Retire(variant);
        WriteJson("Assets/Game.library.json",recipe,limit:Project.MaximumRecipeBytes);
        if (recipe["lastMaterial"]!=null && project.Version is {} pin &&
            !pin.Requirements.Required.Contains("retired-material-ids"))
        {
            var required=pin.Requirements.Required.Append("retired-material-ids").Order(StringComparer.Ordinal).ToArray();
            var updated=pin with {Requirements=pin.Requirements with {Required=required,
                Optional=pin.Requirements.Optional.Except(required).ToArray()}};
            Write(ProjectVersion.FileName,JsonSerializer.SerializeToUtf8Bytes(updated,Json));
        }
        Documents();
        notes.Add("This plan covers stored scene, level and prefab references. Review IDs or numeric slot positions in custom code, external saves and data files separately.");
        var importer=Path.Combine(GameWorkspace.ToolDirectory,OperatingSystem.IsWindows() ? "CosmicImport.exe" : "CosmicImport");
        return new(game.Root,target,game.Id,game.Name,files.Fingerprint,HashFile(typeof(GameWorkspace).Assembly.Location),
            HashFile(importer),files.Total,files.Retained,change,Digest(writes.OrderBy(p=>p.Key,StringComparer.Ordinal).ToArray()),
            writes.Keys.Order(StringComparer.Ordinal).ToArray(),slots.Values.ToArray(),references.ToArray(),conflicts.Order(StringComparer.Ordinal).ToArray(),notes.ToArray());
    }

    internal static Task<AssetCopyPlan> Review(string source,string destination,AssetChange request,CancellationToken cancel)=>
        Task.Run(()=>new AssetCopy(source,destination,request,false,cancel).Prepare(),cancel);

    internal static Task<string> Publish(string source,string destination,AssetChange request,string confirmation,CancellationToken cancel)=>
        Task.Run(async ()=>
        {
            Require(IsDigest(confirmation),"Supply the exact reviewed asset change ID.");
            var prior=await Review(source,destination,request,cancel).ConfigureAwait(false);
            Require(prior.Id==confirmation,"The reviewed project, replacement or destination changed. Review it again.");
            Require(prior.Conflicts.Length==0,"Resolve these references before copying. "+string.Join(" ",prior.Conflicts));
            var job=new AssetCopy(source,destination,request,true,cancel);
            return await job.Install(confirmation).ConfigureAwait(false);
        },cancel);

    private async Task<string> Install(string confirmation)
    {
        string stage=candidate!;
        files.CopyTo(stage,cancel,includeMetadata:true);
        try
        {
            var next=await Prepare().ConfigureAwait(false);
            Require(next.Id==confirmation,"Replacement or project changed while staging the copy.");
            var revised=ProjectInspection.Inspect(stage);
            Require(revised.Id==project.Id && revised.Name==project.Name && revised.Content==project.Content &&
                revised.Levels==project.Levels && revised.Prefabs==project.Prefabs,"Revised project lost authored metadata.");
            await GameWorkspace.Open(stage).CheckLibraryCopy(files,project.Prefabs,cancel).ConfigureAwait(false);
            var result=new ProjectInventory(stage,cancel);
            var expected=files.Entries.ToDictionary(file=>file.Relative,Paths);
            var folders=added.SelectMany(name=>Parents(name)).ToHashSet(Paths);
            var remaining=writes.Keys.ToHashSet(Paths);
            foreach (var file in result.Entries)
            {
                if (expected.Remove(file.Relative,out var old) && old==file && !writes.ContainsKey(file.Relative)) continue;
                if (file.Directory && folders.Contains(file.Relative)) continue;
                Require(remaining.Remove(file.Relative) && writes[file.Relative].Equals(file.Sha256,StringComparison.OrdinalIgnoreCase),
                    "Unreviewed change to "+file.Relative);
            }
            Require(expected.Count==0 && remaining.Count==0,"A reviewed file is missing from the copy.");
            Require(new ProjectInventory(game.Root,cancel).Fingerprint==files.Fingerprint,
                "The source project changed during migration.");
            cancel.ThrowIfCancellationRequested();
            DirectoryPath(Path.GetDirectoryName(target)!);
            DirectoryPath(stage);
            Directory.Move(stage,target);
            return Path.Combine(target,GameWorkspace.FileName);
        }
        catch (Exception ex) when (ex is not OperationCanceledException)
        {
            throw new IOException($"{ex.Message} Inspect the unpublished copy at {stage}",ex);
        }
    }

    private static IEnumerable<string> Parents(string path)
    {
        int slash;
        while ((slash=path.LastIndexOf('/'))>0) yield return path=path[..slash];
    }

    private void Documents()
    {
        string? Scene(string relative,string? pinned=null)
        {
            var next=UpdateDocument(relative,pinned);
            Placements(relative);
            return next;
        }
        Scene("Assets/Game.scene.json");
        if (LevelLibrary.Discover(assets) is {} index)
        {
            var levels=index.Levels.Select(entry=>index.Get(entry.Id)).ToArray();
            bool revised=false;
            for (int i=0;i<levels.Length;i++)
            {
                var old=levels[i];
                var next=Scene($"Assets/{LevelLibrary.Folder}/{LevelLibrary.Leaf(old.Id)}",old.Sha256);
                if (next==null || old.Sha256==null) continue;
                levels[i]=old with {Sha256=next.ToLowerInvariant()};
                revised=true;
            }
            if (revised) Write("Assets/"+LevelLibrary.Manifest,LevelLibrary.Encode(assets,levels,index).Bytes);
        }
        foreach (var file in files.Entries)
            if (GameWorkspace.IsNamedScene(file)) Scene(file.Relative);
        string prefix=Path.GetRelativePath(game.Root,game.Prefabs).Replace('\\','/')+"/";
        foreach (var file in files.Entries)
            if (!file.Directory && file.Relative.StartsWith(prefix,StringComparison.OrdinalIgnoreCase) &&
                !file.Relative.AsSpan(prefix.Length).Contains('/') && file.Relative.EndsWith(".cosmicprefab",StringComparison.OrdinalIgnoreCase))
                UpdateDocument(file.Relative,null);
    }

    private string? UpdateDocument(string relative,string? pinned)
    {
        try { return MigrateDocument(relative,pinned); }
        catch (Exception error) when (error is JsonException or InvalidDataException or InvalidOperationException or FormatException)
        {
            throw new InvalidDataException($"Cannot revise {relative}. {error.Message}",error);
        }
    }

    private string? MigrateDocument(string relative,string? pinned)
    {
        cancel.ThrowIfCancellationRequested();
        string path=Path.Combine(game.Root,relative);
        if (pinned!=null)
            Require(HashFile(path).Equals(pinned,StringComparison.OrdinalIgnoreCase),relative+" changed since the level index was written.");
        var doc=Object(path,Project.MaximumSceneBytes);
        bool changed=false;
        foreach (var obj in Objects(Values(doc,"objects"),"objects"))
        {
            cancel.ThrowIfCancellationRequested();
            string id=Key(Id(obj["id"])),name=Value<string>(obj,"name");
            void Note(string kind,string oldValue,string newValue)
            {
                if (oldValue==newValue) return;
                references.Add(new(relative,id,name,kind,oldValue,newValue));
                changed=true;
            }
            if (obj.ContainsKey("mesh"))
            {
                var mesh=obj["mesh"] as JsonObject ?? throw new InvalidDataException($"Invalid mesh on object {id}.");
                var old=Values(mesh,"materials").Select(Id).ToArray();
                ulong key=Id(mesh["asset"]);
                var next=Materials(key,old,relative,id);
                if (!next.SequenceEqual(old))
                {
                    Note("mesh "+key,string.Join(",",old),string.Join(",",next));
                    mesh["materials"]=ArrayOf(next);
                }
            }

            if (change.Retire is not {} remap || !obj.ContainsKey("scriptFields")) continue;
            foreach (var field in Objects(Values(obj,"scriptFields"),"scriptFields"))
            {
                if (Value<string>(field,"type")!="text" ||
                    Value<string>(field,"value")!=Key(remap.Material)) continue;
                ulong script=Id(field["script"]);
                uint fieldId=Value<uint>(field,"id");
                if (!MaterialField(relative,id,script,fieldId)) continue;
                field["value"]=Key(remap.ReplaceWith);
                Note($"script {script} field {fieldId}",Key(remap.Material),Key(remap.ReplaceWith));
            }
        }
        if (!changed) return null;
        byte[] encoded=JsonSerializer.SerializeToUtf8Bytes(doc);
        Require(encoded.Length<=Project.MaximumSceneBytes,"The migrated document exceeds the scene budget. "+relative);
        Write(relative,encoded);
        return writes[relative];
    }
}
