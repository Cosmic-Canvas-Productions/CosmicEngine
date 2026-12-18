using System.Globalization;
using System.Numerics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed record SavedTake(Take Take,string Digest,string Source,string Asset);
internal sealed record ControllerChange(ulong Object,string Revision,ulong[] Remove,ulong[] After,string Name);
internal sealed class TakeLibrary(Session s)
{
    private const string Header="// Cosmic timeline 1 ";
    private static string PathTo(Guid id,string hash)=>$"Assets/Timelines/{id:N}/{hash}.cosanim";
    private GameWorkspace Game=>s.Game!=null && s.Extensions?.Safe!=true && !s.Options.Safe ? s.Game :
        throw new InvalidOperationException("Use a trusted project for generated scripts.");
    private static string Resource(string name)
    {
        using var file=typeof(TakeLibrary).Assembly.GetManifestResourceStream("Cosmic."+name) ??
            throw new InvalidDataException("This installation is missing the "+name+" timeline template.");
        using var reader=new StreamReader(file);
        return reader.ReadToEnd().ReplaceLineEndings("\n").Trim();
    }
    private static string Code(Take take,string hash)
    {
        static string Number(float n)=>n.ToString("R",CultureInfo.InvariantCulture)+"f";
        static string Vector(Vector3 v)=>$"new({Number(v.X)},{Number(v.Y)},{Number(v.Z)})";
        static string Flag(bool value)=>value ? "true" : "false";
        string ns="Cosmic.Authored.T"+take.Id.ToString("N");
        string curve=Resource("Motion").Replace("namespace Cosmic.Studio.Motion;","namespace "+ns+";");
        string component=Resource("Controller")
            .Replace("__Name__",take.Type)
            .Replace("__Script__",take.Script.ToString(CultureInfo.InvariantCulture))
            .Replace("__Base__",take.Skinned ? "AnimatedBehaviour" : "Behaviour,ISaveState")
            .Replace("__Save__",take.Skinned ? "protected override" : "public")
            .Replace("__Version__",(Convert.ToUInt32(hash[..8],16) | 1u).ToString(CultureInfo.InvariantCulture))
            .Replace("__Duration__",take.Duration.ToString(CultureInfo.InvariantCulture))
            .Replace("__Loop__",Flag(take.Loop))
            .Replace("__Roots__",string.Join(",\n        ",take.Roots.Select(k=>FormattableString.Invariant(
                $"new({k.Tick},{Vector(k.Position)},{Vector(k.Rotation)},{Vector(k.Scale)},Ease.{k.Ease})"))))
            .Replace("__States__",string.Join(",\n        ",take.States.Select(k=>FormattableString.Invariant(
                $"new({k.Tick},{k.Clip},{k.Start},{k.Fade},{Flag(k.Loop)})"))))
            .Replace("__Events__",string.Join(",\n        ",take.Events.Select(k=>FormattableString.Invariant(
                $"new({k.Tick},{JsonSerializer.Serialize(k.Name)})"))));
        return Header+hash+"\n// Generated from "+PathTo(take.Id,hash)+". Edit the take in Studio.\n"+curve+"\n\n"+component+"\n";
    }

    internal static Guid? Identify(string file)
    {
        const string prefix="Scripts/Timeline_";
        if (!file.StartsWith(prefix,StringComparison.Ordinal) || !file.EndsWith(".cs",StringComparison.Ordinal)
            || !Guid.TryParseExact(file.AsSpan(prefix.Length,file.Length-prefix.Length-3),"N",out var id)) return null;
        return id;
    }

    internal Choice<Guid>[] List(CancellationToken cancel)
    {
        var game=Game;
        var list=new List<Choice<Guid>>();
        foreach (var file in game.Capture(cancel).Files)
        {
            if (Identify(file.Path) is not {} id) continue;
            cancel.ThrowIfCancellationRequested();
            string name=Path.GetFileNameWithoutExtension(file.Path);
            try
            {
                string header=Encoding.UTF8.GetString(Read(AssetOperations.Child(game.Root,file.Path))).Split('\n',2)[0].TrimEnd('\r');
                if (header.Length==Header.Length+64 && header.StartsWith(Header,StringComparison.Ordinal) &&
                    header[Header.Length..].All(char.IsAsciiHexDigit))
                {
                    var asset=Read(AssetOperations.Child(game.Root,PathTo(id,header[Header.Length..])));
                    using var data=JsonDocument.Parse(asset);
                    if (data.RootElement.TryGetProperty("Name",out var label) && label.ValueKind==JsonValueKind.String)
                        name=label.GetString()!;
                }
            }
            catch (Exception ex) when (ex is IOException or InvalidOperationException or JsonException or InvalidDataException)
            {name="Unavailable · "+name;}
            list.Add(new(name,file.Path,id,"play"));
        }
        return list.ToArray();
    }

    private static string Hash(byte[] bytes)=>Convert.ToHexString(SHA256.HashData(bytes));
    private static byte[] Read(string path)
    {
        using var stream=File.OpenRead(path);
        if (stream.Length is <1 or >1048576) throw new InvalidDataException("Invalid timeline size.");
        byte[] data=new byte[stream.Length];
        stream.ReadExactly(data);
        return data;
    }
    internal SavedTake Open(Guid id,CancellationToken cancel)
    {
        var game=Game;
        var source=game.ReadScript($"Scripts/Timeline_{id:N}.cs",cancel);
        string header=source.Text.Split('\n',2)[0].TrimEnd('\r');
        if (header.Length!=Header.Length+64 || !header.StartsWith(Header,StringComparison.Ordinal) ||
            header[Header.Length..].Any(c=>!char.IsAsciiHexDigit(c)))
            throw new InvalidDataException("The selected script has no matching timeline header.");
        string hash=header[Header.Length..];
        string relative=PathTo(id,hash);
        var bytes=Read(AssetOperations.Child(game.Root,relative));
        var take=JsonSerializer.Deserialize<Take>(bytes,Take.Format) ?? throw new InvalidDataException("Missing timeline.");
        take.Validate(s.Project.Character);
        if (take.Id!=id || hash!=Hash(bytes) || Code(take,hash)!=source.Text.ReplaceLineEndings("\n"))
            throw new InvalidDataException("Timeline and script differ. Preserve the modified script and open a matching pair.");
        return new(take,source.Digest,source.Path,relative);
    }

    internal SavedTake Publish(Take take,SavedTake? prior,string revision,CancellationToken cancel,Action? check=null)
    {
        var game=Game;
        take.Validate(s.Project.Character);
        if (prior!=null && (prior.Take.Id!=take.Id || Open(take.Id,cancel).Digest!=prior.Digest))
            throw new IOException("The timeline script changed. Open the saved version or fork this take.");
        s.Tools.RequireEditing(revision);
        var bytes=JsonSerializer.SerializeToUtf8Bytes(take,Take.Format);
        string hash=Hash(bytes);
        string code=Code(take,hash);
        string asset=PathTo(take.Id,hash);
        string file=AssetOperations.Child(game.Root,asset);
        if (bytes.Length>1048576) throw new InvalidDataException("The take exceeds 1 MiB.");
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        if (!File.Exists(file)) SceneStorage.Create(file,stream=>stream.Write(bytes),cancel);
        if (Hash(Read(file))!=hash) throw new IOException("The timeline file has been modified outside Studio.");
        var saved=game.Generate(take.Type,prior?.Digest,code,cancel,()=>
        {
            s.Tools.RequireEditing(revision);
            check?.Invoke();
        });
        if (saved.Warning!=null) throw new IOException(saved.Warning);
        return new(take,saved.Digest,saved.Path,asset);
    }

    internal ControllerChange Review(ulong actor,SavedTake saved,string revision)
    {
        var game=Game;
        if (game.AcceptedSources!=game.Capture(s.Token).Digest || Open(saved.Take.Id,s.Token).Digest!=saved.Digest)
            throw new InvalidOperationException("Build this revision before attaching.");
        lock (s.Tools.Commands)
        {
            s.Tools.RequireEditing(revision);
            var item=s.Project.Find(actor);
            var take=saved.Take;
            var types=s.Project.ScriptTypes;
            if (!types.Any(t=>t.Id==take.Script && t.Animated==take.Skinned))
                throw new InvalidOperationException("The compiled controller is unavailable.");
            if (take.Skinned && item.Mesh?.Asset!=s.Project.Character!.Mesh)
                throw new InvalidOperationException("This take needs the skinned mesh.");
            if (take.Roots.Length!=0 && item.Body!=null)
                throw new InvalidOperationException("Put root animation on a transform without a physics body.");
            var remove=item.Scripts.Where(id=>take.Skinned && id!=take.Script &&
                types.Any(type=>type.Animated && type.Id==id)).ToArray();
            var after=item.Scripts.Except(remove).ToList();
            if (!after.Contains(take.Script)) after.Add(take.Script);
            return new(actor,revision,remove,after.ToArray(),item.Name);
        }
    }

    internal void Attach(SavedTake saved,ControllerChange change)
    {
        var fresh=Review(change.Object,saved,change.Revision);
        if (!fresh.After.SequenceEqual(change.After) || !fresh.Remove.SequenceEqual(change.Remove))
            throw new InvalidOperationException("The attachment list changed. Review it again.");
        lock (s.Tools.Commands)
        {
            if (s.Edits.Pending>0 && fresh.Remove.Length>0)
                throw new InvalidOperationException("Finish pending fields before replacing a component.");
            if (!s.Project.Find(change.Object).Scripts.SequenceEqual(change.After))
                s.Tools.Scripts(change.Revision,change.Object.ToString(),change.After.Select(id=>id.ToString()).ToArray());
        }
    }
}
