namespace Cosmic;

// Logical paths in manifests always use '/'. Win32 device paths never
// translate '/', so convert at the boundary, before combining the parts.
internal static class HostPath
{
    internal static string File(string root,string relative)=>
        Path.Combine(root,relative.Replace('/',Path.DirectorySeparatorChar));

    internal static string Native(string path)
    {
        if (!OperatingSystem.IsWindows()) return path;
        string full=Path.GetFullPath(path.Replace('/','\\'));
        if (full.StartsWith(@"\\?\",StringComparison.Ordinal) || full.StartsWith(@"\\.\",StringComparison.Ordinal))
            return full;
        return full.StartsWith(@"\\",StringComparison.Ordinal) ? @"\\?\UNC\"+full[2..] : @"\\?\"+full;
    }
}
