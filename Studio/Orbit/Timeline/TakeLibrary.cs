using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed record SavedTake(Take Take,string Digest,string Source,string Asset);
internal sealed record ControllerChange(ulong Object,string Revision,ulong[] Remove,ulong[] After,string Name);
internal sealed class TakeLibrary(Session s)
{
    internal const string Marker=GameWorkspace.TimelineMarker;
    private const string Header=TimelineCode.Header;
    private static string PathTo(Guid id,string hash)=>TimelineCode.PathTo(id,hash);
    private GameWorkspace Game=>s.Game!=null && s.Extensions?.Safe!=true && !s.Options.Safe ? s.Game :
        throw new InvalidOperationException("Use a trusted project for generated scripts.");
    internal static string Schedule(Take take)=>TimelineCode.Schedule(take);
    internal static string Code(Take take,string hash,bool legacy=false)=>TimelineCode.Code(take,hash,legacy);
    internal static bool Matches(Take take,string hash,string source)=>TimelineCode.Matches(take,hash,source);
    internal static Guid? Identify(string file)=>TimelineCode.Identify(file);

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
        var generated=game.CompareTimeline(source.Path,source.Text,s.Project.Character);
        if (!generated.Matches) throw GameWorkspace.TimelineMismatch(source.Path);
        return new(generated.Take,source.Digest,source.Path,generated.Asset);
    }

    internal SavedTake Publish(Take take,SavedTake? prior,string revision,CancellationToken cancel,Action? check=null,
        ulong mesh=0)
    {
        var game=Game;
        var rig=s.Project.Character;
        take.Validate(rig);
        var existing=prior!=null ? Open(take.Id,cancel) : null;
        if (prior!=null && (prior.Take.Id!=take.Id || existing!.Digest!=prior.Digest))
            throw new IOException("The timeline script changed. Open the saved version or fork this take.");
        take=take.BindForPublish(rig,existing?.Take,mesh);
        take=take with { LegacyStateVersion=existing!=null && Schedule(take)==Schedule(existing.Take)
            ? existing.Take.LegacyStateVersion : 0 };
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
            take.Match(s.Project.Character,s.Project.AnimationTarget(actor));
            if (take.Physics is {} drive) drive.Match(item.Body,take.Roots);
            else if (take.Roots.Length!=0 && item.Body!=null)
                throw new InvalidOperationException("Choose a matching physics track in Take settings or attach this root motion to an object without a body.");
            var remove=item.Scripts.Where(id=>id!=take.Script &&
                types.Any(type=>type.Id==id && (take.Skinned && type.Animated ||
                    take.Roots.Length!=0 && type.ControlsTransform))).ToArray();
            var after=item.Scripts.Except(remove).ToList();
            if (!after.Contains(take.Script)) after.Add(take.Script);
            var metadata=types.ToDictionary(t=>t.Id);
            bool pooled=after.Any(id=>metadata[id].PoolSize!=0);
            for (ulong parent=item.Parent;parent!=0 && !pooled;)
            {
                var ancestor=s.Project.Find(parent);
                pooled=ancestor.Scripts.Any(id=>metadata[id].PoolSize!=0);
                parent=ancestor.Parent;
            }
            if (pooled)
                foreach (var id in after)
                    if (metadata[id] is {Persistent:true,TransientWhenPooled:false})
                        throw new InvalidOperationException($"Object {actor} belongs to a pool. Script {id} needs a transient lifetime. "+
                            "Republish an older generated controller before attaching it.");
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
