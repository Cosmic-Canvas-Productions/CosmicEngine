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
        internal static string Client()
        {
            string primary=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"Git","cmd","git.exe");
            if (File.Exists(primary)) return primary;
            string? other=Environment.GetEnvironmentVariable("COSMIC_GIT_EXECUTABLE");
            if (other!=null && Path.IsPathFullyQualified(other) && File.Exists(other)) return other;
            return (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator)
                .Where(Path.IsPathFullyQualified).Select(path=>Path.Combine(path,"git.exe")).First(File.Exists);
        }
        internal LocalHistory(string newGame)
        {
            if (Path.Exists(newGame)) throw new IOException("A new game directory is required.");
            origin=Path.GetFullPath(newGame);
        }
        private async Task<string> Run(string root,params string[] args)
        {
            var exe=Client();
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
            File.AppendAllText(Path.Combine(checkout,"Library/known-test.txt")," · edited again");
            File.WriteAllText(Path.Combine(checkout,"Scripts/Optional.cs"),"// New game input");
        }
        internal async Task EmptyBranch(string relative)
        {
            if (Path.Exists(Path.Combine(origin,".git"))) throw new IOException("Expected an unused repository.");
            await Run(origin,"init","--template=","--initial-branch=portability",".");
            var folder=Path.Combine(origin,relative,"Scripts");
            File.WriteAllText(Path.Combine(folder,"One.cs"),"// Indexed");
            File.WriteAllText(Path.Combine(folder,"Two.cs"),"// Removed");
            await Run(origin,"add","--",relative+"/Scripts/One.cs",relative+"/Scripts/Two.cs");
            File.AppendAllText(Path.Combine(folder,"One.cs")," then changed");
            File.Move(Path.Combine(folder,"Two.cs"),Path.Combine(folder,"Three.cs"));
            // Prove no external clean driver is needed to inspect this file.
            File.WriteAllText(Path.Combine(origin,".gitattributes"),"*.cs filter=inactive-test");
            await Run(origin,"config","filter.inactive-test.clean","missing-cosmic-test-driver");
            await Run(origin,"config","filter.inactive-test.required","true");
            File.WriteAllText(Path.Combine(origin,"Outside.txt"),"Must not appear under the nested project.");
        }
    }

    private static int UnbornRepository(string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh portability directory.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        const string relative="Nested Ω";
        string repo=At("Repository"),game=Path.Combine(repo,relative);
        var history=new LocalHistory(repo);
        Directory.CreateDirectory(repo);
        GameWorkspace.NewStudioProject(game,"Nested",chartDensity:0,camera:true);
        history.EmptyBranch(relative).GetAwaiter().GetResult();
        string proof=ProjectProof(Path.Combine(repo,".git"));
        string? original=Environment.GetEnvironmentVariable("COSMIC_GIT_EXECUTABLE");
        string alternate=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"Git","bin","git.exe");
        Environment.SetEnvironmentVariable("COSMIC_GIT_EXECUTABLE",File.Exists(alternate) ? alternate : LocalHistory.Client());
        try
        {
            return Program.Launch(["--project",game,"--trust-project","--raster","--cache",At("Cache"),
                "--profile",At("Profile"),"--check",At("Evidence"),"--no-user-packages"],async host=>
            {
                var s=host.Session;
                var packages=host.Packages;
                var store=packages.Store(PackageScope.Engine);
                var plan=await packages.Preview(PackageScope.Engine,new("add","com.cosmic.git","*",new(SourceKind.Kit)),false,s.Token);
                await packages.Apply(plan.Token,s.Token);
                await packages.Decide(PackageScope.Engine,store.ReviewExecution("com.cosmic.git"),Permission.Editor,s.Token);
                Require(host.Extensions.RepositoryKeys.Length==1,"No Git provider. "+host.Extensions.Diagnostics);
                host.Invoke("health");
                await Until(()=>!host.Health.Busy && host.Health.Last!=null,"Missing project overview.");
                await host.Health.Inspect(true);
                var result=host.Health.LastRepository!;
                File.WriteAllText(At("Unborn.json"),JsonSerializer.Serialize(result,Json));
                Require(result.Reference=="No commits yet" && result.Tracked==2 && result.Recent.Length==0 &&
                    result.Changes.Length==2 && result.Changes.All(f=>f.Status=="Staged addition") &&
                    result.WorkingTree is {} work && work.Any(f=>f.Path=="Scripts/One.cs" && f.Status=="Unstaged change") &&
                    work.Any(f=>f.Path=="Scripts/Two.cs" && f.Status=="Unstaged removal") &&
                    work.Any(f=>f.Path=="Scripts/Three.cs" && f.Status=="Untracked") && work.All(f=>f.Path!="Outside.txt"),
                    "Git sides, client selection or subproject scope were conflated.");
                Require(proof==ProjectProof(Path.Combine(repo,".git")),"Git inspection wrote repository internals.");
                await Flush();
                StudioWindow.Capture(host.Shell,At("Git.png"));
                Console.WriteLine("Passed alternate Git path, unborn branch, filter exclusion, nested scope, staged, unstaged and untracked paths");
            });
        }
        finally {Environment.SetEnvironmentVariable("COSMIC_GIT_EXECUTABLE",original);}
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
            "--trust-project","--raster","--cache",At("Cache"),"--validation",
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
            entry.GetProperty("changed").GetInt32()==1 && entry.GetProperty("unstaged").GetInt32()>=1 &&
            entry.GetProperty("untracked").GetInt32()>=1,"Repository result mismatch.");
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
                review.WorkingTree is {} local && local.Any(f=>f.Path=="Library/known-test.txt" && f.Status=="Unstaged change") &&
                local.Any(f=>f.Path=="Scripts/Optional.cs" && f.Status=="Untracked") &&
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
