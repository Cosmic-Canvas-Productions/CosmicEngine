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

[Tool("cosmic.git.index","Git for Windows")]
public sealed class GitProvider : IRepositoryProvider
{
    public async Task<RepositorySnapshot> InspectAsync(string projectDirectory,CancellationToken cancel)
    {
        string project=Path.GetFullPath(projectDirectory);
        string program=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"Git","cmd","git.exe");
        if (!File.Exists(program)) throw new FileNotFoundException("Install Git for Windows in Program Files.");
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
            foreach (var arg in new[]{"--no-pager","--no-optional-locks","-c","core.fsmonitor=false","-c","core.untrackedCache=false",
                "-c","core.hooksPath=NUL","-c","log.showSignature=false","-c","maintenance.auto=false"}) process.ArgumentList.Add(arg);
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
                        throw new InvalidDataException("The selected index exceeds the inspection budget.");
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
            if (child.ExitCode!=0)
            {
                string message=(await errors).Trim().Split('\n',2)[0];
                throw new IOException(message.Length==0 ? "Choose a project in a Git working copy." : message);
            }
            return await output;
        }

        // ls-files returns names relative to the current subdirectory. Reading
        // the cached index avoids clean filters on checked-out files.
        string index=await Read("ls-files","--stage","-z","--",".");
        string head=(await Read("rev-parse","--verify","--quiet","HEAD")).Trim();
        if (head.Length is not (40 or 64) || !head.All(char.IsAsciiHexDigit))
            throw new InvalidDataException("Open a checkout with at least one commit.");
        string[] changed=(await Read("diff-index","--relative","--cached","--name-status","--no-renames",
            "--no-ext-diff","--no-textconv","-z",head,"--",".")).Split('\0',StringSplitOptions.RemoveEmptyEntries);
        if (changed.Length%2!=0) throw new InvalidDataException("Invalid Git delta.");
        var updates=new Dictionary<string,string>(StringComparer.Ordinal);
        for (int i=0;i<changed.Length;i+=2) updates[changed[i+1]]=changed[i] switch
        {
            "A"=>"Staged addition","M"=>"Staged change","D"=>"Staged removal","U"=>"Unmerged",_=>"Index change"
        };
        var files=new Dictionary<string,RepositoryFile>(StringComparer.Ordinal);
        foreach (var tokenized in index.Split('\0',StringSplitOptions.RemoveEmptyEntries))
        {
            token.ThrowIfCancellationRequested();
            int split=tokenized.IndexOf('\t');
            if (split<0) throw new InvalidDataException("Invalid index entry.");
            var fields=tokenized[..split].Split(' ');
            if (fields.Length!=3 || fields[1].Length!=head.Length || !fields[1].All(char.IsAsciiHexDigit))
                throw new InvalidDataException("Unknown Git index format.");
            string name=tokenized[(split+1)..];
            files[name]=new(name,fields[1],fields[2]!="0" ? "Unmerged" : updates.GetValueOrDefault(name,"Tracked"));
        }
        foreach (var (name,status) in updates)
            if (status=="Staged removal") files.TryAdd(name,new(name,"",status));
        var recent=(await Read("log","--no-show-signature","--no-decorate","--format=%h  %s","-n","15",head,"--","."))
            .Split('\n',StringSplitOptions.TrimEntries|StringSplitOptions.RemoveEmptyEntries);
        if (index!=await Read("ls-files","--stage","-z","--",".") || head!=(await Read("rev-parse","--verify","HEAD")).Trim())
            throw new IOException("Repository changed during inspection. Read it again.");
        return new(head,files.Values.ToArray(),recent);
    }
}
