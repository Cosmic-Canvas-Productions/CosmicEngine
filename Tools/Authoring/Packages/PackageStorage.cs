namespace Cosmic.Tools.Packages;

// Metadata only. A matching directory is a storage measurement, never proof
// of package integrity or permission to load or remove the package. Other
// projects may depend on any digest, including ones absent from this lock.
internal sealed record PackageStorage(long SharedBytes,long LockedBytes,int Entries,int LockedEntries,
    int MissingEntries,int Skipped,bool HasLock,bool Complete)
{
    internal static PackageStorage Scan(string profile,PackageStore? current,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        var directory=PackageStore.CacheAt(profile);
        var locked=new HashSet<string>(StringComparer.Ordinal);
        long sharedBytes=0,lockedBytes=0;
        int entries=0,lockedEntries=0,skipped=0,remaining=200000;
        bool hasLock=false,complete=true;
        if (current!=null)
        {
            if (!string.Equals(directory,current.Cache,StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("Package lock and cache profiles differ.");
            try
            {
                if (current.Exists)
                {
                    foreach (var item in current.Read().Resolved.Packages)
                    {
                        if (item.Origin.Kind!=SourceKind.Embedded) locked.Add(item.Hash);
                        if (item.Base!=null) locked.Add(item.Base.Hash);
                    }
                    hasLock=true;
                }
            }
            catch (Exception e) when (Inaccessible(e) || e is System.Text.Json.JsonException or FormatException or ArgumentException)
            {
                complete=false;
                locked.Clear();
            }
        }

        PackageStorage Result()=>new(sharedBytes,lockedBytes,entries,lockedEntries,
            complete ? locked.Count-lockedEntries : 0,skipped,hasLock,complete);
        try
        {
            var root=new DirectoryInfo(directory);
            // Reject linked ancestors too. Check top-down before walking.
            var ancestors=new Stack<DirectoryInfo>();
            for (var folder=root;folder!=null;folder=folder.Parent) ancestors.Push(folder);
            while (ancestors.TryPop(out var folder))
            {
                try {Data.Regular(folder.FullName,true);}
                catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException) {return Result();}
            }
            foreach (var child in root.EnumerateFileSystemInfos())
            {
                cancel.ThrowIfCancellationRequested();
                if (--remaining<0) {complete=false;break;}
                if (child is not DirectoryInfo package || !Data.IsHash(child.Name) ||
                    (child.Attributes&FileAttributes.ReparsePoint)!=0)
                {
                    skipped++;
                    continue;
                }
                long bytes=0;
                try
                {
                    var jobs=new Stack<DirectoryInfo>();
                    jobs.Push(package);
                    while (jobs.TryPop(out var job))
                    {
                        Data.Regular(job.FullName,true);
                        foreach (var entry in job.EnumerateFileSystemInfos())
                        {
                            cancel.ThrowIfCancellationRequested();
                            if (--remaining<0) throw new InvalidDataException("Package inventory limit reached.");
                            if ((entry.Attributes&FileAttributes.ReparsePoint)!=0)
                                throw new InvalidDataException("Linked cache entry.");
                            if (entry is DirectoryInfo subdirectory) jobs.Push(subdirectory);
                            else bytes=checked(bytes+((FileInfo)entry).Length);
                        }
                    }
                    sharedBytes=checked(sharedBytes+bytes);
                    entries++;
                    if (locked.Contains(package.Name))
                    {
                        lockedBytes=checked(lockedBytes+bytes);
                        lockedEntries++;
                    }
                }
                catch (Exception e) when (Inaccessible(e))
                {
                    skipped++;
                    complete=false;
                    if (remaining<0) break;
                }
            }
        }
        catch (Exception e) when (Inaccessible(e)) {complete=false;}
        return Result();
    }
    private static bool Inaccessible(Exception e)=>e is IOException or InvalidDataException or UnauthorizedAccessException or OverflowException;
}
