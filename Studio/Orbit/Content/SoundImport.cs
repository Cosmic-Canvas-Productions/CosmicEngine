using Avalonia.Platform.Storage;
using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Studio;
internal sealed partial class Session
{
    private void ConfigureSoundOutput()
    {
        Player.Stream.AllowOutput=Project.Sounds!=null && Options.LocalSoundOutput;
        Player.Stream.EnableOutput(Player.Stream.AllowOutput);
    }

    internal async Task<WaveReview> SoundBank(string revision,WaveSource[] waves,uint voices,string? expected,
        CancellationToken cancel,AgentLink? link=null)
    {
        if (Game is not {} game || !Ready || Project.Sounds!=null || Extensions?.Safe==true || Writing || State.Playing)
            throw new InvalidOperationException("Choose a trusted, stopped project without an installed sound bank.");
        Tools.RequireEditing(revision);
        bool install=expected!=null;
        const string relative="Assets/Audio/Game.caudio";
        link?.Target(relative);
        var bank=await Activity.Run(install ? "Install game audio" : "Review WAVE sources",
            job=>Task.Run(()=>game.StudioSounds(Tools,revision,waves,voices,expected,job.Token,
                message=>job.Update(message),()=>
                {
                    job.Committing("Installing sound bank");
                    link?.Publishing();
                },()=>link?.Published(relative)),job.Token),cancel,actor:link?.Actor ?? "Studio",
            target:game.AudioFile,estimate:800L<<20,exclusive:true,revision:revision,
            summary:r=>$"{r.Clips.Length} clips · {r.Voices} voices · {r.DecodedBytes:N0} bytes",parent:link?.Parent);
        if (!install) return bank;
        ConfigureSoundOutput();
        if (link==null) Activity.Record("Studio","Installed audio",bank.FileHash,ActivityState.Saved,bank.Revision,game.AudioFile);
        Refresh();
        Report($"Installed {bank.Clips.Length} sound(s) · Assets/Audio");
        return bank;
    }
}

internal sealed partial class ProjectPane
{
    internal async Task ImportAudio()
    {
        var items=await Owner.StorageProvider.OpenFilePickerAsync(new(){Title="Choose WAVE files for the sound bank",AllowMultiple=true,
            FileTypeFilter=[new FilePickerFileType("WAVE audio"){Patterns=["*.wav"]}]});
        if (items.Count==0) return;
        var waves=items.Select((source,i)=>new WaveSource((ulong)i+1,Path.GetFileNameWithoutExtension(source.Name),
            source.TryGetLocalPath() ?? throw new InvalidDataException("Choose a local WAVE file."))).ToArray();
        await ImportAudio(waves,32);
    }
    internal async Task<WaveReview?> ImportAudio(WaveSource[] waves,uint voices)
    {
        string revision=s.Tools.Status().Revision;
        var review=await s.SoundBank(revision,waves,voices,null,s.Token);
        string clips=string.Join("\n",review.Clips.Select(c=>$"#{c.Id}    {c.Name}   ·   {c.Seconds:F2} s    {c.Channels} ch"));
        int choice=await Ask(Owner,"Review sound bank",
            $"{review.Clips.Length} clips    ·    {review.Voices} voices    ·    48 kHz\n{review.DecodedBytes:N0} decoded bytes\n\n"+
            clips+"\n\nStudio will copy the selected WAVE files and recipe to Assets/Audio/Sources and install a new bank. "+
            "Use the clip IDs in gameplay code. Keep these files together when moving your project.","Cancel","Install audio");
        if (choice!=2) return null;
        return await s.SoundBank(revision,waves,voices,review.Fingerprint,s.Token);
    }
    internal void SoundPicker()
    {
        var bank=s.Project.Sounds ?? throw new InvalidOperationException("Import a WAVE bank first.");
        new Picker<SoundClip>("Game audio",()=>bank.Clips.Select(c=>new Choice<SoundClip>(c.Name,
            $"#{c.Id}  ·  {c.Seconds:F2} s  ·  {c.Channels} ch",c,"audio")),clip=>
        {
            var popup=new Window{Title=clip.Name+"  ·  Sound",Width=455,Height=245,MinWidth=360,MinHeight=215,
                Background=PanelBg,ShowInTaskbar=false,WindowStartupLocation=WindowStartupLocation.CenterOwner};
            var id=Entry(clip.Id+"UL");
            id.IsReadOnly=true;
            var panel=Column(Label(clip.Name,16,Fore,true),
                Label($"{clip.Frames:N0} frames    {clip.Channels} ch    48 kHz    {clip.Seconds:N3} s",13,Muted),
                Label("Clip ID for C#"),id,Label("Assets/Audio/Game.caudio",12,Muted),ActionButton("Close",popup.Close));
            panel.Spacing=7;
            popup.Content=Surface(panel,PanelBg,18);
            popup.Show(Owner);
            id.Focus();
            id.SelectAll();
        }).Show(Owner);
    }
}

internal sealed record IncomingWave(string Id,string Name,string File);
internal sealed partial class OrbitAgent
{
    private Task<WaveReview> SoundJob(string revision,IncomingWave[] clips,uint voices,string? expected,CancellationToken cancel)=>
        Ui(()=>
        {
            var game=Editable(false);
            if (clips is not {Length:>=1 and <=256}) throw new McpException("Choose 1–256 WAVE clips.");
            var incoming=AssetOperations.Child(game.Root,"Incoming");
            var sources=clips.Select(c=>
            {
                if (c==null || !c.File.EndsWith(".wav",StringComparison.OrdinalIgnoreCase))
                    throw new McpException("Choose a WAVE file relative to Incoming.");
                return new WaveSource(Numeric(c.Id),c.Name,AssetOperations.Child(incoming,c.File));
            }).ToArray();
            return Session.SoundBank(revision,sources,voices,expected,cancel,Link);
        },cancel).Unwrap();

    [McpServerTool(Name="studio_review_audio",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Decode a proposed first sound bank from WAVE files relative to Incoming. Set unique positive decimal IDs and names. The fingerprint binds all source bytes and decoded samples. The game stays unchanged.")]
    public Task<WaveReview> ReviewAudio(string revision,IncomingWave[] clips,CancellationToken cancellationToken,uint voices=32)=>
        SoundJob(revision,clips,voices,null,cancellationToken);

    [McpServerTool(Name="studio_import_audio",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Install and load the exact previously reviewed WAVE bank. Supply the same clips and voices plus the fingerprint. This cannot replace an existing sound bank. Refresh the scene revision afterward.")]
    public Task<WaveReview> ImportAudio(string revision,IncomingWave[] clips,string fingerprint,CancellationToken cancellationToken,uint voices=32)=>
        SoundJob(revision,clips,voices,fingerprint ?? throw new McpException("Supply the inspected fingerprint."),cancellationToken);
}
