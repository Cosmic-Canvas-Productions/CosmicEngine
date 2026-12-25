using ModelContextProtocol;
using System.Text.Json;

namespace Cosmic.Tools;

internal sealed record WaveUse(string Id,string Source,string Object,string Script,uint Field);
internal sealed record WaveSave(string Profile,string Slot,string Revision,string? Tick,bool Compatible,string? Problem);
internal sealed record WaveDetails(string Id,string Name,string File,string Storage);
internal sealed record WaveInventory(AudioRevision Revision,uint Voices,WaveDetails[] Clips,string[] Retired,string[] Packages)
{
    public PublishedSound? LastExport { get; init; }
    public int TotalClips { get; init; }=Clips.Length;
    public int TotalPackages { get; init; }=Packages.Length;
    public int TotalRetired { get; init; }=Retired.Length;
}
internal sealed record WaveReview(string Revision,string Fingerprint,string FileHash,uint Voices,ulong DecodedBytes,
    SourceSound[] Clips,ulong ResidentBytes,ulong MappedBytes,string Sources,AudioRevision Previous,
    WaveUse[] References,WaveSave[] Checkpoints,string[] Missing,string[] Retired)
{
    public int Total { get; init; }=Clips.Length;
    public int TotalReferences { get; init; }=References.Length;
    public int TotalCheckpoints { get; init; }=Checkpoints.Length;
    public int TotalMissing { get; init; }=Missing.Length;
    public int TotalRetired { get; init; }=Retired.Length;
}
internal sealed record WaveSettings(ulong Id,string Name,SoundStorage Storage);
internal sealed record BankEdit(bool Update,WaveSource[] Add,WaveSource[] Replace,ulong[] Retire,
    WaveSettings[] Edit,uint Voices)
{
    internal string? ExpectedSources { get; init; }
    internal static BankEdit Install(WaveSource[] waves,uint voices)=>new(false,waves,[],[],[],voices);
}
internal sealed record SoundFields(ulong[] Required,Dictionary<uint,string> Fields);
internal sealed record SoundScope(SoundCatalog? Catalog,WaveUse[] Active,Dictionary<ulong,SoundFields> Scripts);

internal sealed partial class SceneTools
{
    internal SoundScope AudioScope(string revision)=>Access(()=>
    {
        if (Expected(revision).Playing) throw new McpException("Stop Play before editing audio.");
        var use=project.SoundUses().Select(x=>new WaveUse(Number(x.Sound),x.Source,Number(x.ObjectId),
            Number(x.Script),x.Field)).ToArray();
        var scripts=new Dictionary<ulong,SoundFields>();
        foreach (var script in project.ScriptTypes)
        {
            var fields=project.DescribeScript(script.Id).Where(x=>x.Asset==AssetKind.Sound).ToDictionary(x=>x.Id,x=>x.Name);
            var ids=project.RequiredSounds(script.Id);
            if (fields.Count!=0 || ids.Length!=0) scripts.Add(script.Id,new(ids,fields));
        }
        return new SoundScope(project.Sounds,use,scripts);
    });

    internal Snapshot CommitAudio(string revision,CancellationToken cancel,string? expected,PreparedSoundBank bank)=>Mutate(()=>
    {
        var current=Expected(revision);
        if (current.Playing) throw new McpException("Stop Play before editing audio.");
        var token=Guid.NewGuid().ToString("N");
        project.InstallSounds(current.Revision,expected,bank,cancel);
        session=token;
        return Describe(project.State);
    });
}

internal sealed partial class GameWorkspace
{
    internal WaveInventory SoundInventory(string? loaded,CancellationToken cancel)
    {
        using var lease=Lease();
        var before=ReadAudioBase(cancel);
        var status=DescribeAudio(before,loaded);
        WaveDetails[] clips=before.Sources?.Inputs.Select(x=>new WaveDetails(AudioId(x.Wave.Id),x.Wave.Name,
            x.Package ?? x.Leaf,DescribeStorage(x.Wave.Storage))).ToArray() ?? [];
        return new(status,before.Sources?.Voices ?? 32,clips,before.Receipt?.Retired ?? [],PackagedWaves(cancel))
            { LastExport=LastSoundExport(cancel) };
    }

    private AudioInputs ApplyAudioEdit(AudioBase before,SoundCatalog? installed,BankEdit edit,CancellationToken cancel)
    {
        if (edit.Update!=(before.Bank!=null))
            throw new InvalidOperationException(edit.Update ? "Install a sound bank first." :
                "This game already contains a sound bank. Choose an explicit update.");
        if (edit.Update && before.Sources==null)
            throw new InvalidOperationException("Restore Assets/Audio/Sources/Bank.json to edit a bank without its recipe.");
        if (edit.Add==null || edit.Replace==null || edit.Retire==null || edit.Edit==null)
            throw new InvalidDataException("Expected audio changes");
        var prior=before.Sources;
        if (edit.ExpectedSources!=null && prior?.Digest!=edit.ExpectedSources)
            throw new IOException("The source revision changed. Reopen the sound editor.");
        uint voices=edit.Voices==0 && prior!=null ? prior.Voices : edit.Voices;
        // A straight recook preserves the artist's original recipe bytes.
        if (prior!=null && edit.Add.Length==0 && edit.Replace.Length==0 && edit.Retire.Length==0 &&
            edit.Edit.Length==0 && prior.Voices==voices) return prior;
        var entries=prior?.Inputs.ToDictionary(x=>x.Wave.Id) ?? [];
        var used=entries.Keys.ToHashSet();
        if (installed!=null) used.UnionWith(installed.Clips.Select(x=>x.Id));
        used.UnionWith((before.Receipt?.Retired ?? []).Select(ReadSoundId));
        var touched=new HashSet<ulong>();
        AudioInput Original(ulong id)
        {
            if (!touched.Add(id) || !entries.TryGetValue(id,out var clip))
                throw new InvalidDataException($"Choose each installed sound once. Unknown or repeated sound {id}");
            return clip;
        }
        foreach (var id in edit.Retire)
        {
            Original(id);
            entries.Remove(id);
        }
        foreach (var settings in edit.Edit)
        {
            var clip=Original(settings.Id);
            entries[settings.Id]=clip with { Wave=clip.Wave with { Name=settings.Name,Storage=settings.Storage } };
        }
        AudioInput Selected(WaveSource wave,string leaf)
        {
            if (string.IsNullOrWhiteSpace(wave.File) || !wave.File.EndsWith(".wav",StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Choose a local WAVE file.");
            if (wave.File.StartsWith("Packages/",StringComparison.Ordinal)) return PackagedWave(wave,leaf,cancel);
            return new(wave,leaf,AudioDigest(wave.File,cancel,wave:true));
        }
        foreach (var replacement in edit.Replace)
        {
            var existing=Original(replacement.Id);
            entries[replacement.Id]=Selected(replacement,existing.Leaf);
        }
        var names=new HashSet<string>(prior?.Inputs.Select(x=>x.Leaf) ?? [],StringComparer.OrdinalIgnoreCase);
        foreach (var wave in edit.Add)
            if (wave.Id!=0 && !used.Add(wave.Id))
                throw new InvalidDataException($"Sound {wave.Id} is already in use or retired. Choose a new ID.");
        ulong available=1;
        foreach (var input in edit.Add.OrderBy(x=>x.Name,StringComparer.Ordinal).ThenBy(x=>x.File,StringComparer.Ordinal))
        {
            ulong id=input.Id;
            if (id==0)
            {
                while (used.Contains(available)) ++available;
                id=available++;
                used.Add(id);
            }
            string stem=AudioId(id),leaf=stem+".wav";
            int suffix=0;
            while (!names.Add(leaf) || Path.Exists(Path.Combine(AudioSources,leaf)))
                leaf=stem+"-"+(++suffix).ToString(System.Globalization.CultureInfo.InvariantCulture)+".wav";
            entries.Add(id,Selected(input with { Id=id },leaf));
        }
        var inputs=entries.Values.OrderBy(x=>x.Wave.Id).ToArray();
        var rows=inputs.Select(x=>new AudioSource(AudioId(x.Wave.Id),x.Wave.Name,x.Package ?? x.Leaf)
            { Storage=DescribeStorage(x.Wave.Storage) }).ToArray();
        var bytes=JsonSerializer.SerializeToUtf8Bytes(new AudioRecipe(2,voices,rows),AudioFormat);
        if (bytes.Length>AudioDocumentLimit) throw new InvalidDataException("Audio recipe exceeds its file limit");
        return AudioInputSet(bytes,voices,inputs);
    }

    // Stored scene and prefab references use the same schema supplied by the
    // trusted script registry. No constructors or behaviour callbacks run here.
    private WaveUse[] AudioReferences(SoundScope scope,CancellationToken cancel)
    {
        if (scope.Scripts.Count==0) return scope.Active;
        var result=new List<WaveUse>(scope.Active);
        void Document(string path,string label)
        {
            cancel.ThrowIfCancellationRequested();
            Regular(path);
            using var input=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
            if (input.Length is <1 or >Project.MaximumSceneBytes)
                throw new InvalidDataException("Invalid audio reference document. "+label);
            using var json=JsonDocument.Parse(input,new JsonDocumentOptions { MaxDepth=128,AllowDuplicateProperties=false });
            foreach (var item in json.RootElement.GetProperty("objects").EnumerateArray())
            {
                cancel.ThrowIfCancellationRequested();
                if (!item.TryGetProperty("scripts",out var list)) continue;
                string obj=item.GetProperty("id").GetString()!;
                foreach (var value in list.EnumerateArray())
                {
                    ulong script=ReadSoundId(value.GetString()!);
                    if (!scope.Scripts.TryGetValue(script,out var type)) continue;
                    foreach (ulong required in type.Required)
                        result.Add(new(AudioId(required),label,obj,AudioId(script),0));
                }
                if (!item.TryGetProperty("scriptFields",out var fields)) continue;
                foreach (var field in fields.EnumerateArray())
                {
                    ulong script=ReadSoundId(field.GetProperty("script").GetString()!);
                    uint key=field.GetProperty("id").GetUInt32();
                    if (!scope.Scripts.TryGetValue(script,out var type) || !type.Fields.TryGetValue(key,out var name))
                        continue;
                    var asset=AssetReference.Parse(AssetKind.Sound,field.GetProperty("value").GetString());
                    if (asset.IsSet) result.Add(new(AudioId(asset.Id),label+" · "+name,obj,AudioId(script),key));
                }
            }
        }
        Document(Scene,"Saved starting scene");
        if (ExportIndex() is { } levels)
            foreach (var level in levels.Levels) Document(levels.FileName(level.Id),"Level "+level.Id);
        foreach (var name in ScanPrefabs(cancel).Names)
        {
            var package=PackagedPrefab(name,cancel);
            var file=package?.Resolve(Root) ?? Path.Combine(Prefabs,name+PrefabSuffix);
            Document(file,"Prefab "+name);
        }
        return result.OrderBy(x=>x.Source,StringComparer.Ordinal).ThenBy(x=>x.Object,StringComparer.Ordinal)
            .ThenBy(x=>x.Script,StringComparer.Ordinal).ThenBy(x=>x.Field).ToArray();
    }

    private WaveSave[] CheckAudioSaves(PreparedSoundBank bank,CancellationToken cancel)
    {
        string root=Path.Combine(Root,"UserData");
        if (!Directory.Exists(root)) return [];
        Regular(root,true);
        var results=new List<WaveSave>();
        void Profile(string directory,string name)
        {
            Regular(directory,true);
            string game=Path.Combine(directory,Id.ToString("N"));
            if (!Directory.Exists(game)) return;
            Regular(game,true);
            foreach (var folder in Directory.EnumerateDirectories(game,"slot-*").Order(StringComparer.Ordinal))
            {
                cancel.ThrowIfCancellationRequested();
                Regular(folder,true);
                string text=Path.GetFileName(folder)[5..];
                if (!uint.TryParse(text,out var number) || text!=AudioId(number)) continue;
                try
                {
                    var selected=new GameSaveSlot(directory,Id,number).Read(cancel);
                    if (selected.Snapshot is not { } save) continue;
                    var issue=bank.CheckMixer(save);
                    var version=selected.Revision;
                    results.Add(new(name,text,$"{version.Latest}/{version.Selected}/{version.Digest}",AudioId(save.Tick),
                        issue==null,issue));
                }
                catch (Exception error) when (error is InvalidDataException or IOException or UnauthorizedAccessException)
                {
                    results.Add(new(name,text,"unreadable",null,false,error.Message));
                }
            }
        }
        Profile(root,"");
        foreach (var folder in Directory.EnumerateDirectories(root,"profile-*").Order(StringComparer.Ordinal))
        {
            string name=Path.GetFileName(folder)[8..];
            if (name.Length is >=1 and <=48 && name.All(c=>c is >= 'a' and <= 'z' or >= '0' and <= '9' or '-' or '_'))
                Profile(folder,name);
        }
        return results.ToArray();
    }

    internal WaveReview StudioSounds(SceneTools tools,string revision,WaveSource[] waves,uint voices,string? expected,
        CancellationToken cancel,Action<string> progress,Action? publishing=null,Action? published=null) =>
        StudioSounds(tools,revision,BankEdit.Install(waves,voices),expected,cancel,progress,publishing,published);

    internal WaveReview StudioSounds(SceneTools tools,string revision,BankEdit edit,string? expected,
        CancellationToken cancel,Action<string> progress,Action? publishing=null,Action? published=null)
    {
        tools.RequireEditing(revision);
        using var lease=Lease();
        var scope=tools.AudioScope(revision);
        progress("Checking the installed bank, recipe and source revisions");
        var before=ReadAudioBase(cancel);
        var previous=DescribeAudio(before,scope.Catalog?.FileHash);
        if (previous.Loaded!=previous.Installed) throw new IOException(previous.Problem);
        var desired=ApplyAudioEdit(before,scope.Catalog,edit,cancel);
        progress("Converting WAVE sources to 48 kHz");
        var known=scope.Catalog?.Clips.Select(x=>x.Id).ToArray() ?? [];
        using var stage=PrepareAudio(before,desired,known,cancel);
        var catalog=stage.Catalog;
        progress("Checking scene references, prefabs and saved mixers");
        // A Windows replacement source must be closed before File.Replace.
        // Validate privately, then open the installed generation inside the
        // rollback boundary while the previous project engine stays live.
        var references=AudioReferences(scope,cancel);
        var absent=references.Where(x=>!catalog.TryFind(ReadSoundId(x.Id),out _)).Select(x=>x.Id)
            .Distinct().Order(StringComparer.Ordinal).ToArray();
        var retired=known.Where(id=>!catalog.TryFind(id,out _)).Select(AudioId).ToArray();
        WaveSave[] saves;
        using (var preview=new PreparedSoundBank(stage.Bank,SoundCatalog.MaxDecodedBytes,cancel))
        {
            if (preview.Catalog.FileHash!=catalog.FileHash) throw new IOException("The prepared sound bank changed");
            saves=CheckAudioSaves(preview,cancel);
        }
        var key=AudioHash(JsonSerializer.SerializeToUtf8Bytes(new {
            project=Id,revision,before.Bank,source=before.Sources?.Digest,before.ReceiptHash,
            desired.Digest,catalog.FileHash,stage.LedgerHash,references,saves
        }));
        if (expected!=null)
        {
            if (expected!=key) throw new IOException("The sound inputs, references or saves changed. Review the current clips again.");
            if (absent.Length!=0) throw new InvalidOperationException("Resolve missing sound references before publication. "+
                string.Join(", ",absent.Take(16)));
            publishing?.Invoke();
            VerifyAudioStage(stage,cancel);
            tools.RequireEditing(revision);
            // The project remains available while disk I/O runs. Only the
            // final revision check and engine swap take the scene lock.
            PublishVerifiedAudio(stage,()=>
            {
                using var installed=new PreparedSoundBank(AudioFile,SoundCatalog.MaxDecodedBytes,CancellationToken.None);
                if (installed.Catalog.FileHash!=catalog.FileHash) throw new IOException("Installed audio revision changed");
                revision=tools.CommitAudio(revision,CancellationToken.None,before.Bank,installed).Revision;
            });
            published?.Invoke();
        }
        else tools.RequireEditing(revision);
        return new(revision,key,catalog.FileHash,catalog.Voices,catalog.DecodedBytes,catalog.Clips.Select(SourceSound.Describe).ToArray(),
            catalog.ResidentBytes,catalog.MappedBytes,desired.Digest,previous,references,saves,absent,retired);
    }
}
