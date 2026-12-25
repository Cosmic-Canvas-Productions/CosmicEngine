using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

// Data in these directories belongs to the original location. Report the
// exclusions to the reviewer. Nothing here is an instruction to delete it.
internal sealed class ProjectInventory
{
    internal sealed record Entry(string Relative,bool Directory,long Bytes,string? Sha256);
    private static readonly HashSet<string> LocalFolders=new(Paths)
        { "bin","obj","Library","Builds","UserData",".git",".vs","Scenes/.cosmic-recovery" };

    internal readonly string Root;
    internal readonly Entry[] Entries;
    internal readonly string[] Retained;
    internal readonly long Total;
    internal readonly string Fingerprint;

    internal ProjectInventory(string root,CancellationToken cancel)
    {
        Root=DirectoryPath(root);
        List<Entry> files=[];
        List<string> retained=[];
        HashSet<string> names=new(StringComparer.OrdinalIgnoreCase);
        void Walk(string folder,string prefix,int depth)
        {
            Require(depth<=48,"Project has too many nested directories");
            Regular(folder,true);
            foreach (var item in new DirectoryInfo(folder).EnumerateFileSystemInfos())
            {
                cancel.ThrowIfCancellationRequested();
                string path=prefix+item.Name;
                Require((item.Attributes&FileAttributes.ReparsePoint)==0,"Links cannot be migrated. Review "+path);
                Require(names.Count<100000 && path.Length<=1024 && names.Add(path) &&
                    LocalName(item.Name),"Unsupported or ambiguous project name "+path);
                Require(!path.EndsWith(".cosmic-lock",StringComparison.OrdinalIgnoreCase),
                    "The project has an active or unresolved lock. Close its editor and review "+path);
                // A linked Git checkout can use a .git file with a machine-local path.
                if (Paths.Equals(path,".git")) { retained.Add(path); continue; }
                if (item is DirectoryInfo)
                {
                    if (LocalFolders.Contains(path)) { retained.Add(path); continue; }
                    files.Add(new(path,true,0,null));
                    Walk(item.FullName,path+"/",depth+1);
                }
                else
                {
                    using var data=Metadata.Read(item.FullName,long.MaxValue);
                    files.Add(new(path,false,data.Length,BuiltGame.Hash(data,cancel)));
                }
            }
        }
        Walk(Root,"",0);
        Entries=files.OrderBy(e=>e.Relative,StringComparer.Ordinal).ToArray();
        Retained=retained.Order(StringComparer.Ordinal).ToArray();
        Total=Entries.Sum(e=>e.Bytes);
        Fingerprint=Digest(new { entries=Entries,retained=Retained });
    }

    internal static bool Converted(string relative)=>Paths.Equals(relative,"API/Cosmic.dll") ||
        Paths.Equals(relative,"API/Cosmic.UI.dll") ||
        Paths.Equals(relative,ProjectVersion.FileName);

    internal void CopyTo(string destination,CancellationToken cancel,bool libraryCopy=false,bool replaceCharacter=false,
                         bool includeMetadata=false)
    {
        Require(!Exists(destination),"The upgrade staging directory is occupied");
        Directory.CreateDirectory(destination);
        foreach (var file in Entries)
        {
            cancel.ThrowIfCancellationRequested();
            string target=Path.Combine(destination,file.Relative);
            if (file.Directory) { Directory.CreateDirectory(target); continue; }
            if (replaceCharacter && (Paths.Equals(file.Relative,BuiltGame.Pack) ||
                                     Paths.Equals(file.Relative,BuiltGame.Motion))) continue;
            if (!includeMetadata && (libraryCopy ? Paths.Equals(file.Relative,GameWorkspace.FileName) ||
                              Paths.Equals(file.Relative,ProjectVersion.FileName) : Converted(file.Relative))) continue;
            var input=Path.Combine(Root,file.Relative);
            DirectoryPath(Path.GetDirectoryName(input)!);
            using var from=Metadata.Read(input,file.Bytes);
            using var to=new FileStream(target,FileMode.CreateNew,FileAccess.Write,FileShare.None);
            Require(BuiltGame.Hash(from,cancel,to)==file.Sha256,"Source changed while copying "+file.Relative);
            to.Flush(true);
        }
    }

    internal void VerifyUnchanged(ProjectInventory copy)
    {
        Require(Entries.Where(e=>!Converted(e.Relative)).SequenceEqual(copy.Entries.Where(e=>!Converted(e.Relative))),
            "Authored files changed during the upgrade. The candidate was kept private");
    }
}
