using System.Security.Cryptography;
using System.Text;
using Cosmic.UI;

namespace Cosmic.Tools;

// All three sources are ordinary project files. Each is guarded by its own
// byte hash. The generated component additionally names its complete inputs.
internal enum ScreenPart { Layout, Styles, Theme }
internal sealed record ScreenFile(string Relative,string? Text,string? Digest,bool Bom);
internal sealed record ScreenFiles(string Name,ScreenFile Layout,ScreenFile Styles,ScreenFile Theme)
{
    internal bool Packaged=>Layout.Relative.StartsWith("Packages/",StringComparison.Ordinal);
    internal ScreenFile this[ScreenPart part]=>part switch
    {ScreenPart.Layout=>Layout,ScreenPart.Styles=>Styles,ScreenPart.Theme=>Theme,_=>throw new ArgumentOutOfRangeException(nameof(part))};
    internal string Fingerprint=>Digest(string.Join("\0",new[]{Name,Layout.Text,Styles.Text,Theme.Text}
        .Select(x=>x==null ? "-" : "+"+x.ReplaceLineEndings("\n"))));
    internal static string Digest(string text)=>Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(text)));
    internal string Type=>"Screen_"+Name;
    internal string Script=>"Scripts/"+Type+".cs";
    internal const string Marker="// Cosmic screen 1 ";
    // The v1 generator stores a single portable component in the sealed
    // source. Read its data without running the script's static initializer.
    // This also covers screens published before build-time action checks.
    internal static int[] RequiredActions(string path,string source)
    {
        const string prefix="Component.Load(System.Convert.FromBase64String(\"";
        const string suffix="\"))";
        int start=source.IndexOf(prefix,StringComparison.Ordinal);
        int end=start<0 ? -1 : source.IndexOf(suffix,start+prefix.Length,StringComparison.Ordinal);
        if (end<0 || source.LastIndexOf(prefix,StringComparison.Ordinal)!=start)
            throw new InvalidDataException(path+" · Missing or ambiguous cooked screen. Publish the layout again.");
        try
        {
            var component=Component.Load(Convert.FromBase64String(source[(start+prefix.Length)..end]));
            return Enumerable.Range(0,component.Count).Where(i=>component.Control(i)==Kind.Button)
                .Select(i=>component.Style(i).Action).Distinct().Order().ToArray();
        }
        catch (Exception error) when (error is FormatException or IOException or InvalidDataException or ArgumentException)
        {
            throw new InvalidDataException(path+" · Invalid cooked screen. "+error.Message,error);
        }
    }
    internal string Seal(string body)=>Marker+Name+" "+Fingerprint+" "+Digest(body)+"\n"+body;
    internal static (string Name,string Hash) Check(string path,string source)
    {
        var lines=source.ReplaceLineEndings("\n").Split('\n',2);
        if (!lines[0].StartsWith(Marker,StringComparison.Ordinal) || lines.Length!=2)
            throw new InvalidDataException(path+" · Unrecognized generated component. Preserve the source and choose a different name.");
        var keys=lines[0][Marker.Length..].Split(' ');
        if (keys.Length!=3 || keys[1].Length!=64 || keys[2]!=Digest(lines[1]) || path!="Scripts/Screen_"+keys[0]+".cs")
            throw new InvalidDataException(path+" · Modified generated code. Keep handwritten changes in a separate partial class.");
        return (keys[0],keys[1]);
    }
}

internal sealed partial class GameWorkspace
{
    private string ScreenRoot
    {
        get
        {
            Regular(Root,true);
            string assets=Path.Combine(Root,"Assets");
            Regular(assets,true);
            string folder=Path.Combine(assets,"UI");
            if (Path.Exists(folder)) Regular(folder,true);
            return folder;
        }
    }
    internal static void ScreenName(string name)
    {
        CheckName(name);
        if (name.Length>56) throw new ArgumentException("Choose a screen name of up to 56 characters.");
    }
    internal string[] ScreenNames()
    {
        var folder=ScreenRoot;
        var names=new List<string>();
        foreach (var path in Features(default).Keys.Where(p=>p.EndsWith(".cui",StringComparison.Ordinal)))
        {
            if (names.Count>=1024) throw new InvalidDataException("Too many UI documents.");
            names.Add(Path.GetFileNameWithoutExtension(path));
        }
        if (Directory.Exists(folder))
        foreach (var file in Directory.EnumerateFiles(folder,"*.cui"))
        {
            Regular(file);
            string name=Path.GetFileNameWithoutExtension(file);
            ScreenName(name);
            if (names.Count>=1024) throw new InvalidDataException("Too many UI documents.");
            names.Add(name);
        }
        if (names.Distinct(StringComparer.OrdinalIgnoreCase).Count()!=names.Count)
            throw new InvalidDataException("Keep one screen name across Assets/UI and embedded features.");
        return names.Order(StringComparer.Ordinal).ToArray();
    }
    internal ScreenFiles ReadScreen(string name)
    {
        ScreenName(name);
        string folder=ScreenRoot;
        var features=Features(default);
        if (features.TryGetValue("Assets/UI/"+name+".cui",out var layout) &&
            Path.GetFileNameWithoutExtension(layout.Path)!=name)
            throw new InvalidDataException("Open the screen with its exact name. "+layout.Relative);
        ScreenFile Read(string extension)
        {
            string relative="Assets/UI/"+name+extension;
            string file=Path.Combine(folder,name+extension);
            FeatureFile? locked=null;
            if (layout!=null)
            {
                if (Path.Exists(file)) throw new InvalidDataException("Conflicting local screen and package. "+relative);
                features.TryGetValue(relative,out locked);
                relative="Packages/"+layout.Package+"/"+relative;
                if (locked==null) return new(relative,null,null,false);
                file=locked.Resolve(Root);
            }
            else if (!Path.Exists(file)) return new(relative,null,null,false);
            var bytes=ReadFile(file,MaximumCodeBytes);
            string hash=Convert.ToHexString(SHA256.HashData(bytes));
            if (locked!=null && hash!=locked.Digest) throw new IOException(relative+" changed. Review the package lock.");
            var data=bytes.AsSpan();
            bool bom=data.StartsWith(Encoding.UTF8.Preamble);
            if (bom) data=data[Encoding.UTF8.Preamble.Length..];
            if (data.Contains((byte)0)) throw new InvalidDataException(relative+" · Expected UTF-8 data.");
            return new(relative,Utf8.GetString(data),hash,bom);
        }
        return new(name,Read(".cui"),Read(".cstyle"),Read(".ctheme"));
    }
    internal ScreenFiles SaveScreen(ScreenFiles expected,ScreenPart part,string text,CancellationToken cancel,Action check)
    {
        if (text.Length>MaximumCodeBytes || text.Contains('\0') || string.IsNullOrWhiteSpace(text))
            throw new InvalidDataException("Expected 1 byte to 1 MiB of XML data.");
        using var lease=Lease();
        var current=ReadScreen(expected.Name);
        if (current.Packaged) throw new IOException("Update this screen in the embedded package and review the new lock.");
        if (current!=expected) throw new IOException("The screen or one of its companion files changed. Compare both versions.");
        var source=current[part];
        var bytes=Utf8.GetBytes(text);
        if (source.Bom) bytes=[..Encoding.UTF8.Preamble,..bytes];
        if (bytes.Length>MaximumCodeBytes) throw new InvalidDataException("The UI document exceeds 1 MiB.");
        cancel.ThrowIfCancellationRequested();
        check();
        Directory.CreateDirectory(ScreenRoot);
        string file=Path.Combine(ScreenRoot,Path.GetFileName(source.Relative));
        if (source.Digest==null) SceneStorage.Create(file,stream=>stream.Write(bytes),cancel);
        else if (text!=source.Text)
        {
            if (!savedScripts.TryGetValue(source.Relative,out var previous) || previous.Digest!=source.Digest)
                previous=new(file,source.Digest);
            var saved=SceneStorage.UpdateScript(previous,bytes,cancel);
            savedScripts[source.Relative]=saved.Scene;
            if (saved.Warning!=null) throw new IOException(saved.Warning);
        }
        var result=ReadScreen(current.Name);
        if (result[part].Text!=text || Enum.GetValues<ScreenPart>().Any(i=>i!=part && current[i]!=result[i]))
            throw new IOException("The screen changed during publication. Review the saved and current revisions.");
        return result;
    }

    internal void EnsureScreenApi(string trustedAssembly,CancellationToken cancel,Action check)
    {
        using var lease=Lease();
        Regular(Root,true);
        Regular(Path.Combine(Root,"API"),true);
        var api=ReadFile(trustedAssembly,16*1024*1024);
        var destination=Path.Combine(Root,"API","Cosmic.UI.dll");
        if (!File.Exists(destination))
        {
            check();
            SceneStorage.Create(destination,stream=>stream.Write(api),cancel);
        }
        if (!api.AsSpan().SequenceEqual(ReadFile(destination,16*1024*1024)))
            throw new IOException("API/Cosmic.UI.dll is from a different build. Use a matched kit or upgrade a copy.");
    }
    internal ScreenActions[] VerifyScreens(CancellationToken cancel)
    {
        Regular(Scripts,true);
        var screens=new List<ScreenActions>();
        foreach (var path in Directory.EnumerateFiles(Scripts,"Screen_*.cs"))
        {
            cancel.ThrowIfCancellationRequested();
            string code=Utf8.GetString(ReadFile(path,MaximumCodeBytes)).TrimStart('\ufeff');
            if (!code.StartsWith(ScreenFiles.Marker,StringComparison.Ordinal)) continue;
            var (name,digest)=ScreenFiles.Check("Scripts/"+Path.GetFileName(path),code);
            var files=ReadScreen(name);
            if (files.Layout.Text==null || files.Fingerprint!=digest)
                throw new InvalidDataException(files.Layout.Relative+" · Screen or style changed since cooking. Publish again before export.");
            var actions=ScreenFiles.RequiredActions(files.Script,code);
            if (actions.Length!=0) screens.Add(new(name,actions));
        }
        return screens.OrderBy(screen=>screen.Screen,StringComparer.Ordinal).ToArray();
    }
}
