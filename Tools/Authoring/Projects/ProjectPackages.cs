using System.Text;
using System.Xml.Linq;
using Cosmic.Tools.Packages;

namespace Cosmic.Tools;

internal sealed partial class GameWorkspace
{
    internal string? StudioProfileRoot {get;set;}
    internal PackageStore Packages=>new(Root,StudioProfileRoot);

    // The SDK launcher needs the usual bin/Release assembly for Play and
    // headless inspection. Use the same input snapshot as Studio and export.
    // Do not touch the fallback receipt or the IDE's intermediate files.
    internal async Task<CompilerReport> BuildForKit(CancellationToken token)
    {
        using var access=Lease();
        var source=Capture(token);
        EnsureBuilds();
        var scratch=Path.Combine(Builds,".kit-"+Guid.NewGuid().ToString("N"));
        if (Path.Exists(scratch)) throw new IOException("Build scratch directory collision.");
        Directory.CreateDirectory(scratch);
        bool retain=false;
        try
        {
            var report=await ProjectCompiler.Run(this,Path.GetRelativePath(Root,scratch),token,kit:true).ConfigureAwait(false);
            if (report.ExitCode!=0) return report;

            // An SDK build can succeed with a different output name. Never
            // take Game.dll from an older IDE or launcher build in that case.
            Regular(scratch,true);
            string entry=Path.Combine(scratch,"Game.dll");
            if (!File.Exists(entry)) throw new InvalidDataException("This build did not produce Game.dll. Check the project's assembly name.");
            Regular(entry);
            var image=new ScriptImage(entry,token,inspect:false);
            if (image.Name!="Game") throw new InvalidDataException("Expected a Game assembly.");
            string ready=Path.Combine(scratch,".publish");
            if (Path.Exists(ready)) throw new IOException("Build staging directory collision.");
            Directory.CreateDirectory(ready);
            image.WriteBundle(ready,token);
            foreach (var file in new[]{"Game.pdb","Game.deps.json","Cosmic.UI.dll"})
            {
                string from=Path.Combine(scratch,file),to=Path.Combine(ready,file);
                if (!File.Exists(from) || File.Exists(to)) continue;
                Regular(from);
                File.Copy(from,to);
            }
            if (Capture(token).Digest!=source.Digest)
                throw new IOException("Sources changed during compilation. Build the latest version.");

            string path=Root;
            foreach (var part in new[]{"bin","Release","net10.0"})
            {
                path=Path.Combine(path,part);
                Directory.CreateDirectory(path);
                Regular(path,true);
            }

            // Other tools may own unrelated files in bin. Install only the
            // inspected closure and sidecars, with the entry assembly last.
            var backupDirectory=Directory.CreateDirectory(Path.Combine(scratch,Guid.NewGuid().ToString("N"))).FullName;
            var changed=new Stack<(string Target,string? Backup)>();
            try
            {
                foreach (string file in Directory.GetFiles(ready).OrderBy(f=>Path.GetFileName(f)=="Game.dll"))
                {
                    token.ThrowIfCancellationRequested();
                    string target=Path.Combine(path,Path.GetFileName(file));
                    string? backup=null;
                    if (Path.Exists(target))
                    {
                        Regular(target);
                        backup=Path.Combine(backupDirectory,Path.GetFileName(file));
                        File.Replace(file,target,backup);
                    }
                    else File.Move(file,target);
                    changed.Push((target,backup));
                }
                var installed=new ScriptImage(Path.Combine(path,"Game.dll"),token,inspect:true);
                if (installed.Digest!=image.Digest || installed.NativeDigest!=image.NativeDigest)
                    throw new IOException("Conflicting script dependencies in "+path);
            }
            catch
            {
                try
                {
                    while (changed.TryPop(out var item))
                    {
                        if (item.Backup==null) File.Delete(item.Target);
                        else File.Move(item.Backup,item.Target,true);
                    }
                }
                catch (Exception error) when (CacheIssue(error))
                {
                    retain=true;
                    throw new IOException("Could not restore the previous script build. Backups retained in "+backupDirectory,error);
                }
                throw;
            }
            return report;
        }
        finally { if (!retain) CleanTemporary(scratch); }
    }

    internal IEnumerable<(string Name,byte[] Bytes)> RuntimeFiles(CancellationToken token)
    {
        int count=0,total=0;
        foreach (var (item,tree) in Packages.Runtime(token))
        {
            yield return ("Packages/"+item.Id+"/content",Encoding.ASCII.GetBytes(item.Hash));
            foreach (var (name,bytes) in tree.Runtime)
            {
                if (!name.EndsWith(".cs",StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("This kit accepts only C# in Runtime. Use the content importer for "+item.Id+"/"+name+".");
                if (++count>1024 || bytes.Length>MaximumCodeBytes || (total+=bytes.Length)>32*1024*1024)
                    throw new InvalidDataException("Runtime package sources exceed the build limit.");
                yield return ("Packages/"+item.Id+"/"+name,bytes);
            }
        }
    }

    // Only host-generated items enter MSBuild. No project or package path is
    // inserted into the compile item list. Every build gets its own snapshot.
    internal string? PrepareRuntimeInputs(string output,CancellationToken token)
    {
        var staging=Path.Combine(Path.GetFullPath(output,Root),".runtime");
        var group=new XElement("ItemGroup");
        void Stage()
        {
            if (Path.Exists(staging)) throw new IOException("Unexpected script staging directory.");
            Directory.CreateDirectory(staging);
        }
        int count=0;
        foreach (var (name,bytes) in RuntimeFiles(token))
        {
            if (!name.EndsWith(".cs",StringComparison.OrdinalIgnoreCase)) continue;
            if (count==0) Stage();
            string file="Source"+(count++).ToString("D4")+".cs";
            File.WriteAllBytes(Path.Combine(staging,file),bytes);
            group.Add(new XElement("Compile",new XAttribute("Include","$(MSBuildThisFileDirectory)"+file),
                new XElement("Link",file)));
        }
        // Keep the original project file (including its IDE/custom build
        // settings) intact. Publish opts this game in by installing the API.
        // Capture hashes the same dependency before and after compilation.
        var ui=Path.Combine(Root,"API","Cosmic.UI.dll");
        if (File.Exists(ui))
        {
            token.ThrowIfCancellationRequested();
            Regular(ui);
            if (count==0) Stage();
            group.Add(new XElement("Reference",new XAttribute("Include","Cosmic.UI"),
                new XAttribute("Exclude","@(Reference)"),
                new XElement("HintPath","API/Cosmic.UI.dll"),new XElement("Private","true")));
        }
        if (!group.HasElements) return null;
        var project=new XDocument(new XElement("Project",group));
        string imported=Path.Combine(staging,"Cosmic.Runtime.targets");
        project.Save(imported);
        return imported;
    }
}
