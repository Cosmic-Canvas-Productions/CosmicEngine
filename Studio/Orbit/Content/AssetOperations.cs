using System.Buffers.Binary;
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

    internal async Task<ModelPublished?> Import(ModelSelection source,string name,Func<ModelReview,Task<bool>> approve,
        CancellationToken cancel)
    {
        var game=RequireGame();
        string revision=s.Tools.Status().Revision;
        long estimate=await Task.Run(()=>ListInputs(source.Source,cancel).Sum(f=>f.Bytes)+(16L<<20),cancel);
        var outcome=await s.Activity.Run<ModelPublished?>("Import "+name,async job=>
        {
            job.Update("Staging geometry, materials and dependencies");
            using var draft=await game.PrepareModel(s.Tools,revision,name,source,job.Token);
            job.Update("Waiting for import review");
            if (!await approve(draft.Review)) {job.Cancel();job.Token.ThrowIfCancellationRequested();}
            job.Token.ThrowIfCancellationRequested();
            job.Update("Verifying input fingerprints");
            return await draft.Accept(draft.Review.Digest,job.Token,()=>job.Committing("Publishing the source and library"));
        },cancel,target:game.Assets,estimate:estimate,exclusive:true,revision:revision,
            summary:x=>$"Accepted {x!.Model.Meshes} meshes · {x.Model.Materials} material{(x.Model.Materials==1 ? "" : "s")} · "+
                $"{x.Model.Warnings.Count} warning{(x.Model.Warnings.Count==1 ? "" : "s")}");
        s.Refresh();
        if (outcome?.Warning is { } warning) s.Report(warning,true);
        return outcome;
    }

    internal async Task Reload(CancellationToken cancel)
    {
        var revision=s.Tools.Status().Revision;
        await s.Activity.Run("Reimport assets",async job=>
        {
            job.Update("Reading and validating sources");
            return await s.Tools.ReloadAssets(revision,job.Token);
        },cancel,target:s.Game?.Assets ?? s.Options.Library ?? s.Options.Catalog,exclusive:true,revision:revision);
        s.Refresh();
        if (s.Project.HasLibrary)
        {
            var info=s.Project.Library;
            s.Report($"Reimported · reused {info.ReusedMeshes} meshes and {info.ReusedMaterials} materials · {info.Warnings} warnings");
        }
    }

    internal Task<SourceIssue[]> Check(CancellationToken cancel)
    {
        var game=s.Game;
        if (game?.EditableLibrary!=true || !s.Project.HasLibrary) return Task.FromResult(Array.Empty<SourceIssue>());
        var project=s.Project;
        return s.Activity.Run("Check source dependencies",job=>Task.Run(()=>
        {
            var result=new List<SourceIssue>();
            var current=project.Library;
            for (uint i=0;i<current.Files;i++)
            {
                job.Token.ThrowIfCancellationRequested();
                var input=project.SourceAt(i);
                if (i%32==0) job.Update("Checking source files",(int)i,(int)current.Files);
                try
                {
                    var path=Child(Path.GetDirectoryName(game.Assets)!,input.Path);
                    Plain(path,false);
                    if ((ulong)new FileInfo(path).Length!=input.Size) result.Add(new(i,input.Path,"Size changed · reimport"));
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException)
                {
                    result.Add(new(i,input.Path,File.Exists(Path.Combine(Path.GetDirectoryName(game.Assets)!,input.Path))
                        ? "Inaccessible or linked" : "Missing"));
                }
            }
            if (project.Library.Digest!=current.Digest) throw new IOException("Assets changed. Check the dependencies again.");
            return result.ToArray();
        },job.Token),cancel,target:game.Assets,summary:issues=>issues.Length==0 ?
            "All expected files are present at their accepted sizes" : $"{issues.Length} sources need attention");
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
        if (parts.Length is 0 or >32 || parts.Any(x=>!ValidPart(x)))
            throw new IOException("Choose a project-relative path without links or parent segments.");
        root=Path.GetFullPath(root);
        Plain(root,true);
        string path=root;
        foreach (var part in parts)
        {
            path=Path.Combine(path,part);
            if (Path.Exists(path)) Plain(path,Directory.Exists(path));
        }
        if (Path.GetRelativePath(root,path).StartsWith("..",StringComparison.Ordinal))
            throw new IOException("The path is outside the selected folder.");
        return path;
    }
    private sealed record SourcePart(string Relative,string Path,long Bytes);
    // Inspect only the bounded JSON and named sidecars. Do not copy any
    // unrelated sibling files. The engine is the authoritative glTF parser.
    private static SourcePart[] ListInputs(string file,CancellationToken cancel)
    {
        file=Path.GetFullPath(file);
        string parent=Path.GetDirectoryName(file)!;
        bool binary=Path.GetExtension(file).Equals(".glb",StringComparison.OrdinalIgnoreCase);
        if (!binary && !Path.GetExtension(file).Equals(".gltf",StringComparison.OrdinalIgnoreCase))
            throw new IOException("Choose a .glb or .gltf model.");
        var inputs=new Dictionary<string,SourcePart>(StringComparer.OrdinalIgnoreCase);
        void Add(string name)
        {
            cancel.ThrowIfCancellationRequested();
            if (inputs.ContainsKey(name)) return;
            if (inputs.Count>32768) throw new IOException("Too many model dependencies.");
            string path=Child(parent,name);
            Plain(path,false);
            var length=new FileInfo(path).Length;
            if (length==0 || length>2L<<30) throw new IOException("Empty or oversized model input.");
            inputs.Add(name,new(name,path,length));
        }
        Add(Path.GetFileName(file));
        using var source=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read);
        long bytes=source.Length;
        if (binary)
        {
            Span<byte> header=stackalloc byte[20];
            source.ReadExactly(header);
            if (!header[..4].SequenceEqual("glTF"u8) || !header[16..].SequenceEqual("JSON"u8) ||
                BinaryPrimitives.ReadUInt32LittleEndian(header[4..])!=2 ||
                BinaryPrimitives.ReadUInt32LittleEndian(header[8..])!=source.Length) throw new InvalidDataException("Invalid glTF 2.0 binary.");
            bytes=BinaryPrimitives.ReadUInt32LittleEndian(header[12..]);
        }
        if (bytes is 0 or >128L<<20 || bytes>source.Length-source.Position) throw new InvalidDataException("Invalid model metadata size.");
        var json=GC.AllocateUninitializedArray<byte>((int)bytes);
        source.ReadExactly(json);
        using var doc=JsonDocument.Parse(json,new(){AllowDuplicateProperties=false,MaxDepth=128});
        foreach (var group in new[]{"buffers","images"})
        {
            if (!doc.RootElement.TryGetProperty(group,out var records)) continue;
            foreach (var resource in records.EnumerateArray())
            {
                if (!resource.TryGetProperty("uri",out var field)) continue;
                string uri=field.GetString()!;
                if (string.IsNullOrWhiteSpace(uri)) throw new InvalidDataException("Missing glTF resource URI.");
                if (uri.StartsWith("data:",StringComparison.Ordinal)) continue;
                if (uri.IndexOfAny(['\\','?','#',':'])>=0 || uri.Contains("%2f",StringComparison.OrdinalIgnoreCase) ||
                    uri.Contains("%5c",StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("Expected a local glTF resource URI.");
                string name=Uri.UnescapeDataString(uri);
                while (name.StartsWith("./",StringComparison.Ordinal)) name=name[2..];
                var extension=Path.GetExtension(name).ToLowerInvariant();
                if (group=="buffers" ? extension!=".bin" : extension is not (".png" or ".jpg" or ".jpeg"))
                    throw new InvalidDataException("Choose local .bin buffers and .png, .jpg or .jpeg textures.");
                Add(name);
            }
        }
        if (inputs.Values.Sum(x=>x.Bytes)>8L<<30) throw new IOException("The selected source set exceeds 8 GiB.");
        return inputs.Values.ToArray();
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
            int count=0,visited=0;
            using var lease=game.ContentLease();
            var history=Child(game.Root,"SourceHistory");
            foreach (var dir in Directory.EnumerateDirectories(history))
            {
                s.Token.ThrowIfCancellationRequested();
                if (++visited>4096) throw new IOException("Over 4096 transfers. Inspect SourceHistory for additional records.");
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
                    if (item.State=="Complete") continue;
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
        Action? reviewed=null)
    {
        var game=RequireGame();
        var revision=s.Tools.Status().Revision;
        var source=s.Project.SourceAt(index);
        var folder=Path.GetDirectoryName(game.Assets)!;
        string original=Child(folder,source.Path);
        var inputs=await Task.Run(()=>ListInputs(replacement ?? original,cancel),cancel);
        destination=destination.Replace('\\','/').Trim();
        if (destination.Split('/')[0].ToUpperInvariant() is "UI" or "LEVELS" or "SOUNDS" or "PREFABS")
            throw new IOException("Choose a new model folder under Assets.");
        var target=Child(folder,destination);
        if (Path.Exists(target)) throw new IOException("Choose a new destination folder.");
        var estimate=checked(inputs.Sum(x=>x.Bytes)+(16L<<20));
        var result=await s.Activity.Run(replacement==null ? "Move source" : "Relink model",job=>Task.Run(()=>
        {
            using var lease=game.ContentLease();
            s.Tools.CheckReview(game,revision);
            var token=job.Token;
            var oldFiles=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            uint count=s.Project.Library.Files;
            for (uint i=1;i<count;i++) oldFiles.Add(Child(folder,s.Project.SourceAt(i).Path));
            if (replacement==null && inputs.Any(file=>!oldFiles.Contains(file.Path)))
                throw new IOException("The model names files outside the accepted input set. Review and reimport it first.");
            var journal=Child(game.Root,"SourceHistory/"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(journal);
            var staging=Child(journal,"Staged");
            Directory.CreateDirectory(staging);
            var record=Path.Combine(journal,"Transfer.json");
            var next=destination+"/"+inputs[0].Relative;
            var hashes=new Dictionary<string,string>();
            void Journal(string state)=>StudioProfile.Store(record,new{project=game.Id,source=source.Path,destination=next,
                revision,state,files=hashes});
            Journal("Copying");
            var buffer=new byte[128*1024];
            foreach (var input in inputs)
            {
                token.ThrowIfCancellationRequested();
                job.Update("Copying "+input.Relative,hashes.Count,inputs.Length);
                var output=Child(staging,input.Relative);
                Directory.CreateDirectory(Path.GetDirectoryName(output)!);
                using var from=new FileStream(input.Path,FileMode.Open,FileAccess.Read,FileShare.Read);
                if (from.Length!=input.Bytes) throw new IOException("A model input changed. Review it again.");
                using var to=new FileStream(output,FileMode.CreateNew,FileAccess.Write,FileShare.None);
                using var digest=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                int n;
                while ((n=from.Read(buffer))>0)
                {
                    token.ThrowIfCancellationRequested();
                    to.Write(buffer,0,n);
                    digest.AppendData(buffer,0,n);
                }
                to.Flush(true);
                hashes.Add(input.Relative,Convert.ToHexString(digest.GetHashAndReset()));
            }
            Journal("Validating");
            token.ThrowIfCancellationRequested();
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            Directory.Move(staging,Child(folder,destination));
            var publication=new RecipeWriter(s).Apply(game,revision,doc=>
            {
                var item=doc["sources"]!.AsArray().SingleOrDefault(x=>x!["file"]!.GetValue<string>()==source.Path);
                if (item==null) throw new IOException("Only a top-level glTF or GLB can be relocated.");
                item["file"]=next;
            },job,reviewed);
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
                        if (used.Contains(input.Path) || !oldFiles.Contains(input.Path))
                        {kept.Add(input.Relative);continue;}
                        var relative=Path.GetRelativePath(folder,input.Path);
                        if (!string.Equals(Child(folder,relative),input.Path,StringComparison.OrdinalIgnoreCase))
                            throw new IOException("Original path changed.");
                        using var previous=new FileStream(input.Path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
                        if (previous.Length!=input.Bytes || Convert.ToHexString(SHA256.HashData(previous))!=hashes[input.Relative])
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
        },job.Token),cancel,target:target,estimate:estimate,exclusive:true,revision:revision,summary:r=>
            $"{r.Source} → {r.Destination} · {r.Archived.Length} originals archived");
        s.Refresh();
        return result;
    }
}
