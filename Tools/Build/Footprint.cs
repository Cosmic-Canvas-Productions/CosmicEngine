using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;

namespace Cosmic.Build
{
    // Plans, status and build receipts use the same traversal. Do the
    // per-file accounting in one pass without a PowerShell pipeline for
    // each entry in the dependency caches and generated build trees.
    public static class Footprint
    {
        public static long Measure(string root, IDictionary areas, List<string> skipped, Hashtable native)
        {
            root = Path.TrimEndingDirectorySeparator(Path.GetFullPath(root));
            if (!Directory.Exists(root)) return 0;
            int relativeStart = root.Length + (Path.EndsInDirectorySeparator(root) ? 0 : 1);
            long total = 0;
            var stack = new Stack<(DirectoryInfo Directory, string Area)>();
            stack.Push((new DirectoryInfo(root), null));
            while (stack.Count != 0)
            {
                var (directory, area) = stack.Pop();
                if ((directory.Attributes & FileAttributes.ReparsePoint) != 0)
                {
                    skipped.Add(directory.FullName);
                    continue;
                }
                long bytes = 0;
                bool files = false;
                foreach (var item in directory.EnumerateFileSystemInfos())
                {
                    if ((item.Attributes & FileAttributes.ReparsePoint) != 0)
                    {
                        skipped.Add(item.FullName);
                        continue;
                    }
                    if (item is DirectoryInfo child)
                    {
                        stack.Push((child, area ?? child.Name));
                        continue;
                    }
                    if (item is not FileInfo file) continue;
                    files = true;
                    long size = file.Length;
                    total = checked(total + size);
                    if (area == null) areas[file.Name] = size;
                    else bytes = checked(bytes + size);
                    if (native == null || !string.Equals(area,"Build",StringComparison.OrdinalIgnoreCase)) continue;
                    switch (file.Extension.ToLowerInvariant())
                    {
                        case ".obj": case ".dll": case ".exe": case ".lib":
                            native[file.FullName.Substring(relativeStart)] = FormattableString.Invariant(
                                $"{file.LastWriteTimeUtc.Ticks}:{size}");
                            break;
                    }
                }
                if (area != null && files)
                    areas[area] = checked((long)(areas[area] ?? 0L) + bytes);
            }
            return total;
        }
    }
}
