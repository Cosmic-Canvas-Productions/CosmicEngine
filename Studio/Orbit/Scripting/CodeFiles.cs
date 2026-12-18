using Cosmic.Tools;
using System.Security.Cryptography;
using System.Text;

namespace Cosmic.Studio;

// The desktop and MCP server share the editor-source reader and writer.
// Only the transport decides who may invoke them. Authoring inside a
// package always requires a separate, reviewed change to the package lock.
internal sealed class CodeFiles(StudioWindow host)
{
    private readonly Dictionary<string,DiskScene> saved=new(StringComparer.Ordinal);
    private static readonly UTF8Encoding utf8=new(false,true);
    private static string Digest(byte[] bytes)=>Convert.ToHexString(SHA256.HashData(bytes));
    internal GameWorkspace Game=>!host.Extensions.Safe && host.Session.Game is {} game ? game :
        throw new InvalidOperationException("Open a trusted game to work with C# files.");

    internal EditorSnapshot Local(CancellationToken cancel)
    {
        if (!host.Extensions.Trusted) throw new InvalidOperationException("Enable local editor tools to access Editor scripts.");
        var directory=AssetOperations.Child(Game.Root,"Editor");
        return EditorCompiler.Inspect(new("local",directory,host.Extensions.Advanced),cancel);
    }

    internal string[] List(CancellationToken cancel)
    {
        var paths=Game.Capture(cancel).Files.Select(f=>f.Path).ToList();
        if (host.Extensions.Trusted) paths.AddRange(Local(cancel).Sources.Keys.Select(p=>"Editor/"+p));
        return paths.OrderBy(f=>f,StringComparer.OrdinalIgnoreCase).ToArray();
    }
    internal ScriptText Read(string path,CancellationToken cancel)
    {
        if (!path.StartsWith("Editor/",StringComparison.Ordinal)) return Game.ReadScript(path,cancel);
        var snapshot=Local(cancel);
        if (!snapshot.Sources.TryGetValue(path[7..],out var bytes))
            throw new FileNotFoundException("Choose a listed editor file.");
        if (bytes.Length>GameWorkspace.MaximumCodeBytes || bytes.AsSpan().Contains((byte)0))
            throw new InvalidDataException("Open up to 1 MiB of UTF-8 C# source.");
        return new(path,Digest(bytes),utf8.GetString(bytes).TrimStart('\ufeff'));
    }

    internal ScriptSave WriteTool(string relative,string digest,string content,CancellationToken cancel,Action check)
    {
        if (!relative.StartsWith("Editor/",StringComparison.Ordinal) || !relative.EndsWith(".cs",StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("Choose an editor script.");
        if (string.IsNullOrWhiteSpace(content) || content.Length>GameWorkspace.MaximumCodeBytes || content.Contains('\0'))
            throw new InvalidDataException("Supply nonempty UTF-8 C# up to 1 MiB.");
        var game=Game;
        using var lease=game.Lease();
        var snapshot=Local(cancel);
        string file=relative[7..];
        snapshot.Sources.TryGetValue(file,out var prior);
        if (digest!=(prior==null ? "absent" : Digest(prior))) throw new IOException("Stale editor source digest. Read it again.");
        if (prior==null)
        {
            GameWorkspace.CheckName(Path.GetFileNameWithoutExtension(file));
            if (file!=Path.GetFileNameWithoutExtension(file)+".cs") throw new ArgumentException("Create Editor/<Name>.cs first.");
        }
        var bytes=utf8.GetBytes(content);
        if (prior!=null && prior.AsSpan().StartsWith(Encoding.UTF8.Preamble) && !bytes.AsSpan().StartsWith(Encoding.UTF8.Preamble))
            bytes=[..Encoding.UTF8.Preamble,..bytes];
        if (bytes.Length>GameWorkspace.MaximumCodeBytes || prior==null && snapshot.Sources.Count>=512 ||
            snapshot.Sources.Sum(pair=>pair.Value.Length)-(prior?.Length ?? 0)+bytes.Length>8*1024*1024)
            throw new InvalidDataException("Local editor source budget exceeded.");
        check();
        Directory.CreateDirectory(snapshot.Unit.Root);
        string path=AssetOperations.Child(game.Root,relative);
        if (prior==null && Path.Exists(path)) throw new IOException("Use the original file spelling.");
        cancel.ThrowIfCancellationRequested();
        if (!host.Extensions.Trusted || host.Extensions.Safe) throw new InvalidOperationException("Editor source access changed.");
        check();
        if (prior!=null && prior.AsSpan().SequenceEqual(bytes)) return new(relative,digest,null);
        WrittenScene result;
        if (prior==null) result=new(SceneStorage.Create(path,stream=>stream.Write(bytes),cancel));
        else
        {
            var old=saved.GetValueOrDefault(relative);
            if (old?.Digest!=digest) old=new(path,digest);
            result=SceneStorage.UpdateScript(old,bytes,cancel);
        }
        saved[relative]=result.Scene;
        return new(relative,result.Scene.Digest,result.Warning);
    }
}
