using Cosmic.Editor.UI;
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

namespace Cosmic.Git;

[Tool("cosmic.git.index","Git")]
public sealed class GitProvider : IRepositoryProvider
{
    private static string Client(string project)
    {
        string exe=OperatingSystem.IsWindows() ? "git.exe" : "git";
        string Resolve(string candidate)
        {
            if (!Path.IsPathFullyQualified(candidate)) return "";
            string path=Path.GetFullPath(candidate);
            if (!Path.GetFileName(path).Equals(exe,StringComparison.OrdinalIgnoreCase) || !File.Exists(path)) return "";
            // Never use a client supplied by the selected project, including
            // when the launch environment prepended it to the search path.
            string relative=Path.GetRelativePath(project,path);
            return Path.IsPathFullyQualified(relative) || relative.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal)
                ? path : "";
        }
        string selected=Environment.GetEnvironmentVariable("COSMIC_GIT_EXECUTABLE") ?? "";
        if (selected.Length!=0)
        {
            string program=Resolve(selected);
            if (program.Length!=0) return program;
            throw new FileNotFoundException("Set COSMIC_GIT_EXECUTABLE to an absolute Git executable outside the project.");
        }
        var choices=new List<string>();
        if (OperatingSystem.IsWindows())
        {
            choices.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"Git","cmd"));
            choices.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"Programs","Git","cmd"));
        }
        choices.AddRange((Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator,StringSplitOptions.RemoveEmptyEntries));
        foreach (var directory in choices)
        {
            string program=Resolve(Path.Combine(directory.Trim().Trim('"'),exe));
            if (program.Length!=0) return program;
        }
        throw new FileNotFoundException("Install Git or set COSMIC_GIT_EXECUTABLE to its absolute path.");
    }

    public async Task<RepositorySnapshot> InspectAsync(string projectDirectory,CancellationToken cancel)
    {
        string project=Path.GetFullPath(projectDirectory);
        string program=Client(project);
        var overrides=new List<string>();
        using var limit=CancellationTokenSource.CreateLinkedTokenSource(cancel);
        limit.CancelAfter(TimeSpan.FromSeconds(30));
        var token=limit.Token;
        async Task<string> Read(params string[] args)
        {
            token.ThrowIfCancellationRequested();
            var process=new ProcessStartInfo(program)
            {
                UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=project,
                RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true,
                StandardOutputEncoding=new UTF8Encoding(false,true),StandardErrorEncoding=Encoding.UTF8
            };
            foreach (var key in process.Environment.Keys.Where(k=>k.StartsWith("GIT_",StringComparison.OrdinalIgnoreCase)).ToArray())
                process.Environment.Remove(key);
            process.Environment["GIT_TERMINAL_PROMPT"]="0";
            process.Environment["GIT_NO_LAZY_FETCH"]="1";
            process.Environment["GIT_NO_REPLACE_OBJECTS"]="1";
            process.Environment["GIT_ALLOW_PROTOCOL"]="";
            foreach (var arg in new[]{"--no-pager","--no-optional-locks","-c","core.fsmonitor=false","-c","core.untrackedCache=false",
                "-c","core.hooksPath="+(OperatingSystem.IsWindows() ? "NUL" : "/dev/null"),"-c","log.showSignature=false",
                "-c","maintenance.auto=false","-c","submodule.recurse=false","-c","status.showStash=false"})
                process.ArgumentList.Add(arg);
            foreach (var arg in overrides) process.ArgumentList.Add(arg);
            foreach (var value in args) process.ArgumentList.Add(value);
            using var child=Process.Start(process) ?? throw new IOException("Unable to start Git.");
            child.StandardInput.Close();
            using var stop=token.Register(()=>
            {
                try {if (!child.HasExited) child.Kill(true);}
                catch(Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception) {}
            });
            async Task<string> Drain(StreamReader stream,int maximum)
            {
                var result=new StringBuilder();
                var block=new char[8192];
                int n;
                while ((n=await stream.ReadAsync(block.AsMemory(),token))>0)
                {
                    if (result.Length+n>maximum)
                    {
                        limit.Cancel();
                        throw new InvalidDataException("The selected project exceeds the Git inspection budget.");
                    }
                    result.Append(block,0,n);
                }
                return result.ToString();
            }
            var output=Drain(child.StandardOutput,16<<20);
            var errors=Drain(child.StandardError,16384);
            try {await Task.WhenAll(output,errors,child.WaitForExitAsync(token));}
            catch {limit.Cancel();throw;}
            token.ThrowIfCancellationRequested();
            if (child.ExitCode==1 && (args[0]=="config" || args[0]=="rev-parse" && args.Contains("--quiet")))
            {
                if ((await errors).Length==0 && (await output).Length==0) return "";
            }
            if (child.ExitCode!=0)
            {
                string message=(await errors).Trim().Split('\n',2)[0];
                throw new IOException(message.Length==0 ? "Choose a project in a Git working copy." : message);
            }
            return await output;
        }

        // A checkout can assign arbitrary clean/process commands through its
        // attributes and Git config. Suppress every named external driver for
        // this process. Git's native text and EOL conversions remain in effect.
        var filters=await Read("config","--name-only","--null","--get-regexp",@"^filter\..*\.(clean|process|required)$");
        foreach (var driver in filters.Split('\0',StringSplitOptions.RemoveEmptyEntries)
            .Select(k=>k[..k.LastIndexOf('.')]).Distinct(StringComparer.Ordinal))
        {
            if (driver.Length>256 || driver.Any(c=>c=='=' || char.IsControl(c)) || overrides.Count>=384)
                throw new InvalidDataException("Unsupported Git filter configuration.");
            foreach (var setting in new[]{".clean=",".process=",".required=false"})
            {
                overrides.Add("-c");
                overrides.Add(driver+setting);
            }
        }
        string prefix=(await Read("rev-parse","--show-prefix")).TrimEnd('\r','\n');
        async Task<string> Head()
        {
            string hash=(await Read("rev-parse","--verify","--quiet","HEAD")).Trim();
            if (hash.Length==0)
            {
                var name=(await Read("symbolic-ref","--quiet","HEAD")).Trim();
                if (!name.StartsWith("refs/heads/",StringComparison.Ordinal)) throw new InvalidDataException("Unknown Git HEAD.");
                return "";
            }
            if (hash.Length is not (40 or 64) || !hash.All(char.IsAsciiHexDigit))
                throw new InvalidDataException("Unknown Git revision format.");
            return hash;
        }
        Task<string> Status()=>Read("status","--porcelain=v1","-z","--no-renames","--untracked-files=all","--ignore-submodules=all","--",".");
        string head=await Head();
        string index=await Read("ls-files","--stage","-z","--",".");
        string status=await Status();
        var updates=new Dictionary<string,string>(StringComparer.Ordinal);
        var working=new List<RepositoryFile>();
        foreach (var row in status.Split('\0',StringSplitOptions.RemoveEmptyEntries))
        {
            token.ThrowIfCancellationRequested();
            if (row.Length<=3+prefix.Length || row[2]!=' ' || !row.AsSpan(3).StartsWith(prefix.AsSpan(),StringComparison.Ordinal))
                throw new InvalidDataException("Unexpected Git status path.");
            // Porcelain paths are repository-relative even in a subdirectory.
            string path=row[(3+prefix.Length)..].TrimEnd('/');
            if (row[..2]=="??") {working.Add(new(path,"","Untracked"));continue;}
            if (row[..2] is "DD" or "AU" or "UD" or "UA" or "DU" or "AA" or "UU")
            {
                updates[path]="Unmerged";
                working.Add(new(path,"","Unmerged"));
                continue;
            }
            if (row[0]!=' ') updates[path]=row[0] switch
            {
                'A'=>"Staged addition",'M'=>"Staged change",'D'=>"Staged removal",'T'=>"Staged type change",
                _=>throw new InvalidDataException("Unexpected Git index status.")
            };
            if (row[1]!=' ') working.Add(new(path,"",row[1] switch
            {
                'A'=>"Unstaged addition",'M'=>"Unstaged change",'D'=>"Unstaged removal",'T'=>"Unstaged type change",
                _=>throw new InvalidDataException("Unexpected Git working-tree status.")
            }));
        }
        var files=new Dictionary<string,RepositoryFile>(StringComparer.Ordinal);
        foreach (var tokenized in index.Split('\0',StringSplitOptions.RemoveEmptyEntries))
        {
            token.ThrowIfCancellationRequested();
            int split=tokenized.IndexOf('\t');
            if (split<0) throw new InvalidDataException("Invalid index entry.");
            var fields=tokenized[..split].Split(' ');
            if (fields.Length!=3 || fields[1].Length is not (40 or 64) || head.Length!=0 && fields[1].Length!=head.Length ||
                !fields[1].All(char.IsAsciiHexDigit))
                throw new InvalidDataException("Unknown Git index format.");
            string name=tokenized[(split+1)..];
            files[name]=new(name,fields[1],fields[2]!="0" ? "Unmerged" : updates.GetValueOrDefault(name,"Tracked"));
        }
        foreach (var (name,change) in updates)
            if (change=="Staged removal") files.TryAdd(name,new(name,"",change));
        string[] recent=head.Length==0 ? [] : (await Read("log","--no-show-signature","--no-decorate","--format=%h  %s","-n","15",head,"--","."))
            .Split('\n',StringSplitOptions.TrimEntries|StringSplitOptions.RemoveEmptyEntries);
        if (index!=await Read("ls-files","--stage","-z","--",".") || head!=await Head() || status!=await Status())
            throw new IOException("Repository changed during inspection. Read it again.");
        return new(head.Length==0 ? "No commits yet" : head,files.Values.ToArray(),recent)
        {
            WorkingTree=working.ToArray(),
            ComparisonNote="External conversion filters, ignored files and submodule contents are excluded."
        };
    }
}
