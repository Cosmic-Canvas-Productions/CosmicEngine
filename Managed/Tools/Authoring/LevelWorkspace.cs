using ModelContextProtocol;

namespace Cosmic.Tools;

internal sealed record LevelEdit(Revision Revision,LevelLibrary? Index,uint Document)
{
    internal string Version=>Index?.Digest ?? "none";
}

internal sealed record LevelWritten(uint Id,string Version,Snapshot State,string? Warning);

// The scene token and the level list identify different resources. Require
// both on writes. Rotating the session after a registry commit invalidates
// old commands without discarding the active scene's edit history.
internal sealed partial class SceneTools
{
    internal LevelEdit EditLevels(Guid game,string revision,string? version=null)=>Access(()=>
    {
        if (game==Guid.Empty || project.GameId!=game) throw new McpException("Open the matching game project");
        var state=Expected(revision);
        if (state.Playing) throw new McpException("Stop play before editing the level list");
        var edit=new LevelEdit(state.Revision,project.RegisteredLevels,project.EditLevel);
        if (version!=null && version!=edit.Version) throw new McpException("The level list changed. Inspect it again.");
        return edit;
    });

    internal void WriteLevel(Guid game,string revision,LevelEdit edit,Stream file,CancellationToken cancel)
    {
        var current=EditLevels(game,revision,edit.Version);
        if (current!=edit) throw new McpException("The document changed before capture");
        project.WriteAuthored(edit.Revision,file,cancel);
    }

    internal Snapshot CommitLevels(Guid game,string revision,LevelEdit edit,LevelLibrary? next,
        CancellationToken cancel,Action publish)=>Mutate(()=>
    {
        var current=EditLevels(game,revision,edit.Version);
        if (current!=edit) throw new McpException("The document changed during capture");
        string token=ReferenceEquals(next,edit.Index) ? session : Guid.NewGuid().ToString("N");
        cancel.ThrowIfCancellationRequested();
        project.PublishLevels(edit.Revision,edit.Index,next,publish);
        session=token;
        return Describe(project.State);
    });
}

internal sealed partial class GameWorkspace
{
    internal static ReadOnlySpan<byte> BlankScene=>"""
        {"cosmicScene":1,"lastId":"1","objects":[{"id":"1","parent":"0","name":"Camera",
        "local":[1,0,0,0,0,1,0,0,0,0,1,0,0,1,6,1],"camera":{"verticalFovRadians":1.04}}]}
        """u8;

    private string AssetRoot=>Path.Combine(Root,"Assets");
    private string LevelFolder=>Path.Combine(AssetRoot,LevelLibrary.Folder);
    private string LevelList=>Path.Combine(AssetRoot,LevelLibrary.Manifest);
    private DiskScene? lastList;
    internal static bool SameFile(string a,string b)=>string.Equals(Path.GetFullPath(a),Path.GetFullPath(b),
        OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal);

    private void CheckLevelRoot(LevelLibrary? expected)
    {
        if (expected!=null && !SameFile(expected.Root,AssetRoot))
            throw new InvalidOperationException("The level list belongs to another workspace");
        if (ExportIndex()?.Digest!=expected?.Digest)
            throw new IOException("The level list changed on disk. Reopen this project.");
    }

    internal string LevelFile(LevelEdit edit,uint id)
    {
        var index=edit.Index;
        if (id==0) return Scene;
        if (index==null || !SameFile(index.Root,AssetRoot) || !index.Contains(id))
            throw new InvalidOperationException("Choose a registered level");
        return index.FileName(id);
    }

    // Only canonical registered paths can be saved through the level API.
    // Arbitrary local files and remote scene copies have no write authority.
    internal uint? RegisteredDocument(LevelEdit edit,string? path)
    {
        var index=edit.Index;
        if (path==null) return null;
        if (SameFile(path,Scene)) return 0;
        if (index!=null)
            foreach (var item in index.Levels)
                if (SameFile(path,LevelFile(edit,item.Id))) return item.Id;
        return null;
    }

    internal DiskImage ReadLevel(LevelEdit edit,uint id)
    {
        var index=edit.Index;
        CheckLevelRoot(index);
        string file=LevelFile(edit,id);
        if (id!=0) Regular(LevelFolder,true);
        string? pin=id==0 ? null : index!.Get(id).Sha256;
        return SceneStorage.Read(file,pin?.ToUpperInvariant());
    }

    private uint NextLevel(LevelLibrary? index)
    {
        uint last=index==null ? 0 : index.Levels.Max(item=>item.Id);
        // Keep IDs increasing. Skip an unused file left by a crash,
        // never pick it up as part of this project or replace its bytes.
        for (int attempt=0;attempt<1024;++attempt)
        {
            if (last==uint.MaxValue-1) last=0;
            uint id=++last;
            if (index?.Contains(id)!=true && !Path.Exists(Path.Combine(LevelFolder,LevelLibrary.Leaf(id))))
                return id;
        }
        throw new IOException("Inspect unregistered files in the Levels folder before adding a level");
    }

    internal Task<LevelWritten> CreateLevel(SceneTools tools,string revision,string version,string name,
        bool blank,CancellationToken cancel) =>
        Task.Run(()=>ChangeLevels(tools,revision,version,null,name,blank,cancel),cancel);

    internal Task<LevelWritten> RenameLevel(SceneTools tools,string revision,string version,uint id,
        string name,CancellationToken cancel) =>
        Task.Run(()=>ChangeLevels(tools,revision,version,id,name,false,cancel),cancel);

    private LevelWritten ChangeLevels(SceneTools tools,string revision,string version,uint? rename,
        string name,bool blank,CancellationToken cancel)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(version);
        ArgumentException.ThrowIfNullOrWhiteSpace(name);
        if (name.Length>80 || name.Trim()!=name || name.Any(char.IsControl) ||
            name.Equals("Start",StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("Choose a level name of 1–80 characters other than Start");
        _=Utf8.GetByteCount(name);
        if (rename==null && Animation is {Slots:0})
            throw new InvalidOperationException("Set animation.slots in Game.cosmicproject and reopen before adding levels");
        var edit=tools.EditLevels(Id,revision,version);
        using var lease=Lease();
        CheckLevelRoot(edit.Index);
        cancel.ThrowIfCancellationRequested();
        var entries=edit.Index?.Levels.Select(item=>edit.Index.Get(item.Id)).ToList() ?? [];
        if (entries.Any(item=>item.Id!=rename && item.Name.Equals(name,StringComparison.OrdinalIgnoreCase)))
            throw new ArgumentException("A level already uses this name");
        uint id;
        string? scene=null;
        if (rename.HasValue)
        {
            id=rename.Value;
            int at=entries.FindIndex(item=>item.Id==id);
            if (at<0) throw new InvalidOperationException("Choose a registered level to rename");
            if (entries[at].Name==name) throw new ArgumentException("Choose a different name");
            entries[at]=entries[at] with { Name=name };
        }
        else
        {
            if (entries.Count>=LevelLibrary.MaximumLevels) throw new InvalidOperationException("The level list is full");
            Directory.CreateDirectory(LevelFolder);
            Regular(LevelFolder,true);
            id=NextLevel(edit.Index);
            scene=Path.Combine(LevelFolder,LevelLibrary.Leaf(id));
            entries.Add(new(id,name));
        }

        var (next,bytes)=LevelLibrary.Encode(AssetRoot,entries.ToArray());
        DiskScene? previous=null;
        if (edit.Index!=null)
        {
            string digest=edit.Index.Digest.ToUpperInvariant();
            previous=lastList?.Digest==digest ? lastList : new(LevelList,digest);
        }
        void Write(Stream stream)
        {
            if (blank) stream.Write(BlankScene);
            else tools.WriteLevel(Id,revision,edit,stream,cancel);
        }
        Snapshot? state=null;
        var written=SceneStorage.Register(LevelList,previous,bytes,scene,scene==null ? null : Write,cancel,install=>
        {
            Regular(Root,true);
            Regular(AssetRoot,true);
            if (scene!=null) Regular(LevelFolder,true);
            state=tools.CommitLevels(Id,revision,edit,next,cancel,install);
        });
        lastList=written.Scene;
        return new(id,next.Digest,state!,written.Warning);
    }

    internal WrittenScene SaveLevel(SceneTools tools,string revision,string version,uint id,DiskScene source,
        CancellationToken cancel)
    {
        var edit=tools.EditLevels(Id,revision,version);
        if (edit.Document!=id || !SameFile(source.FileName,LevelFile(edit,id)))
            throw new InvalidOperationException("Open this level before saving it");
        if (id!=0 && edit.Index!.Get(id).Sha256!=null)
            throw new InvalidOperationException("This level has a pinned digest. Create a copy to save edits.");
        using var lease=Lease();
        CheckLevelRoot(edit.Index);
        if (id!=0) Regular(LevelFolder,true);
        return SceneStorage.SaveLevel(source,stream=>tools.WriteLevel(Id,revision,edit,stream,cancel),cancel,install=>
        {
            CheckLevelRoot(edit.Index);
            if (id!=0) Regular(LevelFolder,true);
            _=tools.CommitLevels(Id,revision,edit,edit.Index,cancel,install);
        });
    }
}
