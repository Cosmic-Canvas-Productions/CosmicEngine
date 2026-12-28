using System.Security.Cryptography;
using System.Text.Json;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed record SourceIssue(uint Index,string Path,string Problem);
internal sealed record SourceTransfer(string Source,string Destination,string Journal,LibraryPublication Library,
    string[] Archived,string[] Preserved);

internal sealed class AssetOperations(Session s)
{
    internal bool Editable=>s.Game?.EditableLibrary==true && s.Project.HasLibrary &&
        !s.State.Playing && s.Ready && !s.Writing && s.Extensions?.Safe!=true;
    private GameWorkspace RequireGame()=>Editable ? s.Game! :
        throw new InvalidOperationException("Open a trusted editable library and stop Play first.");

    internal Task<DecodedImport> Decode(ModelWorker worker,string path,IReadOnlyDictionary<string,string> settings,
        CancellationToken cancel,DecoderRecipe? retained=null)
    {
        var game=RequireGame();
        return s.Activity.Run("Decode "+(retained?.Name ?? Path.GetFileName(path)),job=>Task.Run(async ()=>
        {
            job.Update("Isolated model importer · "+worker.Label);
            using var storage=s.Activity.Budget.Reserve(game.Assets,checked(new FileInfo(path).Length+worker.Decoder.OutputBytes+(1L<<20)));
            return await DecodedImport.Prepare(game,worker,path,settings,job.Token,retained).ConfigureAwait(false);
        },job.Token),cancel,target:game.Assets,exclusive:true,summary:x=>x.Summary);
    }

    internal async Task<ModelPublished?> Import(ModelSelection source,string name,Func<ModelReview,Task<bool>>? approve,
        CancellationToken cancel,DecodedImport? decoded=null)
    {
        var game=RequireGame();
        if (decoded!=null && decoded.Model!=source.Source) throw new InvalidOperationException("The selected conversion changed.");
        string revision=s.Tools.Status().Revision;
        var outcome=await s.Activity.Run<ModelPublished?>("Import "+name,async job=>
        {
            job.Update("Staging geometry, materials and dependencies");
            // Only the native importer knows which files this new selection
            // consumes. Its private staging folder owns those bytes until
            // acceptance, and the final move stays on the project volume.
            using var storage=s.Activity.Budget.Reserve(game.Assets,checked(new FileInfo(source.Source).Length+(16L<<20)));
            using var draft=await game.PrepareModel(s.Tools,revision,name,source,job.Token);
            if (approve!=null)
            {
                job.Update("Waiting for import review");
                if (!await approve(draft.Review)) {job.Cancel();job.Token.ThrowIfCancellationRequested();}
            }
            job.Token.ThrowIfCancellationRequested();
            job.Update("Verifying input fingerprints");
            return await draft.Accept(draft.Review.Digest,job.Token,()=>
            {
                decoded?.Publish(job.Token);
                job.Committing("Publishing the source and library");
            });
        },cancel,target:game.Assets,exclusive:true,revision:revision,
            summary:x=>$"Accepted {x!.Model.Meshes} meshes · {x.Model.Materials} material{(x.Model.Materials==1 ? "" : "s")} · "+
                $"{x.Model.Warnings.Count} warning{(x.Model.Warnings.Count==1 ? "" : "s")}");
        s.Refresh();
        if (outcome!=null && decoded==null)
        {
            var model=s.Project.ModelAt(outcome.Model.Index);
            ModelSourceLink.Record(s,model.Id,s.Project.SourceAt(model.File).Path,source.Source);
        }
        if (outcome?.Warning is { } warning) s.Report(warning,true);
        return outcome;
    }

    internal async Task Reload(CancellationToken cancel)
    {
        var revision=s.Tools.Status().Revision;
        bool preview=s.State.Playing;
        await s.Activity.Run(preview ? "Preview artwork" : "Reimport assets",async job=>
        {
            job.Update("Reading and validating sources");
            return await s.Tools.ReloadAssets(revision,job.Token);
        },cancel,target:s.Game?.Assets ?? s.Options.Library ?? s.Options.Catalog,exclusive:true,revision:revision);
        s.Refresh();
        if (preview)
            s.Report("Previewing the new artwork until Stop. Reimport in Edit to use it in the project.");
        else if (s.Project.HasLibrary)
        {
            var info=s.Project.Library;
            s.Report($"Reimported · reused {info.ReusedMeshes} meshes and {info.ReusedMaterials} materials · {info.Warnings} warnings");
        }
    }

    internal Task<SourceIssue[]> Check(CancellationToken cancel,bool verify=false)
    {
        var game=s.Game;
        if (game?.EditableLibrary!=true || !s.Project.HasLibrary) return Task.FromResult(Array.Empty<SourceIssue>());
        var project=s.Project;
        return s.Activity.Run(verify ? "Verify source content" : "Check source dependencies",job=>Task.Run(()=>
        {
            var result=new List<SourceIssue>();
            var current=project.Library;
            for (uint i=0;i<current.Files;i++)
            {
                job.Token.ThrowIfCancellationRequested();
                var input=project.SourceAt(i);
                if (verify || i%32==0) job.Update(verify ? "Verifying "+input.Path : "Checking source files",(int)i,(int)current.Files);
                try
                {
                    var path=Child(Path.GetDirectoryName(game.Assets)!,input.Path);
                    Plain(path,false);
                    if ((ulong)new FileInfo(path).Length!=input.Size) result.Add(new(i,input.Path,"Size changed · reimport"));
                    else if (verify && !input.Matches(path)) result.Add(new(i,input.Path,"Content changed · reimport"));
                    else if (verify && OriginalModel.Key(input.Path)!=null)
                    {
                        try
                        {
                            var archive=ModelSourceLink.Archive(s,ModelSourceLink.Identity(s,i),input.Path);
                            archive?.Verify(job.Token);
                            if (archive?.ConversionAdvice(path) is { } advice) result.Add(new(i,input.Path,advice));
                        }
                        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException or JsonException)
                        {result.Add(new(i,input.Path,"Original model needs attention · "+ex.Message));}
                    }
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or InvalidOperationException)
                {
                    result.Add(new(i,input.Path,File.Exists(Path.Combine(Path.GetDirectoryName(game.Assets)!,input.Path))
                        ? "Inaccessible or linked" : "Missing"));
                }
            }
            if (project.Library.Digest!=current.Digest) throw new IOException("Assets changed. Check the dependencies again.");
            return result.ToArray();
        },job.Token),cancel,target:game.Assets,summary:issues=>issues.Length==0 ?
            verify ? "All source digests match" : "All expected files are present at their accepted sizes" :
            $"{issues.Length} sources need attention");
    }

    private static void Plain(string path,bool directory)
    {
        var attributes=File.GetAttributes(path);
        if ((attributes&FileAttributes.ReparsePoint)!=0 || directory!=((attributes&FileAttributes.Directory)!=0))
            throw new IOException("Expected a regular local "+(directory ? "folder" : "file")+" · "+path);
    }
    private static bool ValidPart(string part)
    {
        if (string.IsNullOrWhiteSpace(part) || part.StartsWith('.') || part.EndsWith('.') || part.Trim()!=part ||
            part.Length>160 || part.IndexOfAny(Path.GetInvalidFileNameChars())>=0) return false;
        string stem=part.Split('.')[0].TrimEnd().ToUpperInvariant();
        return stem is not ("NUL" or "AUX" or "CON" or "PRN" or "CONIN$" or "CONOUT$") &&
            !(stem.Length==4 && (stem.StartsWith("COM",StringComparison.Ordinal) ||
                stem.StartsWith("LPT",StringComparison.Ordinal)) && "0123456789¹²³".Contains(stem[^1]));
    }
    internal static string Child(string root,string relative)
    {
        string[] parts=relative.Replace('\\','/').Split('/');
        if (parts.Any(x=>!Metadata.LocalName(x)))
            throw new IOException("Choose a project-relative path without links or parent segments.");
        root=Path.GetFullPath(root);
        Plain(root,true);
        string path=root;
        foreach (var part in parts)
        {
            path=Path.Combine(path,part);
            if (Path.Exists(path)) Plain(path,Directory.Exists(path));
        }
        var local=Path.GetRelativePath(root,path);
        if (local==".." || local.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal) || Path.IsPathRooted(local))
            throw new IOException("The path is outside the selected folder.");
        return path;
    }
    private sealed record SourcePart(string Relative,string Path,long Bytes);
    private static SourcePart[] ListInputs(string file,string recipe,SourceFile accepted,string original,
        CancellationToken cancel,out ModelInputs.BindingUpgrade upgrade)
    {
        file=Path.GetFullPath(file);
        string parent=Metadata.DirectoryPath(Path.GetDirectoryName(file)!);
        string extension=Path.GetExtension(file).ToLowerInvariant();
        if (extension is not (".glb" or ".gltf")) throw new IOException("Choose a .glb or .gltf model.");
        using var doc=JsonDocument.Parse(Metadata.Bytes(recipe,Project.MaximumRecipeBytes),new(){MaxDepth=20,AllowDuplicateProperties=false});
        var selection=doc.RootElement.GetProperty("sources").EnumerateArray()
            .SingleOrDefault(item=>item.GetProperty("file").GetString()==accepted.Path);
        if (selection.ValueKind!=JsonValueKind.Object)
            throw new IOException("Only a top-level glTF or GLB can be relocated.");
        // Only migrate selectors using the accepted bytes. Relinking
        // still works when the original file is genuinely unavailable.
        upgrade=new();
        if (ModelInputs.NeedsUpgrade(selection,out _) && File.Exists(original) && accepted.Matches(original))
        {
            upgrade=ModelInputs.Upgrade(original,selection,cancel);
            if (!accepted.Matches(original)) throw new IOException("The accepted model changed during reimport.");
            if (upgrade.Materials.Count!=0)
            {
                var current=JsonSerializer.SerializeToNode(selection)!;
                upgrade.Apply(current);
                selection=JsonSerializer.SerializeToElement(current);
            }
        }
        var inputs=new List<SourcePart>();
        var paths=new HashSet<string>(Metadata.Paths);
        long total=0;
        void Add(string name)
        {
            cancel.ThrowIfCancellationRequested();
            string path=ProjectInspection.Source(parent,name);
            if (!paths.Add(path)) return;
            long length=new FileInfo(path).Length;
            if (length==0 || length>ModelInputs.MaximumSource) throw new IOException("Empty or oversized model input. "+name);
            if (paths.Count>=ModelInputs.MaximumFiles || (total+=length)>ModelInputs.MaximumTotal)
                throw new IOException("The selected source set exceeds the library budget.");
            inputs.Add(new(name,path,length));
        }
        Add(Path.GetFileName(file));
        foreach (var name in ModelInputs.Dependencies(file,selection,cancel)) Add(name);
        return inputs.ToArray();
    }

    // Transfer journals are advisory. A game can have been copied after a
    // failed move. Never replay a path or operate on a file named in a journal.
    private sealed record JournalHeader(Guid Project,string Destination,string State);
    internal async Task<int> CheckTransfers()
    {
        var game=s.Game;
        if (game?.EditableLibrary!=true || !Directory.Exists(Path.Combine(game.Root,"SourceHistory"))) return 0;
        var known=s.Activity.Entries().Where(e=>e.Title=="Incomplete source transfer").Select(e=>e.Target)
            .ToHashSet(StringComparer.OrdinalIgnoreCase);
        return await Task.Run(()=>
        {
            int count=0;
            using var lease=game.ContentLease();
            var history=Child(game.Root,"SourceHistory");
            foreach (var dir in Directory.EnumerateDirectories(history))
            {
                s.Token.ThrowIfCancellationRequested();
                if (!Guid.TryParseExact(Path.GetFileName(dir),"N",out _)) continue;
                string path=Path.Combine(dir,"Transfer.json");
                if (known.Contains(path)) continue;
                string message;
                try
                {
                    Plain(dir,true);
                    Plain(path,false);
                    var item=StudioProfile.Read<JournalHeader>(path);
                    if (item==null || item.Project!=game.Id) continue;
                    if (item.State is "Complete" or "Cancelled" or "Rejected") continue;
                    message=$"{item.State} · {item.Destination} · Check the active recipe and retained files before retrying.";
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidDataException)
                {message="Transfer record unreadable · "+e.Message;}
                s.Activity.Record("Studio","Incomplete source transfer",message,ActivityState.Interrupted,target:path);
                ++count;
            }
            return count;
        },s.Token);
    }

    // Move publishes an independent copy first. Once the new recipe has
    // switched, archive only unshared originals which match that exact copy.
    // Failed and interrupted transfers keep their journal for inspection.
    internal async Task<SourceTransfer> Transfer(uint index,string destination,string? replacement,CancellationToken cancel,
        Action? reviewed=null,DecodedImport? decoded=null)
    {
        var game=RequireGame();
        if (decoded!=null && decoded.Model!=replacement) throw new InvalidOperationException("The replacement conversion changed.");
        var revision=s.Tools.Status().Revision;
        var source=s.Project.SourceAt(index);
        var identity=ModelSourceLink.Identity(s,index);
        if (GraphLibrary.PublishedSource(source.Path))
            throw new InvalidOperationException("This source belongs to a material graph. Reopen or fork the graph in Materials.");
        var folder=Path.GetDirectoryName(game.Assets)!;
        string original=Child(folder,source.Path);
        bool fromProject=replacement==null || Metadata.Paths.Equals(Path.GetFullPath(replacement),original);
        destination=destination.Replace('\\','/').Trim();
        if (destination.Split('/').Any(part=>!ValidPart(part)))
            throw new IOException("Choose a project-relative folder without links or parent segments.");
        if (GraphLibrary.PublishedSource(destination+"/"+Path.GetFileName(replacement ?? original)))
            throw new IOException("Choose a destination outside published material graph revisions.");
        if (destination.Split('/')[0].ToUpperInvariant() is "UI" or "LEVELS" or "SOUNDS" or "PREFABS")
            throw new IOException("Choose a new model folder under Assets.");
        var target=Child(folder,destination);
        if (Path.Exists(target)) throw new IOException("Choose a new destination folder.");
        var result=await s.Activity.Run(replacement==null ? "Move source" : "Relink model",job=>Task.Run(async ()=>
        {
            using var lease=game.ContentLease();
            s.Tools.CheckReview(game,revision);
            var token=job.Token;
            job.Update("Resolving selected buffers and textures");
            var librarySettings=s.Project.Library;
            using var normalized=await ModelSource.Prepare(replacement ?? original,
                checked((int)librarySettings.TextureSize),false,token).ConfigureAwait(false);
            var inputs=ListInputs(normalized.Path,game.Assets,source,original,token,out var upgrade);
            if (normalized.Warnings.Length>0)
                s.Activity.Record("Studio","Source conversion",string.Join('\n',normalized.Warnings),target:source.Path);
            using var space=s.Activity.Budget.Reserve(target,checked(inputs.Sum(x=>x.Bytes)+(16L<<20)));
            var oldFiles=new Dictionary<string,SourceFile>(Metadata.Paths);
            uint count=s.Project.Library.Files;
            for (uint i=1;i<count;i++)
            {
                var accepted=s.Project.SourceAt(i);
                oldFiles[Child(folder,accepted.Path)]=accepted;
            }
            if (fromProject)
                foreach (var input in inputs)
                {
                    token.ThrowIfCancellationRequested();
                    if (!oldFiles.TryGetValue(input.Path,out var accepted))
                        throw new IOException("The model names files outside the accepted input set. Review and reimport it first.");
                    if (!accepted.Matches(input.Path))
                        throw new IOException("A saved model input changed. Review it before reimporting. "+input.Relative);
                }
            var journal=Child(game.Root,"SourceHistory/"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(journal);
            var staging=Child(journal,"Staged");
            Directory.CreateDirectory(staging);
            var record=Path.Combine(journal,"Transfer.json");
            var next=destination+"/"+inputs[0].Relative;
            var hashes=new Dictionary<string,string>(Metadata.Paths);
            void Journal(string state)=>StudioProfile.Store(record,new{project=game.Id,source=source.Path,destination=next,
                revision,state,files=hashes});
            Journal("Copying");
            LibraryPublication publication;
            bool mounted=false,publishing=false;
            try
            {
                normalized.Originals?.Stage(journal,token);
                foreach (var input in inputs)
                {
                    token.ThrowIfCancellationRequested();
                    job.Update("Copying "+input.Relative,hashes.Count,inputs.Length);
                    var output=Child(staging,input.Relative);
                    Directory.CreateDirectory(Path.GetDirectoryName(output)!);
                    using var from=new FileStream(input.Path,FileMode.Open,FileAccess.Read,FileShare.Read);
                    if (from.Length!=input.Bytes) throw new IOException("A model input changed. Review it again.");
                    using var to=new FileStream(output,FileMode.CreateNew,FileAccess.Write,FileShare.None);
                    hashes.Add(input.Relative,BuiltGame.Hash(from,token,to));
                    to.Flush(true);
                }
                Journal("Validating");
                token.ThrowIfCancellationRequested();
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                ModelPublication.Move(staging,Child(folder,destination),token,retry=>
                {
                    if (retry && !UnchangedDraft(staging,hashes,token))
                        throw new IOException("Staged model files changed during publication.");
                });
                mounted=true;
                publication=new RecipeWriter(s).Apply(game,revision,doc=>
                {
                    var item=doc["sources"]!.AsArray().SingleOrDefault(x=>x!["file"]!.GetValue<string>()==source.Path);
                    if (item==null) throw new IOException("Only a top-level glTF or GLB can be relocated.");
                    upgrade.Apply(item);
                    item["file"]=next;
                    item["dependencies"]=JsonSerializer.SerializeToNode(inputs.Skip(1).Select(input=>input.Relative).ToArray());
                    item["dependencySourceSha256"]=hashes[inputs[0].Relative];
                },job,()=>
                {
                    reviewed?.Invoke();
                    // The native review covers the candidate under Assets. Check
                    // the artist's independent inputs too, including a DCC saving
                    // only one texture while the replacement was compiling.
                    if (normalized.Originals is { } originals) originals.Verify(token);
                    else
                        foreach (var input in inputs)
                        {
                            token.ThrowIfCancellationRequested();
                            Metadata.DirectoryPath(Path.GetDirectoryName(input.Path)!);
                            using var file=Metadata.Read(input.Path,ModelInputs.MaximumSource);
                            if (file.Length!=input.Bytes || BuiltGame.Hash(file,token)!=hashes[input.Relative])
                                throw new IOException("A model input changed during review. Try again. "+input.Relative);
                        }
                },()=>
                {
                    normalized.Originals?.Publish(journal,game.Root,token);
                    decoded?.Publish(token);
                    publishing=true;
                });
            }
            catch (Exception problem) when (!publishing && problem is not OutOfMemoryException)
            {
                // Never displace a modified candidate or one which may already
                // be referenced by a published recipe. Retain the journal.
                try
                {
                    if (!mounted || UnchangedDraft(Child(folder,destination),hashes,default))
                    {
                        if (mounted)
                            ModelPublication.Move(target,Child(journal,"Staged"),default,retry=>
                            {
                                if (retry && !UnchangedDraft(target,hashes,default))
                                    throw new IOException("Another editor modified the unpublished source.");
                            });
                        Journal(problem is OperationCanceledException ? "Cancelled" : "Rejected");
                    }
                }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException)
                {s.Report("Source transfer files retained. Review "+journal+" · "+ex.Message,true);}
                throw;
            }
            var archived=new List<string>();
            var kept=new List<string>();
            try
            {
                Journal("Published");
                if (publication.Warning==null && replacement==null)
                {
                    // A second source can share a texture or a buffer.
                    var used=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                    var library=s.Project.Library;
                    for (uint i=0;i<library.Files;i++) used.Add(Child(folder,s.Project.SourceAt(i).Path));
                    foreach (var input in inputs)
                    {
                        if (used.Contains(input.Path) || !oldFiles.ContainsKey(input.Path))
                        {kept.Add(input.Relative);continue;}
                        var relative=Path.GetRelativePath(folder,input.Path);
                        if (!string.Equals(Child(folder,relative),input.Path,StringComparison.OrdinalIgnoreCase))
                            throw new IOException("Original path changed.");
                        using var previous=new FileStream(input.Path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
                        if (previous.Length!=input.Bytes || Convert.ToHexStringLower(SHA256.HashData(previous))!=hashes[input.Relative])
                        {kept.Add(input.Relative);continue;}
                        var saved=Child(journal,"Original/"+relative);
                        Directory.CreateDirectory(Path.GetDirectoryName(saved)!);
                        File.Move(input.Path,saved);
                        archived.Add(input.Relative);
                    }
                }
                Journal("Complete");
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidOperationException)
            {
                s.Report("The new library is active. Review retained source files in "+journal+" · "+e.Message,true);
            }
            return new SourceTransfer(source.Path,next,record,publication,archived.ToArray(),kept.ToArray());
        },job.Token),cancel,target:target,exclusive:true,revision:revision,summary:r=>
            $"{r.Source} → {r.Destination} · {r.Archived.Length} originals archived");
        s.Refresh();
        if (decoded==null)
            ModelSourceLink.Record(s,identity,result.Destination,fromProject ? null : replacement,source.Path);
        return result;
    }

    private static bool UnchangedDraft(string root,Dictionary<string,string> expected,CancellationToken cancel)
    {
        var directories=new HashSet<string>(Metadata.Paths);
        foreach (var path in expected.Keys)
            for (int i=path.IndexOf('/');i>0;i=path.IndexOf('/',i+1)) directories.Add(path[..i]);
        var pending=new Stack<string>();
        pending.Push(root);
        int seen=0;
        while (pending.TryPop(out var folder))
        {
            Plain(folder,true);
            foreach (var path in Directory.EnumerateFileSystemEntries(folder))
            {
                cancel.ThrowIfCancellationRequested();
                string relative=Path.GetRelativePath(root,path).Replace('\\','/');
                if (directories.Contains(relative)) pending.Push(path);
                else
                {
                    if (!expected.TryGetValue(relative,out var hash)) return false;
                    Plain(path,false);
                    using var file=Metadata.Read(path,ModelInputs.MaximumSource);
                    if (BuiltGame.Hash(file,cancel)!=hash) return false;
                    ++seen;
                }
            }
        }
        return seen==expected.Count;
    }
}
