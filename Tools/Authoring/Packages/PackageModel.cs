using System.Globalization;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;

namespace Cosmic.Tools.Packages;

[JsonConverter(typeof(JsonStringEnumConverter<PackageScope>))]
internal enum PackageScope { Engine,Project,User }

[JsonConverter(typeof(JsonStringEnumConverter<SourceKind>))]
internal enum SourceKind { Kit,Folder,Archive,Git,Registry,Embedded }

// Authored source names and immutable release identities are intentionally
// separate. A tag or range is never consulted while restoring a lock.
internal sealed record Source(SourceKind Kind,string Location="",string? Ref=null,string? Subfolder=null);
internal sealed record Requirement(string Id,string Range,Source Source);
internal sealed record Worker(string File,string Protocol,string Architecture,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] ModelDecoder? Decoder=null);
internal sealed record Descriptor(int Format,string Id,string Version,string Title,string License,
    Dictionary<string,string> Dependencies,string Description="",string Engine="*",string? Avalonia=null,
    string[]? Permissions=null,string[]? Native=null,string[]? BuildHooks=null,Worker? Worker=null);
internal sealed record Manifest(int Format,Requirement[] Requirements,Dictionary<string,Source>? Origins=null);
internal sealed record BaseRelease(string Id,string Version,string Hash,Source Origin,string? Commit=null);
internal sealed record Locked(string Id,string Version,string Hash,Source Origin,string? Commit,
    Dictionary<string,string> Dependencies,BaseRelease? Base=null);
internal sealed record Lockfile(int Format,string Manifest,Locked[] Packages);
internal sealed record Release(Descriptor Package,string Hash,string Archive);
internal sealed record Catalog(int Format,Release[] Releases);
internal sealed record Review(string Id,string Title,string Version,string Hash,string Origin,
    string[] Actions,string[] Warnings,string[] Files);
internal sealed record Conflict(string File,string Original,string Mine,string Incoming,bool Overlap);

internal static partial class Data
{
    internal static readonly JsonSerializerOptions Json=new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase,WriteIndented=true,AllowDuplicateProperties=false,
        UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow,MaxDepth=20,
        RespectNullableAnnotations=true,RespectRequiredConstructorParameters=true
    };
    internal static T Decode<T>(byte[] value) where T:class =>
        JsonSerializer.Deserialize<T>(value,Json) ?? throw new InvalidDataException("Empty package document.");
    internal static byte[] Encode<T>(T value)=>JsonSerializer.SerializeToUtf8Bytes(value,Json);
    internal static string Hash(ReadOnlySpan<byte> content)=>Convert.ToHexString(SHA256.HashData(content));
    internal static string Fingerprint<T>(T value)=>Hash(Encode(value));
    internal static bool IsHash(string value)=>value is { Length:64 } && value.All(char.IsAsciiHexDigitUpper);

    internal static void Regular(string path,bool directory=false)
    {
        var attrs=File.GetAttributes(path);
        if ((attrs&FileAttributes.ReparsePoint)!=0 || ((attrs&FileAttributes.Directory)!=0)!=directory)
            throw new InvalidDataException("A linked or unexpected package path was refused. "+path);
    }
    internal static byte[] Read(string file,int limit=4*1024*1024)
    {
        Regular(file);
        using var stream=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
        if (stream.Length>limit) throw new InvalidDataException("Package file exceeds its limit. "+file);
        byte[] bytes=new byte[stream.Length];
        stream.ReadExactly(bytes);
        return bytes;
    }

    [GeneratedRegex(@"^[a-z][a-z0-9-]{0,47}(?:\.[a-z][a-z0-9-]{0,47}){1,7}$",RegexOptions.CultureInvariant)]
    private static partial Regex Identifier();
    internal static string Id(string value)
    {
        if (string.IsNullOrEmpty(value) || value.Length>120 || value.Any(char.IsControl) ||
            !Identifier().IsMatch(value) || !PackageTree.SafeName(value))
            throw new InvalidDataException("Use a lowercase reverse-domain package ID. "+value);
        return value;
    }
    internal static bool Reserved(string id)=>id.StartsWith("com.cosmic.",StringComparison.Ordinal) || id=="com.cosmic";
    internal static void Check(Descriptor p)
    {
        if (p.Format!=1 || string.IsNullOrWhiteSpace(p.License) || p.License.Length>128 ||
            string.IsNullOrWhiteSpace(p.Title) || p.Title.Length>96 || p.Title.Any(char.IsControl) ||
            p.Description.Length>4096 || p.Dependencies.Count>64)
            throw new InvalidDataException("Package format 1 requires a title, license, version and bounded dependencies.");
        Id(p.Id);
        _=Semver.Parse(p.Version);
        _=Semver.Accepts(p.Engine,Semver.Parse(p.Version),true);
        foreach (var (id,range) in p.Dependencies)
        {
            Id(id);
            _=Semver.Accepts(range,Semver.Parse(p.Version));
        }
        foreach (var list in new[]{p.Permissions,p.Native,p.BuildHooks})
            if (list!=null && (list.Length>32 || list.Any(s=>string.IsNullOrWhiteSpace(s) || s.Length>256 || s.Any(char.IsControl))))
                throw new InvalidDataException("Invalid package execution metadata.");
        foreach (var name in (p.Native ?? []).Concat(p.BuildHooks ?? [])) PackageTree.PathName(name);
        if (p.Worker is { } worker)
        {
            PackageTree.PathName(worker.File);
            if (!worker.File.StartsWith("Worker/",StringComparison.Ordinal) ||
                !worker.File.EndsWith(".exe",StringComparison.OrdinalIgnoreCase) || worker.Architecture!="win-x64")
                throw new InvalidDataException("Unsupported worker executable.");
            if (worker is {Protocol:ModelDecoder.Protocol,Decoder:{ } decoder}) decoder.Validate();
            else if (worker is not {Protocol:"cosmic.thumbnail.v1",Decoder:null})
                throw new InvalidDataException("Unsupported worker contract.");
        }
    }
}

internal readonly record struct Semver(int Major,int Minor,int Patch,string? Pre) : IComparable<Semver>
{
    private static bool Numeric(string part)=>part.Length!=0 && part.All(char.IsAsciiDigit);
    private static int Number(string part)=>Numeric(part) && (part=="0" || part[0]!='0') &&
        int.TryParse(part,NumberStyles.None,CultureInfo.InvariantCulture,out int value) && value<1_000_000
        ? value : throw new InvalidDataException("Invalid semantic version part "+part+".");
    internal static Semver Parse(string version)
    {
        if (string.IsNullOrWhiteSpace(version) || version.Length>96) throw new InvalidDataException("Missing package version.");
        var words=version.Split('-',2);
        var parts=words[0].Split('.');
        string? pre=words.Length==2 ? words[1] : null;
        if (parts.Length!=3 || pre?.Split('.').Any(p=>p.Length==0 || !p.All(c=>char.IsAsciiLetterOrDigit(c) || c=='-') ||
            Numeric(p) && p.Length>1 && p[0]=='0')==true) throw new InvalidDataException("Invalid semantic version "+version+".");
        return new(Number(parts[0]),Number(parts[1]),Number(parts[2]),pre);
    }

    public int CompareTo(Semver b)
    {
        int n=Major.CompareTo(b.Major);
        if (n==0) n=Minor.CompareTo(b.Minor);
        if (n==0) n=Patch.CompareTo(b.Patch);
        if (n!=0) return n;
        if (Pre==null || b.Pre==null) return (Pre==null).CompareTo(b.Pre==null);
        var left=Pre.Split('.');
        var right=b.Pre.Split('.');
        for (int i=0;i<Math.Min(left.Length,right.Length);i++)
        {
            if (left[i]==right[i]) continue;
            bool a=Numeric(left[i]),other=Numeric(right[i]);
            if (a!=other) return a ? -1 : 1;
            if (a && left[i].Length!=right[i].Length) return left[i].Length.CompareTo(right[i].Length);
            return string.CompareOrdinal(left[i],right[i]);
        }
        return left.Length.CompareTo(right.Length);
    }

    internal static bool Accepts(string range,Semver v,bool engine=false)
    {
        if (string.IsNullOrWhiteSpace(range) || range.Length>192) throw new InvalidDataException("Invalid version range.");
        bool include=engine || v.Pre==null || range.Contains('-');
        if (range=="*") return include;
        if (range.EndsWith(".x",StringComparison.Ordinal))
        {
            string[] digits=range[..^2].Split('.');
            if (digits.Length>2) throw new InvalidDataException("Invalid wildcard "+range);
            var major=Number(digits[0]);
            int? minor=digits.Length==2 ? Number(digits[1]) : null;
            return include && major==v.Major && (minor==null || v.Minor==minor);
        }
        if (range[0] is '^' or '~')
        {
            var a=Parse(range[1..]);
            return include && v.CompareTo(a)>=0 && a.Major==v.Major &&
                ((range[0]=='^' && a.Major!=0) || a.Minor==v.Minor &&
                    (range[0]=='~' || a.Minor!=0 || v.Patch==a.Patch));
        }
        if (range[0] is '[' or '(' && range[^1] is ']' or ')')
        {
            var parts=range[1..^1].Split(',',StringSplitOptions.TrimEntries);
            if (parts.Length!=2) throw new InvalidDataException("Expected a bounded interval.");
            var min=Parse(parts[0]);
            var max=Parse(parts[1]);
            if (max.CompareTo(min)<0) throw new InvalidDataException("Reversed version interval.");
            return include && v.CompareTo(min)>=(range[0]=='[' ? 0 : 1) && v.CompareTo(max)<=(range[^1]==']' ? 0 : -1);
        }
        return v==Parse(range);
    }
}
