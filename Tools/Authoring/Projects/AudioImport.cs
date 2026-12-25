using System.Globalization;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

internal sealed record PublishedSound(string Build,string FileHash,long Bytes);
internal sealed record AudioRevision(string State,string? Source,string? CookedFrom,string? Installed,
    string? Loaded,string? Problem,string[] Changed)
{
    internal bool Fresh=>State is "current" or "bank-only" or "empty";
    public int TotalChanged { get; init; }=Changed.Length;
    internal AudioRevision Page(int offset)=>this with { Changed=Changed.Skip(offset).Take(128).ToArray() };
}

internal sealed partial class GameWorkspace
{
    private sealed record AudioSource(string Id,string Name,string File)
    {
        [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
        public string? Storage { get; init; }
    }
    private sealed record AudioRecipe(int CosmicAudio,uint Voices,AudioSource[] Sounds);
    private sealed record AudioInput(WaveSource Wave,string Leaf,string? Hash,string? Package=null);
    private sealed record AudioInputs(byte[] Manifest,uint Voices,AudioInput[] Inputs,string Digest);
    private sealed record AudioStamp(string Id,string Hash);
    private sealed record AudioReceipt(int Version,string Bank,string Source,string Manifest,AudioStamp[] Clips,string[] Retired);
    private sealed record AudioBase(string? Bank,AudioInputs? Sources,AudioReceipt? Receipt,string? ReceiptHash);
    private static readonly JsonSerializerOptions AudioFormat=new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase,MaxDepth=8,AllowDuplicateProperties=false,
        RespectNullableAnnotations=true,RespectRequiredConstructorParameters=true,
        UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
    };

    private string AudioFolder=>Path.Combine(Root,"Assets","Audio");
    private string AudioSources=>Path.Combine(AudioFolder,Sources);
    internal string AudioFile=>Path.Combine(AudioFolder,BankLeaf);
    private const string BankLeaf="Game.caudio";
    private const string ReceiptLeaf="Revision.json";
    private const string Recipe="Bank.json";
    private const string Sources="Sources";
    private const int AudioDocumentLimit=128<<20;

    private PublishedSound? publishedSound;

    private PublishedSound? LastSoundExport(CancellationToken cancel)
    {
        // Published metadata records the exact bytes verified at export.
        // Never run project code or a player to inspect this information.
        if (Volatile.Read(ref publishedSound) is { } recent) return recent;
        if (!Directory.Exists(ExportFolder)) return null;
        Regular(ExportFolder,true);
        foreach (var folder in new DirectoryInfo(ExportFolder).EnumerateDirectories()
            .Where(x=>!x.Name.StartsWith('.') && (x.Attributes&FileAttributes.ReparsePoint)==0)
            .OrderByDescending(x=>x.LastWriteTimeUtc))
        {
            cancel.ThrowIfCancellationRequested();
            try
            {
                if (!File.Exists(Path.Combine(folder.FullName,BuiltGame.Manifest))) continue;
                var build=BuiltGame.Read(folder.FullName,false);
                if (build.Id!=Id || !build.Audio) continue;
                var bank=build.Files.Single(x=>x.Path==BuiltGame.Bank);
                return new(folder.Name,bank.Sha256,bank.Bytes);
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException or
                JsonException or InvalidOperationException or ArgumentException) { }
        }
        return null;
    }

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

    private static string AudioHash(byte[] bytes)=>Convert.ToHexStringLower(SHA256.HashData(bytes));
    private static string AudioId(ulong id)=>id.ToString(CultureInfo.InvariantCulture);
    private static ulong ReadSoundId(string text)
    {
        if (!ulong.TryParse(text,NumberStyles.None,CultureInfo.InvariantCulture,out ulong id) ||
            id==0 || text!=AudioId(id)) throw new InvalidDataException("Expected a positive decimal sound ID");
        return id;
    }

    private static string AudioDigest(string file,CancellationToken cancel,Stream? copy=null,bool wave=false)
    {
        Regular(file);
        using var input=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete,
            65536,FileOptions.SequentialScan);
        if (wave && input.Length>SoundCatalog.MaxWaveSourceBytes)
            throw new InvalidDataException($"WAVE source exceeds RIFF limits. {Path.GetFileName(file)}");
        if (!wave && input.Length is <72 or >SoundCatalog.MaxBankBytes)
            throw new InvalidDataException("Invalid audio bank size");
        return BuiltGame.Hash(input,cancel,copy);
    }

    private string AudioFingerprint(CancellationToken cancel,Stream? copy=null)
    {
        Regular(AudioFolder,true);
        return AudioDigest(AudioFile,cancel,copy);
    }

    private static string SoundLeaf(string name)
    {
        if (string.IsNullOrWhiteSpace(name) || name.Length>240 || name!=name.Trim() || name.Length<5 ||
            name.IndexOfAny(Path.GetInvalidFileNameChars())>=0 || name.AsSpan().ContainsAny('/', '\\', ':') ||
            !name.EndsWith(".wav",StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Choose a WAVE file beside the audio recipe");
        return name;
    }

    internal static SoundStorage ReadStorage(string? mode,int version)=>mode switch
    {
        null=>version==1 ? SoundStorage.Resident : SoundStorage.Auto,
        "resident"=>SoundStorage.Resident,
        "mapped"=>SoundStorage.Mapped,
        "auto"=>SoundStorage.Auto,
        _=>throw new InvalidDataException("Sound storage must be resident, mapped or auto")
    };

    private static string DescribeStorage(SoundStorage mode)=>mode switch
    {
        SoundStorage.Resident=>"resident",SoundStorage.Mapped=>"mapped",SoundStorage.Auto=>"auto",
        _=>throw new InvalidDataException("Invalid PCM storage mode")
    };

    private static AudioInputs AudioInputSet(byte[] manifest,uint voices,AudioInput[] inputs)
    {
        if (voices is 0 or >SoundCatalog.MaxVoices || inputs.Length is 0 or >SoundCatalog.MaxClips)
            throw new InvalidDataException("Expected 1 to 1024 voices and 1 to 65535 sounds");
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        hash.AppendData("Cosmic.Audio.Sources.1"u8);
        hash.AppendData(SHA256.HashData(manifest));
        foreach (var item in inputs)
        {
            if (item.Hash==null) hash.AppendData([0]);
            else
            {
                hash.AppendData([1]);
                hash.AppendData(Convert.FromHexString(item.Hash));
            }
        }
        return new(manifest,voices,inputs,Convert.ToHexStringLower(hash.GetHashAndReset()));
    }

    private AudioInputs ReadAudioInputs(string path,CancellationToken cancel,bool allowMissing=false)
    {
        string folder=Path.GetDirectoryName(Path.GetFullPath(path))!;
        Regular(folder,true);
        byte[] manifest=ReadFile(path,AudioDocumentLimit);
        var recipe=JsonSerializer.Deserialize<AudioRecipe>(manifest,AudioFormat);
        if (recipe is not { CosmicAudio:1 or 2, Sounds.Length:>0 and <=SoundCatalog.MaxClips })
            throw new InvalidDataException("Expected audio recipe version 1 or 2 with 1 to 65535 sources");
        var files=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var ids=new HashSet<ulong>();
        var clips=new AudioInput[recipe.Sounds.Length];
        for (int i=0;i<clips.Length;++i)
        {
            cancel.ThrowIfCancellationRequested();
            var item=recipe.Sounds[i] ?? throw new InvalidDataException($"Missing audio entry {i}");
            ulong id=ReadSoundId(item.Id);
            if (item.File.StartsWith("Packages/",StringComparison.Ordinal))
            {
                if (!ids.Add(id)) throw new InvalidDataException($"Duplicate sound ID at entry {i}");
                var wave=new WaveSource(id,item.Name,item.File) { Storage=ReadStorage(item.Storage,recipe.CosmicAudio) };
                try { clips[i]=PackagedWave(wave,item.Id+".wav",cancel); }
                catch (FileNotFoundException) when (allowMissing)
                {
                    clips[i]=new(wave,item.Id+".wav",null,item.File);
                }
                continue;
            }
            var leaf=SoundLeaf(item.File);
            if (!ids.Add(id) || !files.Add(leaf))
                throw new InvalidDataException($"Choose distinct WAVE files and IDs for entry {i}");
            var file=Path.Combine(folder,leaf);
            string? digest;
            try { digest=AudioDigest(file,cancel,wave:true); }
            catch (FileNotFoundException) when (allowMissing) { digest=null; }
            clips[i]=new(new WaveSource(id,item.Name,file) { Storage=ReadStorage(item.Storage,recipe.CosmicAudio) },
                         leaf,digest);
        }
        return AudioInputSet(manifest,recipe.Voices,clips);
    }

    private static void ValidateReceipt(AudioReceipt? receipt)
    {
        static bool Digest(string? value)=>value?.Length==64 && value.All(char.IsAsciiHexDigit);
        if (receipt is not { Version:1, Clips.Length:>0 and <=SoundCatalog.MaxClips } ||
            !Digest(receipt.Bank) || !Digest(receipt.Source) || !Digest(receipt.Manifest))
            throw new InvalidDataException("Invalid installed audio revision");
        var seen=new HashSet<ulong>();
        foreach (var clip in receipt.Clips)
            if (clip==null || !Digest(clip.Hash) || !seen.Add(ReadSoundId(clip.Id)))
                throw new InvalidDataException("Invalid installed sound record");
        foreach (var retired in receipt.Retired)
            if (!seen.Add(ReadSoundId(retired))) throw new InvalidDataException("Invalid retired sound record");
    }

    private AudioBase ReadAudioBase(CancellationToken cancel)
    {
        if (!AudioPresent()) return new(null,null,null,null);
        var hash=AudioFingerprint(cancel);
        var file=Path.Combine(AudioFolder,ReceiptLeaf);
        AudioReceipt? receipt=null;
        string? receiptHash=null;
        if (Path.Exists(file))
        {
            var bytes=ReadFile(file,AudioDocumentLimit);
            receipt=JsonSerializer.Deserialize<AudioReceipt>(bytes,AudioFormat);
            ValidateReceipt(receipt);
            receiptHash=AudioHash(bytes);
        }
        var recipe=Path.Combine(AudioSources,Recipe);
        var inputs=Path.Exists(recipe) ? ReadAudioInputs(recipe,cancel,true) : null;
        return new(hash,inputs,receipt,receiptHash);
    }

    private static AudioRevision DescribeAudio(AudioBase before,string? loaded)
    {
        var receipt=before.Receipt;
        var source=before.Sources;
        AudioRevision Result(string state,string? problem=null,string[]? changed=null)=>
            new(state,source?.Digest,receipt?.Source,before.Bank,loaded,problem,changed ?? []);
        if (loaded!=before.Bank)
            return Result("bank-changed","The sound bank changed outside Studio. Reopen the project.");
        if (before.Bank==null) return Result("empty");
        if (receipt==null)
            return source==null ? Result("bank-only") :
                Result("unverified","This older bank has no source revision. Review and recook it once.");
        if (receipt.Bank!=before.Bank)
            return Result("bank-changed","The installed sound bank differs from its last cook. Review the current sources.");
        if (source==null) return Result("missing","Restore Assets/Audio/Sources/Bank.json.");
        if (receipt.Source==source.Digest) return Result("current");
        var hashes=receipt.Clips.ToDictionary(x=>x.Id,x=>x.Hash,StringComparer.Ordinal);
        List<string> changes=[];
        if (receipt.Manifest!=AudioHash(source.Manifest)) changes.Add(Recipe);
        foreach (var clip in source.Inputs)
        {
            if (!hashes.Remove(AudioId(clip.Wave.Id),out var hash) || hash!=clip.Hash)
                changes.Add(clip.Leaf+(clip.Hash==null ? " (missing)" : ""));
        }
        foreach (var id in hashes.Keys) changes.Add("#"+id+" (removed)");
        return Result("modified","The WAVE sources or audio recipe changed. Review and recook before exporting.",
                      changes.ToArray());
    }

    internal AudioRevision AudioStatus(string? loaded,CancellationToken cancel=default)
    {
        try { return DescribeAudio(ReadAudioBase(cancel),loaded); }
        catch (Exception error) when (error is IOException or InvalidDataException or JsonException or UnauthorizedAccessException)
        {
            return new("invalid",null,null,null,loaded,error.Message,[]);
        }
    }

    private ExportInputs IncludeSounds(ExportInputs plan,string? expected,CancellationToken cancel)
    {
        var before=ReadAudioBase(cancel);
        var revision=DescribeAudio(before,expected);
        if (revision.State=="unverified")
        {
            // Previous releases shipped an authored recipe but no receipt.
            // Compare a private recook before exporting these projects.
            using var verification=PrepareAudio(before,before.Sources!,[],cancel);
            if (verification.Catalog.FileHash!=before.Bank)
                throw new InvalidDataException("Audio sources changed since the legacy cook. Review and recook before exporting.");
        }
        else if (!revision.Fresh) throw new InvalidDataException(revision.Problem);
        if (before.Bank is not { } actual) return plan;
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

    internal SoundCatalog ImportSounds(string manifest,CancellationToken cancel)
    {
        using var lease=Lease();
        var before=ReadAudioBase(cancel);
        if (before.Bank!=null) throw new IOException("This project already has audio. Rebuild its installed recipe to make changes");
        var inputs=ReadAudioInputs(manifest,cancel);
        using var stage=PrepareAudio(before,inputs,[],cancel);
        PublishAudio(stage,cancel);
        return stage.Catalog;
    }

    internal SoundCatalog RecookSounds(string expected,CancellationToken cancel)
    {
        using var lease=Lease();
        var before=ReadAudioBase(cancel);
        if (before.Bank==null || !string.Equals(expected,before.Bank,StringComparison.OrdinalIgnoreCase))
            throw new IOException("The current bank no longer matches the expected SHA-256");
        var inputs=before.Sources ?? throw new InvalidDataException("Restore the audio recipe before rebuilding the bank");
        var installed=SoundCatalog.Inspect(AudioFile,cancel:cancel);
        using var stage=PrepareAudio(before,inputs,installed.Clips.Select(x=>x.Id),cancel);
        PublishAudio(stage,cancel);
        return stage.Catalog;
    }
}
