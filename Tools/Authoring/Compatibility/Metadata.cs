using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;

namespace Cosmic.Tools;

// Inspection reads data files only. It never loads an assembly from the
// inspected directory, evaluates MSBuild or follows project-provided paths.
internal static class Metadata
{
    internal static readonly JsonSerializerOptions Json = new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase, MaxDepth=12, AllowDuplicateProperties=false,
        RespectNullableAnnotations=true, RespectRequiredConstructorParameters=true,
        UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
    };

    internal static readonly StringComparer Paths = OperatingSystem.IsWindows()
        ? StringComparer.OrdinalIgnoreCase : StringComparer.Ordinal;

    internal static void Require(bool test, string message)
    {
        if (!test) throw new InvalidDataException(message);
    }

    internal static bool IsDigest(string? text) => text is {Length:64} && text.All(char.IsAsciiHexDigit);
    internal static bool IsKey(string? text) => text is {Length:>0 and <=64} &&
        char.IsAsciiLetterLower(text[0]) && text.All(c=>char.IsAsciiLetterLower(c) || char.IsAsciiDigit(c) || c=='-');

    // Same device and trailing-character rules as Engine/Content/Files.cpp.
    internal static bool LocalName(string part)
    {
        if (part.Length==0 || part.TrimEnd(' ','.')!=part || part.Any(c=>c<' ' || c==127) ||
            part.IndexOfAny(Path.GetInvalidFileNameChars())>=0) return false;
        var stem=part.Split('.',2)[0].TrimEnd(' ').ToUpperInvariant();
        if (stem is "CON" or "PRN" or "AUX" or "NUL" or "CONIN$" or "CONOUT$") return false;
        return stem.Length!=4 || stem[..3] is not ("COM" or "LPT") ||
            !(char.IsAsciiDigit(stem[3]) || stem[3] is '¹' or '²' or '³');
    }

    internal static string Hash(ReadOnlySpan<byte> data) => Convert.ToHexString(SHA256.HashData(data));

    internal static string HashFile(string path, long limit=1L<<30)
    {
        using var stream=Read(path,limit);
        return Convert.ToHexString(SHA256.HashData(stream));
    }

    internal static string DirectoryPath(string input)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(input);
        var directory=new DirectoryInfo(Path.GetFullPath(input));
        for (var part=directory; part!=null; part=part.Parent)
            Regular(part.FullName,true);
        return Path.TrimEndingDirectorySeparator(directory.FullName);
    }

    internal static void Regular(string path,bool directory=false)
    {
        var attrs=File.GetAttributes(path);
        if ((attrs&FileAttributes.ReparsePoint)!=0 || directory!=((attrs&FileAttributes.Directory)!=0))
            throw new InvalidDataException($"Expected an ordinary {(directory ? "directory" : "file")} at {path}");
    }

    internal static bool Exists(string path)
    {
        try { _=File.GetAttributes(path); return true; }
        catch (FileNotFoundException) { return false; }
        catch (DirectoryNotFoundException) { return false; }
    }

    internal static FileStream Read(string path,long limit)
    {
        Regular(path);
        var stream=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read);
        try
        {
            Require(stream.Length<=limit,$"File exceeds the {limit}-byte inspection limit at {path}");
            return stream;
        }
        catch { stream.Dispose(); throw; }
    }

    internal static byte[] Bytes(string path,int limit)
    {
        using var file=Read(path,limit);
        var bytes=GC.AllocateUninitializedArray<byte>((int)file.Length);
        file.ReadExactly(bytes);
        return bytes;
    }

    internal static T Decode<T>(ReadOnlySpan<byte> bytes) where T:class =>
        JsonSerializer.Deserialize<T>(bytes,Json) ?? throw new InvalidDataException("Expected a JSON object");

    internal static void WriteNew<T>(string path,T value)
    {
        using var file=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
        JsonSerializer.Serialize(file,value,Json);
        file.Flush(true);
    }

    internal static string Digest<T>(T value) => Hash(JsonSerializer.SerializeToUtf8Bytes(value,Json));

    internal static bool IsVersion(string? text)
    {
        if (text is not {Length:>0 and <=96}) return false;
        const string pattern=@"\A(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?\z";
        var match=Regex.Match(text,pattern,RegexOptions.NonBacktracking|RegexOptions.CultureInvariant);
        if (!match.Success || text.Any(c=>!char.IsAscii(c))) return false;
        return match.Groups[4].Value.Split('.').All(p=>p.Length<2 || p[0]!='0' || !p.All(char.IsAsciiDigit));
    }

    // Hash only canonical relative names obtained from enumeration. A catalog
    // entry in JSON is a claim to compare, never a path to open.
    internal static void AppendLine(IncrementalHash hash,string name,string sha) =>
        hash.AppendData(Encoding.UTF8.GetBytes($"{sha}  {name}\n"));
}
