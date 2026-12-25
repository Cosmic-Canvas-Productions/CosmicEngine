using Cosmic.Studio;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.Tools;

internal sealed record GeneratedController(Take Take,string Asset,string Text,bool Matches);

internal sealed partial class GameWorkspace
{
    // Both Studio and headless exports use the same content-addressed asset
    // and generator. Reading either side never replaces a divergent file.
    internal GeneratedController CompareTimeline(string relative,string text,CharacterInfo? rig)
    {
        string normalized=text.TrimStart('\uFEFF').ReplaceLineEndings("\n");
        string header=normalized.Split('\n',2)[0];
        const string prefix=TimelineCode.Header;
        if (TimelineCode.Identify(relative) is not { } id || header.Length!=prefix.Length+64 ||
            !header.StartsWith(prefix,StringComparison.Ordinal) || !header[prefix.Length..].All(char.IsAsciiHexDigit))
            throw new InvalidDataException(relative+" · The selected script has no matching timeline header.");
        string hash=header[prefix.Length..];
        string asset=TimelineCode.PathTo(id,hash);
        string folder=Path.Combine(Root,"Assets");
        Regular(folder,true);
        Regular(Path.Combine(folder,"Timelines"),true);
        Regular(Path.Combine(folder,"Timelines",id.ToString("N")),true);
        var bytes=ReadFile(Path.Combine(Root,asset),MaximumCodeBytes);
        if (Convert.ToHexString(SHA256.HashData(bytes))!=hash)
            throw new InvalidDataException(asset+" · The timeline file has been modified outside Studio.");
        var take=JsonSerializer.Deserialize<Take>(bytes,Take.Format) ?? throw new InvalidDataException("Missing timeline.");
        take=take.ResolveBindings(rig);
        take.Validate(rig);
        if (take.Id!=id) throw new InvalidDataException("The selected script belongs to a different timeline.");
        string code=TimelineCode.Code(take,hash);
        if (code==normalized) return new(take,asset,code,true);
        if (take.SourceMesh==0 && take.Pose==null && take.Physics==null && TimelineCode.Code(take,hash,prior:true)==normalized)
            return new(take,asset,normalized,true);
        if (take.SourceMesh==0 && take.Pose==null && take.Physics==null && take.LegacyStateVersion==0 && TimelineCode.Code(take,hash,true)==normalized)
            return new(take with {LegacyStateVersion=TimelineCode.LegacyVersion(hash)},asset,normalized,true);
        return new(take,asset,code,false);
    }

    internal static InvalidDataException TimelineMismatch(string file)=>new(
        file+" · Timeline and script differ. Use Compare in the C# panel to review both versions.");

    internal void VerifyTimelines(CharacterInfo? rig,CancellationToken cancel)
    {
        Regular(Scripts,true);
        foreach (var path in Directory.EnumerateFiles(Scripts,"Timeline_*.cs"))
        {
            cancel.ThrowIfCancellationRequested();
            string relative="Scripts/"+Path.GetFileName(path);
            if (TimelineCode.Identify(relative) is not { } id) continue;
            string code=Utf8.GetString(ReadFile(path,MaximumCodeBytes));
            if (Generator(code)!=GeneratedSource.Timeline &&
                !Directory.Exists(Path.Combine(Root,"Assets","Timelines",id.ToString("N")))) continue;
            if (!CompareTimeline(relative,code,rig).Matches) throw TimelineMismatch(relative);
        }
    }
}

internal sealed partial class SceneTools
{
    internal CharacterInfo? TimelineRig=>project.Character;
}
