using System.Text.Json;

namespace Cosmic.Tools;

internal sealed partial class GameWorkspace
{
    // A build is useful to Studio only after its schema agrees with the
    // scene and its history. Keep that particular dependency closure
    // outside bin/ so the next SDK rebuild cannot invalidate the fallback.
    private sealed record Receipt(Guid Project,Guid Folder,string Sources,string Managed,string Native,string? Compiler);
    private string Builds=>Path.Combine(Cache,"ScriptBuilds");
    private string Latest=>Path.Combine(Builds,"Accepted.json");
    private string Bundle(Guid id)=>Path.Combine(Builds,id.ToString("N"));

    private void EnsureBuilds()
    {
        Directory.CreateDirectory(Cache);
        Regular(Cache,true);
        Directory.CreateDirectory(Builds);
        Regular(Builds,true);
    }

    private Receipt? LoadReceipt()
    {
        EnsureBuilds();
        if (!File.Exists(Latest)) return null;
        var item=JsonSerializer.Deserialize<Receipt>(ReadFile(Latest,4096));
        if (item==null || item.Project!=Id || item.Folder==Guid.Empty ||
            item.Sources is not {Length:64} || item.Managed is not {Length:64} || item.Native is not {Length:64})
            throw new InvalidDataException("Invalid Studio build receipt");
        return item;
    }

    private ScriptImage LoadBundle(Receipt item,CancellationToken cancel)
    {
        string folder=Bundle(item.Folder);
        Regular(folder,true);
        string file=Path.Combine(folder,"Game.dll");
        Regular(file);
        var image=new ScriptImage(file,cancel,inspect:false);
        if (image.Name!="Game" || image.Digest!=item.Managed || image.NativeDigest!=item.Native)
            throw new InvalidDataException("A cached game library changed after its build");
        return image;
    }

    // Only remove files known to the dependency reader and only after
    // checking the old digest. Leave externally changed files alone. A
    // running game in a second window can still need its native imports.
    private void Retire(Receipt item)
    {
        try
        {
            var image=LoadBundle(item,default);
            if (image.HasNativeLibraries) return;
            string folder=Bundle(item.Folder);
            foreach (var file in image.ManagedFileNames)
            {
                string path=Path.Combine(folder,file);
                Regular(path);
                File.Delete(path);
            }
            if (!Directory.EnumerateFileSystemEntries(folder).Any()) Directory.Delete(folder);
        }
        catch (Exception error) when (CacheIssue(error))
        { Console.Error.WriteLine("Could not retire a previous Studio build. "+error.Message); }
    }

    private static bool CacheIssue(Exception error)=>error is IOException or InvalidDataException or
        BadImageFormatException or UnauthorizedAccessException or JsonException or ArgumentException or NotSupportedException;

    // Publish a tiny, replaceable reference to the immutable build only
    // after the active script set changed. If that final write fails the
    // new code is still live. The user must see a cache warning, not a
    // misleading build failure.
    private string? Accept(Receipt current,Receipt? old)
    {
        string temp=Path.Combine(Builds,"."+Guid.NewGuid().ToString("N")+".part");
        bool owned=false;
        try
        {
            using (var file=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                owned=true;
                JsonSerializer.Serialize(file,current);
                file.Flush(true);
            }
            if (File.Exists(Latest)) Regular(Latest);
            File.Move(temp,Latest,overwrite:true);
            owned=false;
            if (old!=null && old.Folder!=current.Folder) Retire(old);
            return null;
        }
        catch (Exception error) when (CacheIssue(error))
        { return "Scripts are active. Could not remember this build for the next launch. "+error.Message; }
        finally
        {
            if (owned)
            {
                try { File.Delete(temp); }
                catch (Exception error) when (CacheIssue(error)) { Console.Error.WriteLine(error.Message); }
            }
        }
    }

    private (Receipt Tag,ScriptImage Image) StoreBundle(string output,string sources,string? compiler,CancellationToken cancel)
    {
        Regular(output,true);
        string file=Path.Combine(output,"Game.dll");
        Regular(file);
        var original=new ScriptImage(file,cancel,inspect:false);
        if (original.Name!="Game") throw new InvalidDataException("The project must produce Game.dll");
        var tag=new Receipt(Id,Guid.NewGuid(),sources,original.Digest,original.NativeDigest,compiler);
        string folder=Bundle(tag.Folder);
        if (Path.Exists(folder)) throw new IOException("Build folder collision");
        Directory.CreateDirectory(folder);
        try
        {
            original.WriteBundle(folder,cancel);
            return (tag,LoadBundle(tag,cancel));
        }
        catch
        {
            try { Directory.Delete(folder,recursive:true); }
            catch (Exception error) when (CacheIssue(error)) { Console.Error.WriteLine(error.Message); }
            throw;
        }
    }
}
