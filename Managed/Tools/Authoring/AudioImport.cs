using System.Globalization;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

internal sealed partial class GameWorkspace
{
    private sealed record AudioSource(string Id,string Name,string File);
    private sealed record AudioRecipe(int CosmicAudio,uint Voices,AudioSource[] Sounds);
    private static readonly JsonSerializerOptions AudioFormat=new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase,MaxDepth=5,AllowDuplicateProperties=false,
        RespectNullableAnnotations=true,RespectRequiredConstructorParameters=true,
        UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
    };

    private string AudioFolder=>Path.Combine(Root,"Assets","Audio");
    internal string AudioFile=>Path.Combine(AudioFolder,"Game.caudio");
    private const long MaximumBank=280L<<20;
    private const string Recipe="Bank.json";
    private const string Sources="Sources";

    private bool AudioPresent()
    {
        Regular(Path.Combine(Root,"Assets"),true);
        try { Regular(AudioFolder,true); }
        catch (DirectoryNotFoundException) { return false; }
        catch (FileNotFoundException) { return false; }
        Regular(AudioFile);
        return true;
    }

    internal void LoadSounds(Project project,CancellationToken cancel=default)
    {
        if (AudioPresent()) project.LoadSounds(AudioFile,cancel:cancel);
    }

    private string AudioFingerprint(CancellationToken cancel,Stream? copy=null)
    {
        Regular(AudioFolder,true);
        Regular(AudioFile);
        using var input=new FileStream(AudioFile,FileMode.Open,FileAccess.Read,FileShare.Read,4096,FileOptions.SequentialScan);
        if (input.Length is < 72 or > MaximumBank) throw new InvalidDataException("Invalid audio bank size");
        return BuiltGame.Hash(input,cancel,copy);
    }

    private ExportInputs IncludeSounds(ExportInputs plan,string? expected,CancellationToken cancel)
    {
        string? actual=AudioPresent() ? AudioFingerprint(cancel) : null;
        if (expected!=actual) throw new InvalidDataException("The sound bank changed. Reopen the project before exporting");
        if (actual==null) return plan;
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        hash.AppendData("Cosmic.Export.Audio.1"u8);
        hash.AppendData(Convert.FromHexString(plan.Digest));
        hash.AppendData(Convert.FromHexString(actual));
        return plan with { Audio=actual, Digest=Convert.ToHexString(hash.GetHashAndReset()) };
    }

    private void CopySounds(string scratch,string expected,CancellationToken cancel)
    {
        using var output=new FileStream(Path.Combine(scratch,BuiltGame.Bank),FileMode.CreateNew,FileAccess.Write,FileShare.None);
        if (AudioFingerprint(cancel,output)!=expected)
            throw new InvalidDataException("The sound bank changed while copying the game");
        output.Flush(true);
    }

    private static SoundCatalog CookAudio(string manifest,string target,string? copyTo,CancellationToken cancel)
    {
        string folder=Path.GetDirectoryName(Path.GetFullPath(manifest))!;
        Regular(folder,true);
        byte[] source=ReadFile(manifest,8<<20);
        var recipe=JsonSerializer.Deserialize<AudioRecipe>(source,AudioFormat);
        if (recipe is not { CosmicAudio:1, Voices:>=1 and <=1024, Sounds.Length:>0 and <=65535 })
            throw new InvalidDataException("Expected version 1 audio, 1 to 1024 voices and 1 to 65535 sounds");
        if (copyTo!=null)
        {
            Directory.CreateDirectory(copyTo);
            Regular(copyTo,true);
            using var output=new FileStream(Path.Combine(copyTo,Recipe),FileMode.CreateNew,FileAccess.Write,FileShare.None);
            output.Write(source);
            output.Flush(true);
        }
        var unique=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var ids=new HashSet<ulong>();
        var clips=new WaveSource[recipe.Sounds.Length];
        long bytes=0;
        for (int i=0;i<clips.Length;++i)
        {
            cancel.ThrowIfCancellationRequested();
            var item=recipe.Sounds[i];
            if (item==null || !ulong.TryParse(item.Id,NumberStyles.None,CultureInfo.InvariantCulture,out ulong id) ||
                id==0 || item.Id!=id.ToString(CultureInfo.InvariantCulture) || !ids.Add(id))
                throw new InvalidDataException($"Expected a unique positive decimal sound ID at entry {i}");
            string name=item.File;
            if (string.IsNullOrWhiteSpace(name) || name.Length>240 || name!=name.Trim() || name.Length<5 ||
                name.IndexOfAny(Path.GetInvalidFileNameChars())>=0 || name.AsSpan().ContainsAny('/', '\\', ':') ||
                !name.EndsWith(".wav",StringComparison.OrdinalIgnoreCase) || !unique.Add(name))
                throw new InvalidDataException($"Choose one distinct WAVE file beside the recipe for entry {i}");
            string file=Path.Combine(folder,name);
            Regular(file);
            using var input=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read,65536,FileOptions.SequentialScan);
            if (input.Length is <12 or > (256L<<20) || (bytes+=input.Length)>(512L<<20))
                throw new InvalidDataException("Audio sources exceed the individual 256 MiB or total 512 MiB input budget");
            if (copyTo!=null)
            {
                file=Path.Combine(copyTo,name);
                using var output=new FileStream(file,FileMode.CreateNew,FileAccess.Write,FileShare.None);
                BuiltGame.Hash(input,cancel,output);
                output.Flush(true);
            }
            clips[i]=new WaveSource(id,item.Name,file);
        }
        return SoundCatalog.CookNew(target,clips,recipe.Voices,cancel:cancel);
    }

    internal SoundCatalog ImportSounds(string manifest,CancellationToken cancel)
    {
        using var lease=Lease();
        if (AudioPresent()) throw new IOException("This project already has audio. Rebuild its installed recipe to make changes");
        string scratch=Path.Combine(Root,"Assets",".cosmic-audio-"+Guid.NewGuid().ToString("N"));
        if (Path.Exists(scratch)) throw new IOException("Audio import path collision");
        Directory.CreateDirectory(scratch);
        bool published=false;
        try
        {
            var result=CookAudio(manifest,Path.Combine(scratch,"Game.caudio"),Path.Combine(scratch,Sources),cancel);
            cancel.ThrowIfCancellationRequested();
            Directory.Move(scratch,AudioFolder);
            published=true;
            return result;
        }
        finally { if (!published) CleanTemporary(scratch); }
    }

    internal SoundCatalog RecookSounds(string expected,CancellationToken cancel)
    {
        using var lease=Lease();
        if (!AudioPresent() || expected!=AudioFingerprint(cancel)) throw new IOException("The current bank no longer matches the expected SHA-256");
        string token=Guid.NewGuid().ToString("N");
        string scratch=Path.Combine(AudioFolder,".cosmic-audio-"+token+".tmp");
        string backup=Path.Combine(AudioFolder,"Game."+token+".caudio.bak");
        var result=CookAudio(Path.Combine(AudioFolder,Sources,Recipe),scratch,null,cancel);
        try
        {
            if (expected!=AudioFingerprint(cancel)) throw new IOException("The bank changed while importing sounds");
            if (expected!=result.FileHash) File.Replace(scratch,AudioFile,backup);
            return result;
        }
        finally { if (File.Exists(scratch)) File.Delete(scratch); }
    }
}
