using System.Text.Json;
using System.Text.Json.Nodes;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed partial class GameWorkspace
{
    internal async Task WithScratchLibrary(Func<GameWorkspace,Task> import)
    {
        string folder=Directory.CreateTempSubdirectory("Cosmic-Asset-").FullName;
        try { await import(new GameWorkspace(folder,Name,Id,true)).ConfigureAwait(false); }
        finally { CleanTemporary(folder); }
    }
}

internal sealed partial class AssetCopy
{
    private IEnumerable<JsonObject> All(string kind)=>Objects(sources,"sources").SelectMany(s=>Rows(s,kind));

    private async Task Replace(ModelChange request)
    {
        var matches=Objects(sources,"sources").Where(s=>Value<string>(s,"file")==request.Source).Take(2).ToArray();
        Require(matches.Length==1,"Choose a source file identifying one model in the current library.");
        var old=matches[0];
        Require(Rows(old,"meshes").Length!=0 || old["componentsOnly"]?.GetValue<bool>()==true,
            "Choose a model containing meshes, cameras or lights.");
        var actor=old["character"]?.AsObject();
        Require(actor==null || request.Meshes is not {Length:>0},
            "An animated model replacement needs its complete actor selection.");
        var rules=request.Bindings ?? [];
        Require(rules.All(r=>r is {Kind:"material" or "mesh",Id:>0} && !string.IsNullOrWhiteSpace(r.Name)),
            "Specify a mesh or material ID and an incoming resource name or binding.");
        var mappings=new Dictionary<ulong,int[]>();
        foreach (var binding in request.Slots ?? [])
        {
            if (binding is not {Mesh:>0,From:{Length:>0}})
                throw new InvalidDataException("Each slots entry needs a mesh ID and a nonempty from array.");
            Require(mappings.TryAdd(binding.Mesh,binding.From),$"Specify only one slot mapping for mesh {binding.Mesh}.");
        }
        var identity=old["model"]?.AsObject();
        uint? scene=request.Scene ?? identity?["scene"]?.GetValue<uint>() ?? old["selectionScene"]?.GetValue<uint>();
        var model=new ModelImport(request.Replacement,Value<int>(recipe,"textureSize"),
            Value<float>(recipe,"chartDensity"),scene,recipe["approximate"]?.GetValue<bool>() ?? false,request.Meshes);
        using var prepared=await ModelSource.Prepare(model.Source,model.TextureSize,model.Approximate,cancel).ConfigureAwait(false);
        notes.AddRange(prepared.Warnings);
        await game.WithScratchLibrary(async scratch=>
        {
            var id=identity==null ? game.Id : Guid.ParseExact(Value<string>(identity,"id"),"N");
            // An explicitly extracted character may have selected just
            // one skin or excluded scenery. Keep that selection on copy.
            var result=actor!=null && (actor["node"]!=null || actor["scenery"]?.GetValue<bool>()!=true)
                ? await ProjectCompiler.ImportCharacter(new(prepared.Path,model.TextureSize,scene,
                    actor["node"]?.GetValue<uint>(),model.Approximate,game.Animation ?? GameAnimation.Default,
                    actor["scenery"]?.GetValue<bool>()==true,model.Density),
                    Path.GetDirectoryName(scratch.Assets)!,cancel).ConfigureAwait(false)
                : await ProjectCompiler.Import(model,prepared.Path,scratch,id,cancel).ConfigureAwait(false);
            if (result.ExitCode!=0)
                throw new InvalidDataException(result.Output.Length>0 ? result.Output : "Replacement import failed.");
            notes.AddRange(result.Output.ReplaceLineEndings("\n").Split('\n').Where(x=>x.StartsWith("Warning: ",StringComparison.Ordinal)));
            var incoming=Rows(Object(scratch.Assets,Project.MaximumRecipeBytes),"sources").Single().DeepClone().AsObject();
            if (identity!=null)
            {
                incoming["model"]=identity.DeepClone();
                if (scene!=null) incoming["model"]!["scene"]=scene.Value;
            }
            else
            {
                incoming.Remove("model");
                if (scene!=null) incoming["selectionScene"]=scene.Value;
            }
            if (old["localLights"] is {} lights) incoming["localLights"]=lights.DeepClone();
            if (prepared.Originals is { } originals)
            {
                if (byPath.ContainsKey(originals.Relative))
                    OriginalModel.Open(game.Root,originals.Converted).Verify(cancel);
                else
                {
                    // Dry run and publication must report identical ownership
                    // and hashes, including each original sidecar.
                    string root=candidate ?? scratch.Root;
                    originals.Stage(root,cancel);
                    foreach (string part in originals.Files)
                    {
                        string key=originals.Relative+"/"+part;
                        using var data=Read(Path.Combine(root,key),long.MaxValue);
                        Require(writes.TryAdd(key,BuiltGame.Hash(data,cancel)),"Duplicate original file "+part);
                        added.Add(key);
                    }
                }
            }
            var animated=actor==null ? [] : AnimatedBindings(old,incoming,scratch);
            var folder=Path.GetDirectoryName(scratch.Assets)!;
            var accepted=ProjectInspection.Source(assets,Value<string>(old,"file"));
            ModelInputs.Upgrade(accepted,JsonSerializer.SerializeToElement(old),cancel).Apply(old);
            var current=ModelInputs.Incoming(ProjectInspection.Source(folder,Value<string>(incoming,"file")),
                JsonSerializer.SerializeToElement(incoming),JsonSerializer.SerializeToElement(old),cancel);
            StageSource(folder,incoming);
            Bind(old,incoming,rules,mappings,animated,current);
            if (old.Parent==sources)
            {
                // A retained subset may no longer use geometry, animation,
                // or an environment that moved to the replacement.
                string relative=Path.GetRelativePath(game.Root,accepted).Replace('\\','/');
                var digest=byPath[relative].Sha256 ?? throw new InvalidDataException("Missing retained source digest.");
                var inputs=ModelInputs.Dependencies(accepted,JsonSerializer.SerializeToElement(old),cancel);
                old["dependencies"]=JsonSerializer.SerializeToNode(inputs);
                old["dependencySourceSha256"]=digest.ToLowerInvariant();
            }
        }).ConfigureAwait(false);
    }

    // A mesh selector identifies geometry. Several skins and a rigid
    // prop can use that geometry independently, including a prop that
    // also occurs in the scenery. Match animated rows by the actual
    // source-local rig layout before resolving static rows by name.
    private Dictionary<JsonObject,ulong> AnimatedBindings(JsonObject old,JsonObject incoming,GameWorkspace scratch)
    {
        Require(incoming["character"]!=null,"The replacement lost its skeleton or animation.");
        string scene=Path.Combine(scratch.Root,"Inspection.scene.json");
        File.WriteAllText(scene,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        CharacterInfo Describe(string recipe)
        {
            cancel.ThrowIfCancellationRequested();
            using var project=Project.OpenCharacter(game.Id,scene,recipe,null,
                motionLimitBytes:(ulong)(game.Animation ?? GameAnimation.Default).MotionMiB<<20);
            return project.Character ?? throw new InvalidDataException("Missing animation metadata.");
        }
        var previous=Describe(game.Assets);
        var replacement=Describe(scratch.Assets);
        var saved=Rows(old,"meshes");
        var rows=Rows(incoming,"meshes");
        var actor=old["character"]!.AsObject();
        var key=Value<int>(actor,"parts")==0 ? actor["firstTrack"] : saved[0]["id"];
        var before=previous.SourceFor(Id(key)) ??
            throw new InvalidDataException("Missing the selected model's animation source.");
        var after=replacement.Sources.Single();
        Require(before.SkeletonDigest==after.SkeletonDigest && before.Parts==after.Parts,
            "The replacement changed the model skeleton or animated part count.");
        Require(before.Clips==after.Clips,"The replacement changed the animation clip count.");
        static IEnumerable<(uint,int)> Tracks(CharacterInfo rig,CharacterSource source) =>
            rig.TransformTracks.Where(t=>source.ContainsNode((int)t.RigNode))
                .Select(t=>(t.SourceNode,(int)t.RigNode-source.FirstNode));
        Require(Tracks(previous,before).SequenceEqual(Tracks(replacement,after)),
            "The replacement changed an animated camera or light controller.");
        int revised=0;
        for (int i=0;i<before.Clips;i++)
        {
            var action=previous.ClipReference(before.FirstClip+i);
            var target=replacement.ClipReference(after.FirstClip+i);
            Require(replacement.ResolveClip(action with {SourceMesh=target.SourceMesh})==after.FirstClip+i,
                "The replacement reordered animation clips.");
            if (action.Digest!=target.Digest) revised++;
        }
        var result=new Dictionary<JsonObject,ulong>();
        var owners=new Dictionary<ulong,ulong>{{0,0}};
        for (int i=0;i<before.Parts;i++)
        {
            var a=previous.Parts[before.FirstPart+i];
            var b=replacement.Parts[after.FirstPart+i];
            Require(a.Mesh==Id(saved[i]["id"]) && b.Mesh==Id(rows[i]["id"]) &&
                a.SourceNode==b.SourceNode && a.RigNode-before.FirstNode==b.RigNode-after.FirstNode &&
                owners.TryGetValue(b.ParentMesh,out var parent) && parent==a.ParentMesh,
                $"The replacement changed the node or parent of animated mesh {a.Mesh}.");
            owners.Add(b.Mesh,a.Mesh);
            result.Add(rows[i],a.Mesh);
        }
        notes.Add($"Preserved {result.Count} animated mesh IDs, the skeleton and {before.Clips} clip slots.");
        if (revised!=0) notes.Add($"Replaced keyframes for {revised} uniquely named actions. Review existing saves.");
        return result;
    }

    private void StageSource(string folder,JsonObject incoming)
    {
        string file=Value<string>(incoming,"file");
        string relative=file[..(file.LastIndexOf('/')+1)];
        string digest=HashFile(ProjectInspection.Source(folder,file),ModelInputs.MaximumSource);
        string prefix="Revisions/"+digest[..24],revision=prefix;
        int sequence=0;
        while (Exists(Path.Combine(assets,revision))) revision=prefix+"-"+(++sequence);
        void Copy(string name)
        {
            string path=ProjectInspection.Source(folder,name);
            string key="Assets/"+revision+"/"+name[relative.Length..];
            using var input=Read(path,ModelInputs.MaximumSource);
            using var output=Create(key);
            var sha=BuiltGame.Hash(input,cancel,output);
            Require(writes.TryAdd(key,sha),"Duplicate replacement file "+name);
            added.Add(key);
            output?.Flush(true);
        }
        FileStream? Create(string key)
        {
            if (candidate==null) return null;
            string path=Path.Combine(candidate,key);
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            DirectoryPath(Path.GetDirectoryName(path)!);
            return new(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
        }
        Copy(file);
        if (incoming["dependencies"] is JsonArray dependencies)
            foreach (var dep in dependencies) Copy(relative+dep!.GetValue<string>());
        incoming["file"]=revision+"/"+file[relative.Length..];
    }

    private static string? Identity(JsonObject row)
    {
        if (row["binding"] is {} binding) return "binding:"+binding.GetValue<string>();
        if (row["select"]==null) return "default";
        return row["select"]!.AsValue().TryGetValue(out string? name) ? "name:"+name : null;
    }

    private void Bind(JsonObject old,JsonObject incoming,ModelBinding[] rules,Dictionary<ulong,int[]> mappings,
        Dictionary<JsonObject,ulong> animated,ModelInputs.BindingUpgrade current)
    {
        var materials=new Dictionary<ulong,ulong>();
        Dictionary<ulong,JsonObject> Assign(string kind,ulong last)
        {
            string key=kind=="mesh" ? "meshes" : "materials";
            var previous=Rows(old,key).ToDictionary(row=>Id(row["id"]));
            var rows=Rows(incoming,key);
            var fixedIds=new Dictionary<JsonObject,ulong>();
            foreach (var rule in rules.Where(r=>r.Kind==kind))
            {
                var matches=rows.Where(r=>Value<string>(r,"name")==rule.Name ||
                    r["binding"]?.GetValue<string>()==rule.Name).ToArray();
                Require(matches.Length==1 && previous.ContainsKey(rule.Id) && fixedIds.TryAdd(matches[0],rule.Id),
                    $"Invalid or ambiguous {kind} mapping {rule.Id} to {rule.Name}.");
            }
            // Explicit mappings name the freshly discovered binding.
            // Compare stable variant roles after resolving those rules.
            if (kind=="material") current.Apply(incoming);
            if (kind=="mesh")
                foreach (var (row,id) in animated)
                {
                    Require(!fixedIds.TryGetValue(row,out ulong requested) || requested==id,
                        $"An explicit mapping would move animated mesh {id} to a different node.");
                    fixedIds[row]=id;
                }
            var reserved=fixedIds.Values.ToHashSet();
            Require(reserved.Count==fixedIds.Count,"A saved resource cannot be assigned twice.");
            var identities=previous.Where(pair=>!reserved.Contains(pair.Key) && Identity(pair.Value)!=null)
                .ToLookup(pair=>Identity(pair.Value),pair=>pair.Key,StringComparer.Ordinal);
            foreach (var row in rows)
            {
                cancel.ThrowIfCancellationRequested();
                ulong local=Id(row["id"]);
                if (!fixedIds.TryGetValue(row,out ulong id) && Identity(row) is {} match)
                {
                    var choices=identities[match].ToArray();
                    Require(choices.Length<=1,"Declare a binding for the ambiguous "+kind+" "+match);
                    if (choices.Length==1) id=choices[0];
                }
                JsonObject? original=null;
                if (id!=0)
                {
                    if (!previous.Remove(id,out original))
                        throw new InvalidDataException($"Saved {kind} {id} would bind more than once.");
                    row["name"]=Value<string>(original,"name");
                    if (original["surface"] is {} profile) row["surface"]=profile.DeepClone();
                }
                else id=checked(++last);
                row["id"]=Key(id);
                if (kind=="material") materials.Add(local,id);
                else
                {
                    ulong[] next=Values(row,"materials").Select(i=>materials[Id(i)]).ToArray();
                    if (original!=null)
                    {
                        ulong[] prior=Values(original,"materials").Select(Id).ToArray();
                        mappings.Remove(id,out var from);
                        var layout=MapSlots(id,prior,next,from,original,row);
                        slots.Add(id,layout);
                        next=layout.Current;
                    }
                    row["materials"]=ArrayOf(next);
                }
            }
            return previous;
        }
        var keep=Assign("material",LastMaterial());
        // Mesh and transform target IDs must stay disjoint. A replacement
        // keeps its previous controller range, even if it adds geometry.
        ulong last=All("meshes").Select(r=>Id(r["id"])).DefaultIfEmpty().Max();
        foreach (var source in Objects(sources,"sources"))
            if (source["character"] is JsonObject actor && actor["tracks"] is {} tracks)
                last=Math.Max(last,checked(Id(actor["firstTrack"])+(tracks.GetValue<ulong>()-1)));
        var removed=Assign("mesh",last);
        if (incoming["character"] is JsonObject animation && animation["tracks"] is {} count)
        {
            if (old["character"]?["firstTrack"] is {} existing) animation["firstTrack"]=existing.DeepClone();
            else
            {
                ulong highest=Math.Max(last,Rows(incoming,"meshes").Select(r=>Id(r["id"])).DefaultIfEmpty().Max());
                Require(ulong.MaxValue-highest>=count.GetValue<ulong>(),"No controller IDs available.");
                animation["firstTrack"]=Key(highest+1);
            }
        }
        Require(removed.Count==0,"Map these lost mesh IDs explicitly. "+string.Join(", ",removed.Keys));
        Require(mappings.Count==0,"Slot mappings refer to unknown mesh IDs. "+string.Join(", ",mappings.Keys));
        // A scratch import has its own ID space. Preserve the selected
        // light across revisions, including when a source is renamed.
        bool retainSky=old["imageLight"]!=null && incoming["imageLight"]==null;
        if (incoming["imageLight"]!=null)
        {
            if (old["imageLight"] is {} prior) incoming["imageLight"]=prior.DeepClone();
            else
            {
                ulong highest=0;
                foreach (var source in sources)
                    if (source?["imageLight"] is {} light) highest=Math.Max(highest,Id(light));
                incoming["imageLight"]=checked(highest+1).ToString(System.Globalization.CultureInfo.InvariantCulture);
            }
        }
        int index=sources.IndexOf(old);
        sources[index]=incoming;
        if (keep.Count!=0 || retainSky)
        {
            if (retainSky)
            {
                if (old["model"]?["scene"] is {} selected) old["selectionScene"]=selected.DeepClone();
                notes.Add("Retained the previous image light for existing scene bindings.");
            }
            else old.Remove("imageLight");
            old["meshes"]=new JsonArray();
            old.Remove("model");
            old.Remove("character");
            old.Remove("localLights");
            // A retained projection is now an ordinary material selection.
            // Keep a component-only row only for an environment with no materials.
            if (keep.Count==0) old["componentsOnly"]=true;
            else old.Remove("componentsOnly");
            if (!retainSky) old.Remove("selectionScene");
            old["materials"]=new JsonArray(keep.Values.Select(m=>m.DeepClone()).ToArray());
            sources.Insert(index+1,old);
            if (keep.Count!=0) notes.Add("Retained materials from the previous source. "+string.Join(", ",keep.Keys));
        }
    }

    private SlotChange MapSlots(ulong mesh,ulong[] prior,ulong[] incoming,int[]? explicitMapping,
        JsonObject previous,JsonObject replacement)
    {
        if (explicitMapping!=null)
        {
            Require(explicitMapping.Length==incoming.Length && explicitMapping.All(i=>i>=-1 && i<prior.Length) &&
                explicitMapping.Where(i=>i>=0).Distinct().Count()==explicitMapping.Count(i=>i>=0),
                $"Mesh {mesh} needs one distinct old slot or -1 per incoming primitive.");
            return new(mesh,prior,incoming,explicitMapping);
        }
        // Reserve exact roles before applying the historical material
        // occurrence rule to changed or previously untracked primitives.
        string?[]? Roles(JsonObject row,int count)
        {
            if (row["slotBindings"] is not JsonArray values) return null;
            Require(values.Count==count,"Inconsistent primitive bindings.");
            return values.Select(value=>value?.GetValue<string>()).ToArray();
        }
        var before=Roles(previous,prior.Length);
        var after=Roles(replacement,incoming.Length);
        var matched=Enumerable.Repeat(-1,prior.Length).ToArray();
        var used=new bool[incoming.Length];
        if (before!=null && after!=null)
        {
            var old=Enumerable.Range(0,prior.Length).Where(i=>before[i]!=null).ToLookup(i=>(prior[i],before[i]));
            var candidates=Enumerable.Range(0,incoming.Length).Where(i=>after[i]!=null).ToLookup(i=>(incoming[i],after[i]));
            foreach (var group in old)
            {
                if (group.Count()!=1 || candidates[group.Key].Count()!=1) continue;
                int next=candidates[group.Key].Single();
                matched[group.Single()]=next;
                used[next]=true;
            }
        }
        var indices=Enumerable.Range(0,incoming.Length).Where(i=>!used[i]).GroupBy(i=>incoming[i])
            .ToDictionary(g=>g.Key,g=>new Queue<int>(g));
        var ambiguous=new List<(int[],bool)>();
        foreach (var group in Enumerable.Range(0,prior.Length).Where(i=>matched[i]<0).GroupBy(i=>prior[i]))
        {
            if (!indices.TryGetValue(group.Key,out var queue)) continue;
            if (group.Count()>1 || queue.Count>1) ambiguous.Add((group.ToArray(),queue.Count>group.Count()));
            foreach (int i in group)
                if (queue.TryDequeue(out int j)) { matched[i]=j; used[j]=true; }
        }
        var from=Enumerable.Range(0,prior.Length).Where(i=>matched[i]>=0).ToList();
        var order=from.Select(i=>matched[i]).ToList();
        if (from.Count!=prior.Length)
            notes.Add($"Mesh {mesh} loses {prior.Length-from.Count} slots. Check removed assignments or provide an explicit slot mapping.");
        if (ambiguous.Count!=0)
            notes.Add($"Mesh {mesh} repeats a material. Check primitive order or provide an explicit slot mapping.");
        for (int i=0;i<incoming.Length;i++) if (!used[i]) { order.Add(i); from.Add(-1); }
        if (after!=null) replacement["slotBindings"]=JsonSerializer.SerializeToNode(order.Select(i=>after[i]));
        return new(mesh,prior,order.Select(i=>incoming[i]).ToArray(),from.ToArray()){Repeated=ambiguous.ToArray()};
    }

    private ulong LastMaterial()=>Math.Max(All("materials").Select(r=>Id(r["id"])).DefaultIfEmpty().Max(),
        recipe["lastMaterial"]==null ? 0 : Id(recipe["lastMaterial"]));

    private void Retire(VariantChange request)
    {
        Require(request.Material!=request.ReplaceWith && All("materials").Any(m=>Id(m["id"])==request.ReplaceWith),
            "Choose a different live material to replace the retired variant.");
        var entry=Objects(sources,"sources").SingleOrDefault(x=>Rows(x,"materials").Any(m=>Id(m["id"])==request.Material))
            ?? throw new InvalidDataException("No material to retire.");
        string file=Value<string>(entry,"file");
        var parts=file.Split('/');
        Require(parts is ["Materials",_,_,"Surface.gltf"] && Guid.TryParseExact(parts[1],"N",out _) &&
            Guid.TryParseExact(parts[2],"N",out _) && Rows(entry,"meshes").Length==0,
            "Retire only variants of a published graph.");
        string graphFile=file[..^"Surface.gltf".Length]+"Surface.cosmat";
        string path=ProjectInspection.Source(assets,graphFile);
        var graph=Object(path,GraphLimit);
        var surface=Object(ProjectInspection.Source(assets,file),GraphLimit);
        var instances=Values(graph,"instances");
        var rows=Values(entry,"materials");
        var layers=Values(surface,"materials");
        Require(surface["extras"]?["graph"]?.GetValue<string>()==HashFile(path,GraphLimit) &&
            Value<Guid>(graph,"id").ToString("N")==parts[1] &&
            layers.Count==rows.Count && instances.Count==rows.Count,
            "The graph, bake and material list do not match.");
        int index=-1;
        for (int i=0;i<rows.Count;i++)
        {
            var row=rows[i] as JsonObject ?? throw new InvalidDataException($"Invalid graph material at index {i}.");
            ulong id=Id(row["id"]);
            Require(Id(instances[i]?["material"])==id && Value<int>(row,"select")==i,
                "Verify graph instance order before retiring variants.");
            if (id==request.Material) index=i;
        }
        Require(index>0,"The base instance must remain in the graph.");
        recipe["lastMaterial"]=Key(LastMaterial());
        instances.RemoveAt(index);
        layers.RemoveAt(index);
        rows.RemoveAt(index);
        for (int i=index;i<rows.Count;i++) rows[i]!["select"]=i;
        WriteJson("Assets/"+graphFile,graph);
        surface["extras"]!["graph"]=writes["Assets/"+graphFile];
        WriteJson("Assets/"+file,surface);
        entry.Remove("dependencySourceSha256");
        entry.Remove("dependencies");
        notes.Add($"Retire variant {request.Material} and remap uses to {request.ReplaceWith}. Existing bake files remain in the copy.");
    }
}
