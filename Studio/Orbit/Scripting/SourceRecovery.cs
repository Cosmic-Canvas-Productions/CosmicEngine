using Cosmic.Tools;
using System.Text;
using System.Text.Json;

namespace Cosmic.Studio;
internal sealed partial class SourcePane
{
    internal sealed record Draft(string Path,string Base,string Text);
    private string RecoveryFolder=>Path.Combine(s.Profile.Workspace,"SourceRecovery");
    private readonly string owner=Guid.NewGuid().ToString("N");
    private DiskScene? owned;
    private long backed=-1;
    internal string? CheckpointFile=>owned?.FileName;
    internal async Task Checkpoint()
    {
        if (opened==null || !Dirty || version==backed || closed) return;
        long before=version;
        var copy=new Draft(opened.Path,opened.Digest,Input.Text);
        if (copy.Text.Length>GameWorkspace.MaximumCodeBytes || Encoding.UTF8.GetByteCount(copy.Text)>GameWorkspace.MaximumCodeBytes)
            throw new InvalidDataException("This draft exceeds 1 MiB. Shorten it for recovery and save.");
        var temp=await Task.Run(()=>
        {
            Directory.CreateDirectory(RecoveryFolder);
            if ((File.GetAttributes(RecoveryFolder)&FileAttributes.ReparsePoint)!=0)
                throw new IOException("Use a regular profile directory for drafts.");
            return SceneStorage.Snapshot(RecoveryFolder,hash=>$"{DateTime.UtcNow.Ticks:x16}.{owner}.{hash}.draft",
                stream=>JsonSerializer.Serialize(stream,copy,StudioProfile.Json),s.Token);
        },s.Token);
        if (closed) return;
        if (!Dirty || opened?.Path!=copy.Path) {Retire(temp);return;}
        var prior=owned;
        owned=temp;
        backed=before;
        if (prior!=null) Retire(prior);
    }
    private void Retire(DiskScene file)
    {
        try
        {
            if (Path.GetDirectoryName(file.FileName)==RecoveryFolder && Path.GetFileName(file.FileName).Contains("."+owner+".") &&
                File.Exists(file.FileName) && (File.GetAttributes(RecoveryFolder)&FileAttributes.ReparsePoint)==0 &&
                SceneStorage.Matches(file)) File.Delete(file.FileName);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException)
        {s.Report("Private draft retained · "+e.Message,true);}
    }
    internal void ClearCheckpoint()
    {
        if (owned!=null) Retire(owned);
        owned=null;
        backed=-1;
    }
    private Draft ReadDraft(string file)
    {
        string[] fields=Path.GetFileName(file).Split('.');
        if (Path.GetDirectoryName(file)!=RecoveryFolder || (File.GetAttributes(RecoveryFolder)&FileAttributes.ReparsePoint)!=0 ||
            fields is not [{Length:16},{Length:32},{Length:64},"draft"] || !Guid.TryParseExact(fields[1],"N",out _) ||
            !fields[2].All(char.IsAsciiHexDigit) || new FileInfo(file).Length>8L<<20)
            throw new InvalidDataException("Invalid draft file.");
        var data=SceneStorage.Read(file,fields[2]);
        var value=JsonSerializer.Deserialize<Draft>(data.Bytes,StudioProfile.Json);
        if (value is not {Path.Length:>0 and <=1024,Text.Length:<=GameWorkspace.MaximumCodeBytes,Base.Length:64} ||
            !value.Base.All(char.IsAsciiHexDigit) || value.Text.Contains('\0'))
            throw new InvalidDataException("Damaged C# draft.");
        return value;
    }
    private Task Recover()
    {
        if (!Directory.Exists(RecoveryFolder)) throw new InvalidOperationException("No C# recovery files for this workspace.");
        var files=Directory.EnumerateFiles(RecoveryFolder,"*.draft").Take(512).OrderDescending().ToArray();
        if (files.Length==0) throw new InvalidOperationException("No C# recovery files for this workspace.");
        var choices=new List<Choice<string>>();
        foreach (var file in files.Take(64))
        {
            try
            {
                var value=ReadDraft(file);
                choices.Add(new(value.Path,File.GetLastWriteTime(file).ToString("g"),file,"script"));
            }
            catch(Exception e) when (e is JsonException or IOException or InvalidDataException or UnauthorizedAccessException or ArgumentException)
            {s.Report("Unrecognized recovery file retained · "+e.Message,true);}
        }
        if (choices.Count==0) throw new IOException("No verified drafts. Review the recovery folder.");
        new Picker<string>("Recover a private C# draft",()=>choices,file=>_=s.TryAsync(()=>Restore(file))).Show(Owner);
        return Task.CompletedTask;
    }
    internal async Task Restore(string file)
    {
        if (!await Review()) return;
        await Work(async ()=>
        {
            var (snapshot,disk)=await Task.Run(()=>
            {
                var source=ReadDraft(file);
                return (source,Files.Read(source.Path,s.Token));
            },s.Token);
            Show(disk);
            Input.Text=snapshot.Text;
            if (Dirty && snapshot.Base!=disk.Digest) changed=disk;
            Refresh();
            if (changed==null) Status("Recovered a private draft. Review before saving. The original recovery file is retained.");
        });
    }
}
