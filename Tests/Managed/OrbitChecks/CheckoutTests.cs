using Cosmic.Tools;
using Cosmic.Tools.Packages;
using Cosmic.Studio;
using System.Diagnostics;
using System.Reflection;
using System.Text;
using System.Text.Json;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    // Use only newly-created fixtures. Never inherit a gitdir, hook, filter,
    // credential helper, remote, signing configuration or the user's identity.
    private sealed class LocalHistory
    {
        private readonly string origin;
        internal LocalHistory(string newGame)
        {
            if (Path.Exists(newGame)) throw new IOException("A new game directory is required.");
            origin=Path.GetFullPath(newGame);
        }
        private async Task<string> Run(string root,params string[] args)
        {
            var exe=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"Git","cmd","git.exe");
            var child=new ProcessStartInfo(exe){UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=root,
                RedirectStandardOutput=true,RedirectStandardInput=true,RedirectStandardError=true,StandardOutputEncoding=Encoding.UTF8};
            foreach (string key in child.Environment.Keys.Where(k=>k.StartsWith("GIT_",StringComparison.OrdinalIgnoreCase)).ToArray())
                child.Environment.Remove(key);
            child.Environment["GIT_TERMINAL_PROMPT"]="0";
            child.Environment["GIT_CONFIG_NOSYSTEM"]="1";
            child.Environment["GIT_CONFIG_GLOBAL"]="NUL";
            child.Environment["GIT_CEILING_DIRECTORIES"]=Path.GetDirectoryName(root);
            foreach (string arg in new[]{"--no-pager","-c","core.hooksPath=NUL","-c","maintenance.auto=false","-c","core.autocrlf=true",
                "-c","user.name=Cosmic local verification","-c","user.email=checks@example.invalid","-c","commit.gpgSign=false"}.Concat(args))
                child.ArgumentList.Add(arg);
            using var p=Process.Start(child) ?? throw new IOException(exe);
            p.StandardInput.Close();
            var log=p.StandardError.ReadToEndAsync();
            var data=p.StandardOutput.ReadToEndAsync();
            using var limit=new CancellationTokenSource(TimeSpan.FromSeconds(30));
            try {await p.WaitForExitAsync(limit.Token);}
            catch {if (!p.HasExited) p.Kill(true);throw;}
            if (p.ExitCode!=0) throw new IOException(string.Join(" ",args)+" "+await log);
            return (await data).Trim();
        }

        internal async Task<string> Checkout(string destination)
        {
            if (Path.Exists(destination) || Path.Exists(Path.Combine(origin,".git"))) throw new IOException("Choose a fresh checkout.");
            await Run(origin,"init","--template=","--initial-branch=codex/portability",".");
            Require(Directory.Exists(Path.Combine(origin,".git")) &&
                Path.GetFullPath(await Run(origin,"rev-parse","--show-toplevel"))==origin,"Wrong Git root.");
            await Run(origin,"add","--",".");
            await Run(origin,"commit","-m","Portable game inputs");
            var expected=await Run(origin,"rev-parse","HEAD");
            await Run(origin,"clone","--no-hardlinks","--no-tags","--template=","--",origin,destination);
            Require(await Run(destination,"rev-parse","HEAD")==expected && ProjectProof(origin,true)==ProjectProof(destination,true),
                "Fresh checkout differs from the original.");
            return expected;
        }

        internal async Task StageOutput(string checkout)
        {
            if (!Directory.Exists(Path.Combine(checkout,".git")) || Path.GetFullPath(await Run(checkout,"rev-parse","--show-toplevel"))!=checkout)
                throw new IOException("Wrong checkout root.");
            Directory.CreateDirectory(Path.Combine(checkout,"Library"));
            File.WriteAllText(Path.Combine(checkout,"Library/known-test.txt"),"Generated fixture");
            await Run(checkout,"add","-f","--","Library/known-test.txt");
            File.WriteAllText(Path.Combine(checkout,"Scripts/Optional.cs"),"// New game input");
        }
    }

    private static async Task<int> CheckoutTests(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new portability directory.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var history=new LocalHistory(At("Source"));
        var source=GameWorkspace.NewStudioProject(At("Source"),"Portability");
        source.StudioProfileRoot=At("Initial profile");
        var store=source.Packages;
        var plan=await store.Add(new("com.cosmic.tuning","*",new(SourceKind.Kit)));
        store.Apply(plan,plan.Token);
        var checkout=At("Fresh Ω");
        var head=await history.Checkout(checkout);
        string proof=ProjectProof(checkout,true);
        var game=GameWorkspace.OpenForUse(checkout);
        game.StudioProfileRoot=At("Profile");
        store=game.Packages;
        Require(!Path.Exists(store.Profile) && !Path.Exists(Path.Combine(checkout,"Library")),"Checkout included private or cached files.");
        await store.Restore();
        try {game.Capture();throw new InvalidOperationException("Trust migrated with the checkout.");}
        catch(InvalidOperationException e) when (e.Message.Contains("Review runtime")) {}
        store.Authorize(store.ReviewExecution("com.cosmic.tuning"),Permission.Runtime);
        Require(proof==ProjectProof(checkout,true),"Restore mutated shared inputs.");
        await history.StageOutput(checkout);
        var before=ProjectProof(checkout,true);
        string index=ProjectProof(Path.Combine(checkout,".git"));
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        string[] options=[Assembly.GetExecutingAssembly().Location,"--checkout-host",output,"--project",checkout,
            "--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),"--validation",
            "--stdio","--mcp-read-only","--allow-source-read","--allow-repository-read","--no-user-packages",
            "--profile",store.Profile,"--check",At("Evidence")];
        await using var a=await AgentDriver.Connect("dotnet",options,output,limit.Token);
        await Until(()=>File.Exists(At("Ready.json")) || File.Exists(At("Failure.txt")),"Project health did not open.",90);
        if (File.Exists(At("Failure.txt"))) throw new InvalidOperationException(File.ReadAllText(At("Failure.txt")));
        var tools=await a.Tools();
        Require(tools.Contains("studio_health") && tools.Contains("studio_repository") && !tools.Contains("studio_save"),"Inspection grants.");
        await a.Call("studio_health",new{snapshot="expired"},true);
        var first=await a.Call("studio_health",new{section="files",limit=4});
        var snapshot=StringOf(first,"snapshot");
        var next=first.GetProperty("next").GetInt32();
        var second=await a.Call("studio_health",new{section="files",snapshot,offset=next});
        Require(next==4 && second.GetProperty("offset").GetInt32()==next && first.GetProperty("compatible").GetBoolean() &&
            !second.GetRawText().Contains("known-test"),"Inspection page mismatch.");
        a.Save("Documents",new{first,second});
        var inventory=await a.Call("studio_repository");
        await a.Call("studio_repository",new{provider="unknown"},true);
        string provider=inventory.GetProperty("providers").EnumerateArray().Single().GetString()!;
        Require(provider.EndsWith("/cosmic.git.index",StringComparison.Ordinal),"Incorrect provider origin.");
        var entry=await a.Call("studio_repository",new{provider});
        a.Save("Index",new{inventory,entry,proof,before,index});
        Require(StringOf(entry,"revision")==head && entry.GetProperty("total").GetInt32()==2 &&
            entry.GetProperty("changed").GetInt32()==1,"Repository result mismatch.");
        Require(before==ProjectProof(checkout,true) && index==ProjectProof(Path.Combine(checkout,".git")),
            "Comparison modified shared files or internal Git files.");
        Console.WriteLine("Passed cold restore, explicit trust, Git provider, independent staged output and missing input, unchanged index and read-only MCP pages.");
        return 0;
    }

    private static async Task WithCheckout(StudioWindow host,string output)
    {
        string At(string name)=>Path.Combine(output,name);
        try
        {
            var s=host.Session;
            Require(s.Game?.Last?.Succeeded==true && s.Assets.Count==9,"Cold build or asset import failed. "+s.CompilerOutput);
            var packages=host.Packages;
            var engine=packages.Store(PackageScope.Engine);
            var preview=await packages.Preview(PackageScope.Engine,new("add","com.cosmic.git","*",new(SourceKind.Kit)),false,s.Token);
            await packages.Apply(preview.Token,s.Token);
            Require(!host.Extensions.RepositoryKeys.Any(),"Provider ran without permission.");
            await packages.Decide(PackageScope.Engine,engine.ReviewExecution("com.cosmic.git"),Permission.Editor,s.Token);
            Require(host.Extensions.RepositoryKeys is [var key] && key.EndsWith("/cosmic.git.index",StringComparison.Ordinal),
                "Git activation. "+host.Extensions.Diagnostics+" "+string.Join(", ",host.Extensions.RepositoryKeys));
            host.Invoke("health");
            await Until(()=>!host.Health.Busy && host.Health.Last!=null,"Missing project overview.");
            Require(host.Health.Last!.Ready,JsonSerializer.Serialize(host.Health.Last.Findings));
            await host.Health.Inspect(true);
            var review=host.Health.LastRepository!;
            File.WriteAllText(At("Review.json"),JsonSerializer.Serialize(review,Json));
            Require(review.Findings.Length==2 && review.Recent.Single().Contains("Portable game inputs") &&
                review.Findings.Select(x=>x.Subject).Order().SequenceEqual(["Library/known-test.txt","Scripts/Optional.cs"]),
                "Provider missed ownership issues. "+JsonSerializer.Serialize(review.Findings));
            await Flush();
            StudioWindow.Capture(host.Shell,At("Git.png"));
            host.Workspaces.SaveAs("Portability check");
            host.Workspaces.Flush();
            File.WriteAllText(At("Ready.json"),JsonSerializer.Serialize(new{review.Tracked,s.ActiveCode},Json));
        }
        catch(Exception e)
        {
            File.WriteAllText(At("Failure.txt"),e.ToString());
            throw;
        }
    }
}
