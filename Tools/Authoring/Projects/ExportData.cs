using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Cosmic.Tools;

internal sealed record DataCopy(string Source,string Target,long Bytes,string Sha256);

internal sealed partial class GameWorkspace
{
    private FileStream OpenData(string relative)
    {
        string path=GameResources.Resolve(Path.Combine(Root,"Assets"),relative);
        Regular(path);
        return new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read,4096,FileOptions.SequentialScan);
    }

    // The active document may have unsaved changes. Other levels use the
    // selected index's saved files, including Home when editing a secondary.
    private SortedSet<string> GraphicsFiles(ExportInputs plan,ExportSelection selected,CancellationToken cancel)
    {
        SortedSet<string> names=new(StringComparer.Ordinal);
        void Include(ulong sky,ulong pass)
        {
            if (sky!=0) names.Add(GameResources.Sky(sky));
            if (pass!=0) names.Add(GameResources.FramePass(pass));
        }
        void ReadLevel(uint id)
        {
            cancel.ThrowIfCancellationRequested();
            if (id==plan.Document && selected.EditedLighting is {} live)
            {
                Include(live.SkyModel==SkyModel.ImageBased ? 0 : live.Panorama,live.FramePass);
                return;
            }
            string file=plan.Index?.FileName(id) ?? HostPath.File(Root,BuiltGame.Scene);
            Regular(Path.GetDirectoryName(file)!,true);
            Regular(file);
            var reader=new Utf8JsonReader(ReadFile(file,Project.MaximumSceneBytes));
            while (reader.Read())
            {
                if (reader.TokenType!=JsonTokenType.PropertyName || reader.CurrentDepth!=1) continue;
                bool lighting=reader.ValueTextEquals("environment"u8);
                if (!reader.Read()) throw new InvalidDataException("Missing scene property in "+file);
                if (!lighting) { reader.Skip(); continue; }
                using var settings=JsonDocument.ParseValue(ref reader);
                ulong Value(string key)=>settings.RootElement.TryGetProperty(key,out var member) ?
                    ulong.Parse(member.GetString()!,System.Globalization.NumberStyles.None,
                                System.Globalization.CultureInfo.InvariantCulture) : 0;
                // Image-based scene lights use the checked pages in the content pack.
                bool embedded=settings.RootElement.TryGetProperty("skyModel",out var sky) &&
                    sky.ValueEquals("imageBased"u8);
                Include(embedded ? 0 : Value("panorama"),Value("framePass"));
                return;
            }
        }
        ReadLevel(0);
        foreach (var level in plan.Levels) ReadLevel(level.Id);
        return names;
    }

    // Include both the declaration and actual content in the review digest.
    // The staged copy and the source are independently rechecked at publish.
    private ExportInputs IncludeData(ExportInputs plan,ExportSelection selected,CancellationToken cancel)
    {
        string file=Path.Combine(Root,"Assets",GameResources.Descriptor);
        var graphics=GraphicsFiles(plan,selected,cancel);
        byte[] source=[];
        DataSource[] declared=[];
        if (Path.Exists(file))
        {
            Regular(Path.Combine(Root,"Assets"),true);
            Regular(file);
            source=ReadFile(file,1<<20);
            declared=DataManifest.Parse(source).Files;
        }
        foreach (var item in declared)
            if (item.Target==null || item.Target==item.Source) graphics.Remove(item.Source);
        if (graphics.Count==0 && declared.Length==0) return plan;
        var files=declared.Concat(graphics.Select(name=>new DataSource(name))).ToArray();
        var targets=files.Select(item=>item.Target ?? item.Source).ToArray();
        GameResources.ValidateTargets(targets);
        var copies=new DataCopy[targets.Length];
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        hash.AppendData("Cosmic.Export.Data.1"u8);
        hash.AppendData(Convert.FromHexString(plan.Digest));
        hash.AppendData(SHA256.HashData(source));
        if (graphics.Count!=0)
        {
            hash.AppendData("Cosmic.Export.Graphics.1"u8);
            foreach (var name in graphics) hash.AppendData(SHA256.HashData(Encoding.UTF8.GetBytes(name)));
        }
        long remaining=GameResources.MaximumBytes;
        for (int i=0;i<copies.Length;++i)
        {
            cancel.ThrowIfCancellationRequested();
            var item=files[i];
            using var input=OpenData(item.Source);
            long bytes=input.Length;
            if ((remaining-=bytes)<0) throw new InvalidDataException("Game data exceeds 8 GiB");
            if (item.Bytes!=null && item.Bytes!=bytes)
                throw new InvalidDataException($"Expected {item.Bytes} bytes in {item.Source}, found {bytes}");
            var digest=BuiltGame.Hash(input,cancel);
            if (item.Sha256!=null && !string.Equals(digest,item.Sha256,StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Game data SHA-256 mismatch for "+item.Source);
            copies[i]=new(item.Source,targets[i],bytes,digest);
            hash.AppendData(Convert.FromHexString(digest));
        }
        return plan with { Data=copies,Digest=Convert.ToHexString(hash.GetHashAndReset()) };
    }

    private GameResources? CopyResources(ExportInputs plan,ScreenActions[] screens,string scratch,CancellationToken cancel)
    {
        var copies=plan.Data ?? [];
        if (copies.Length==0 && screens.Length==0) return null;
        foreach (var item in copies)
        {
            cancel.ThrowIfCancellationRequested();
            using var input=OpenData(item.Source);
            string path=GameResources.Resolve(Path.Combine(scratch,"Assets"),item.Target,create:true);
            using var output=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
            if (input.Length!=item.Bytes || BuiltGame.Hash(input,cancel,output)!=item.Sha256 || output.Length!=item.Bytes)
                throw new InvalidDataException("Declared game data changed during export. "+item.Source);
        }
        return new(copies.Select(item=>item.Target).Order(StringComparer.Ordinal).ToArray(),screens);
    }
}
