using Cosmic.Tools;
using Cosmic.Tools.Packages;
using System.Diagnostics;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Permission=Cosmic.Tools.Packages.Permission;
using Source=Cosmic.Tools.Packages.Source;
using Data=Cosmic.Tools.Packages.Data;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task<int> Packages(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new package workspace.");
        Directory.CreateDirectory(output);
        string At(params string[] path)=>Path.Combine(output,Path.Combine(path));
        var timer=Stopwatch.StartNew();
        var checks=new List<object>();
        void Mark(string test,object detail) {checks.Add(new{test,elapsed=timer.ElapsedMilliseconds,detail});Console.WriteLine("Passed "+test);}
        async Task<string> Reject(Func<Task> run,string match)
        {
            try {await run();}
            catch (Exception e) when (e.Message.Contains(match,StringComparison.OrdinalIgnoreCase)) {return e.Message;}
            throw new InvalidOperationException("Expected rejection · "+match);
        }
        var original=NewMeridian(repo,At("A"));
        var other=NewMeridian(repo,At("B"));
        var profile=At("Local");
        var a=new PackageStore(original,profile);
        var b=new PackageStore(other,profile);
        string scene=Path.Combine(original,"Assets","Game.scene.json");
        var saved=Data.Hash(File.ReadAllBytes(scene));
        string registry=At("Registry");
        string Package(string id,string version,string? dependency=null,string? range=null,string engine="*")
        {
            var folder=At("Sources",id+"-"+version);
            var graph=new Dictionary<string,string>();
            if (dependency!=null) graph.Add(dependency,range!);
            var spec=new Descriptor(1,id,version,id,"MIT",graph,Engine:engine);
            var content=new Dictionary<string,byte[]>
            {
                {"Editor/Info.cs",Encoding.UTF8.GetBytes("// "+version+"\n")},
                {"Documentation/Details.md",Encoding.UTF8.GetBytes("# "+id+" "+version)}
            };
            PackageTree.Create(spec,content).Materialize(folder);
            return folder;
        }

        string graph="org.team.graph",dialogue="org.team.dialogue",quests="org.team.quests";
        var first=Package(graph,"1.0.0");
        var release=PackageCatalog.Generate(registry,[
            first,Package(graph,"1.1.0"),Package(graph,"1.2.0-beta.1"),Package(graph,"2.0.0"),
            Package(dialogue,"1.0.0",graph,"1.x"),Package(quests,"1.0.0",graph,"^1.0.0"),
            Package(quests,"2.0.0",graph,"2.x"),Package("org.team.loop","1.0.0","org.team.cycle","*"),
            Package("org.team.cycle","1.0.0","org.team.loop","*"),Package("org.team.future","1.0.0",engine:"9.x")],default);
        Require(PackageCatalog.Validate(registry,default).Releases.Length==10,"Registry content.");
        var catalog=new Source(SourceKind.Registry,registry);
        async Task<PackageSet> Install(PackageStore store,string id,string range,Source? source=null)
        {
            var plan=await store.Add(new(id,range,source ?? catalog));
            return store.Apply(plan,plan.Token);
        }
        var initial=await Install(a,graph,"1.0.0");
        var second=await Install(b,graph,"1.0.0");
        var shared=initial.Resolved.Packages.Single().Hash;
        Require(a.Address(shared)==b.Address(shared) && Directory.GetDirectories(a.Cache).Length==1,"Cache did not deduplicate.");
        long stored=Directory.EnumerateFiles(a.Address(shared),"*",SearchOption.AllDirectories).Sum(path=>new FileInfo(path).Length);
        var firstUsage=PackageStorage.Scan(profile,a,default);
        Require(firstUsage is {Complete:true,Entries:1,LockedEntries:1,MissingEntries:0,Skipped:0} &&
            firstUsage.LockedBytes==stored && firstUsage.SharedBytes==stored &&
            PackageStorage.Scan(profile,b,default)==firstUsage,"Two locks double-counted shared storage.");
        var empty=At("Uncached");
        var missing=PackageStorage.Scan(empty,new PackageStore(original,empty),default);
        Require(missing is {Complete:true,MissingEntries:1,Entries:0} && !Directory.Exists(empty),"Storage mutated a cold cache.");
        var unknown=Path.Combine(a.Cache,"interrupted.tmp");
        File.WriteAllText(unknown,"keep this");
        var noGame=PackageStorage.Scan(profile,null,default);
        Require(noGame is {HasLock:false,Entries:1,LockedEntries:0,Skipped:1} && noGame.SharedBytes==stored &&
            File.ReadAllText(unknown)=="keep this","Read-only inventory failed on an unrecognized file.");
        using (var stop=new CancellationTokenSource())
        {
            stop.Cancel();
            try {PackageStorage.Scan(profile,a,stop.Token);throw new Exception("Package inventory ignored cancellation.");}
            catch (OperationCanceledException) {}
        }
        var oldReview=a.ReviewExecution(graph);
        a.Authorize(oldReview,Permission.Editor);
        var pending=await a.Update(graph,"1.x");
        var stale=await a.Add(new(dialogue,"*",catalog));
        var updated=a.Apply(pending,pending.Token);
        Require(updated.Resolved.Packages.Single().Version=="1.1.0" && b.Read().Stamp==second.Stamp,"Coupled versions or implicit prerelease.");
        var newUsage=PackageStorage.Scan(profile,a,default);
        var existingUsage=PackageStorage.Scan(profile,b,default);
        // Resolving a second proposal caches the reviewed bytes before the
        // creator accepts anything. The dialogue package belongs to neither lock.
        string proposed=a.Address(stale.Resolved.Packages.Single(p=>p.Id==dialogue).Hash);
        long stagedBytes=Directory.EnumerateFiles(proposed,"*",SearchOption.AllDirectories).Sum(path=>new FileInfo(path).Length);
        Require(newUsage is {Complete:true,Entries:3,LockedEntries:1,MissingEntries:0,Skipped:1} &&
            newUsage.SharedBytes==existingUsage.SharedBytes && existingUsage.LockedBytes==stored &&
            newUsage.LockedBytes+stored+stagedBytes==newUsage.SharedBytes,"Incorrect accounting of staged or pinned dependencies.");
        Mark("Read-only accounting for shared, missing, updated and unknown entries",new{firstUsage,missing,noGame,newUsage,existingUsage});
        Require(a.Allowed(updated,updated.Resolved.Packages.Single())==Permission.None,"Updated package inherited trust.");
        await Reject(()=>Task.FromResult(a.Apply(stale,stale.Token)),"stale");
        a.Recover(true);
        Require(a.Read().Stamp==initial.Stamp,"Rollback failed.");
        a.Apply(pending,pending.Token);
        Mark("Two exact locks, shared cache, update, re-review and rollback",new{shared,previous=initial.Stamp,updated.Stamp});
        var installed=await Install(a,dialogue,"1.x");
        var conflict=await Reject(()=>a.Add(new(quests,"2.0.0",catalog)),"conflicts");
        Require(conflict.Contains(graph) && conflict.Contains(quests) && a.Read().Stamp==installed.Stamp,"Conflict affected lock.");
        await Reject(()=>a.Add(new("org.team.loop","*",catalog)),"cycle");
        await Reject(()=>a.Add(new("org.team.future","*",catalog)),"compatible");
        var resolved=await Install(a,quests,"*");
        Require(resolved.Resolved.Packages.Single(x=>x.Id==quests).Version=="1.0.0","No compatible alternative.");
        Mark("Incompatible upgrade, cycle, engine check and compatible backtracking",new{conflict,resolved.Stamp});

        string Step(int i)=>"org.team.node"+i;
        var chainRoot=At("ChainRegistry");
        var chain=PackageCatalog.Generate(chainRoot,Enumerable.Range(0,66)
            .Select(i=>Package(Step(i),"1.0.0",i==65 ? null : Step(i+1),"*")).ToArray(),default);
        var chainSource=new Source(SourceKind.Registry,chainRoot);
        var deep=new PackageStore(At("Deep"),At("DeepProfile"));
        var deepLock=await Install(deep,Step(0),"*",chainSource);
        Require(deepLock.Resolved.Packages.Length==66,"Valid deep chain was truncated.");
        using (File.Open(Path.Combine(chainRoot,PackageCatalog.Index),FileMode.Open,FileAccess.Read,FileShare.None))
        {
            Require((await deep.Restore()).Stamp==deepLock.Stamp &&
                (await deep.Resolve(deepLock.Direct)).Changes.Length==0,"A complete lock contacted its unavailable source.");
        }
        var probeStore=new PackageStore(At("Probe"),At("DeepProfile"));
        await Reject(()=>probeStore.Add(new("org.team.missing","*",chainSource)),"absent");
        // Graph rejection happens on index metadata before downloading archives.
        // Put the cycle beyond the old cut-off and exercise independent budgets.
        var probeRoot=Directory.CreateDirectory(At("ProbeRegistry")).FullName;
        var probeSource=new Source(SourceKind.Registry,probeRoot);
        async Task<string> Probe(int count,bool wide,string expected)
        {
            var sample=chain.Releases[0];
            var releases=Enumerable.Range(0,count).Select(i=>
            {
                var deps=new Dictionary<string,string>{{Step((i+1)%count),"*"}};
                if (wide) for (int j=0;j<63;j++) deps.Add("org.team.tail"+j,"*");
                return sample with {Package=sample.Package with {Id=Step(i),Dependencies=deps}};
            }).ToArray();
            File.WriteAllBytes(Path.Combine(probeRoot,PackageCatalog.Index),Data.Encode(new Catalog(1,releases)));
            return await Reject(()=>probeStore.Add(new(Step(0),"*",probeSource)),expected);
        }
        var cycle=await Probe(66,false,"Cycle");
        var limit=await Probe(257,false,"256 distinct");
        var queue=await Probe(34,true,"2048 pending");
        var choices=Enumerable.Range(0,14).SelectMany(i=>new[]{"1.0.0","2.0.0"}.Select(version=>
            chain.Releases[0] with {Package=chain.Releases[0].Package with
                {Id=Step(i),Version=version,Dependencies=new(){{Step(i+1),"*"}}}})).ToArray();
        File.WriteAllBytes(Path.Combine(probeRoot,PackageCatalog.Index),Data.Encode(new Catalog(1,choices)));
        var search=await Reject(()=>probeStore.Add(new(Step(0),"*",probeSource)),"exhausted 20000");
        Require(cycle.Contains(Step(65)) && !limit.Contains("Cycle") && !queue.Contains("Cycle") &&
            !probeStore.Exists && deep.Read().Stamp==deepLock.Stamp,"Budget diagnostics or package isolation.");
        Mark("66-package chain, locked offline, missing source, deep cycle, distinct, pending and search limits",new{limit,queue,search,deepLock.Stamp});

        var gitPath=At("Git");
        Directory.CreateDirectory(gitPath);
        var git=Path.Combine(gitPath,"Assets","Tool");
        PackageTree.Folder(Package("org.team.fromgit","1.0.0")).Materialize(git);
        async Task Git(params string[] args)
        {
            var process=new ProcessStartInfo("git"){WorkingDirectory=gitPath,UseShellExecute=false,CreateNoWindow=true,
                RedirectStandardInput=true,RedirectStandardError=true,RedirectStandardOutput=true};
            foreach (var arg in new[]{"-c","user.name=Cosmic Tests","-c","user.email=tests@invalid.example",
                "-c","core.autocrlf=false","-c","commit.gpgsign=false","-c","tag.gpgsign=false",
                "-c","core.hooksPath="+At("HooksDisabled")}.Concat(args)) process.ArgumentList.Add(arg);
            var result=await ProjectCompiler.Execute(process,"local test repository",TimeSpan.FromSeconds(30),default);
            Require(result.ExitCode==0,result.Output);
        }
        await Git("init","--quiet","--template=");await Git("add","Assets");await Git("commit","-qm","Release A");
        await Git("tag","release");
        string gitId="org.team.fromgit";
        var withGit=await Install(a,gitId,"*",new(SourceKind.Git,gitPath,"release","Assets/Tool"));
        var pin=withGit.Resolved.Packages.Single(x=>x.Id==gitId);
        File.AppendAllText(Path.Combine(git,"Editor","Info.cs"),"// changed");
        await Git("add","Assets");await Git("commit","-qm","Release B");await Git("tag","-f","release");
        var fresh=new PackageStore(original,At("Cold"));
        await Reject(()=>fresh.Restore(),"Missing");
        var fetched=await fresh.Restore(true);
        Require(fetched.Resolved.Packages.Single(x=>x.Id==gitId)==pin ||
            fetched.Resolved.Packages.Single(x=>x.Id==gitId).Commit==pin.Commit,"Moving tag changed restore.");
        var tagChange=await a.Update(gitId);
        Require(tagChange.Resolved.Packages.Single(x=>x.Id==gitId).Commit!=pin.Commit,"Explicit update ignored tag.");
        using (File.Open(Path.Combine(registry,"catalog.json"),FileMode.Open,FileAccess.Read,FileShare.None))
        {
            Require((await a.Restore()).Stamp==withGit.Stamp,"Offline restore failed.");
            await Reject(()=>new PackageStore(original,At("Offline")).Restore(true),"catalog.json");
        }
        Mark("Git subfolder, moved tag, exact cold restore, offline and missing private source",new{pin.Commit,pin.Hash});

        var custom=await a.Customize(graph);
        Require(!Path.Exists(a.Embedded(graph)),"Preview created editable source.");
        var overrides=a.Apply(custom,custom.Token);
        var local=Path.Combine(a.Embedded(graph),"Editor","Info.cs");
        File.AppendAllText(local,"// custom");
        await Reject(()=>a.Restore(),"Review");
        var review=await a.Update(graph);
        var localSet=a.Apply(review,review.Token);
        var differences=await a.Compare(graph,"2.0.0");
        Require(differences.Any(f=>f.File=="Editor/Info.cs" && f.Overlap),"Upstream overlap not reported.");
        var removing=await a.Remove(quests);
        await Reject(()=>Task.FromResult(a.Apply(removing,removing.Token,new CancellationToken(true))),"cancel");
        Require(a.Read().Stamp==localSet.Stamp && File.ReadAllText(local).EndsWith("// custom"),"Cancelled edit changed files.");
        var removed=a.Apply(removing,removing.Token);
        Require(removed.Resolved.Packages.All(p=>p.Id!=quests) && File.Exists(local),"Removal lost local data.");
        var fork=await b.Customize(graph,"org.workshop.graph");
        var forked=b.Apply(fork,fork.Token);
        Require(forked.Resolved.Packages.Length==2 && b.Verified(forked.Resolved.Packages.Single(i=>i.Id==graph)).Digest==shared,
            "Fork displaced the original.");
        Require(Data.Hash(File.ReadAllBytes(scene))==saved && PackageTree.Folder(first).Digest==shared,"Input changed.");
        Mark("Override, three-way conflict, cancellation, removal and fork",new{overrides.Stamp,differences,original=shared});

        var profileTool=Package("org.me.notes","1.0.0");
        var user=new PackageStore(original,profile,PackageScope.User);
        var enabled=await Install(user,"org.me.notes","*",new(SourceKind.Folder,profileTool));
        var engine=new PackageStore(original,profile,PackageScope.Engine,At("Kit"));
        PackageTree.Folder(Package("com.cosmic.test","1.0.0")).Materialize(Path.Combine(engine.Kit,"com.cosmic.test"));
        var builtin=await Install(engine,"com.cosmic.test","*",new(SourceKind.Kit));
        var archive=At("Notes.cosmicpkg");
        PackageTree.Folder(profileTool).Archive(archive);
        var archived=await Install(a,"org.me.notes","*",new(SourceKind.Archive,archive));
        Require(archived.Resolved.Packages.Single(p=>p.Id=="org.me.notes").Hash==enabled.Resolved.Packages.Single().Hash,"Archive ID.");
        var runtime=At("Runtime");
        PackageCatalog.Create(runtime,"org.team.math","Math",true);
        await Reject(()=>Install(user,"org.team.math","*",new(SourceKind.Folder,runtime)),"project");
        await Reject(()=>Install(a,"com.cosmic.test","*",new(SourceKind.Folder,profileTool)),"matched kit");
        Mark("Engine, user, project, folder and archive boundaries",new{engine=builtin.Stamp,user=enabled.Stamp});
        var bad=At("Bad.zip");
        using (var zip=ZipFile.Open(bad,ZipArchiveMode.Create)) zip.CreateEntry("../outside.cs");
        await Reject(()=>Task.FromResult(PackageTree.Unpack(bad)),"unsafe");
        var altered=Path.Combine(fresh.Address(pin.Hash),"Editor","Info.cs");
        File.AppendAllText(altered,"// cache tamper");
        await Reject(()=>Task.FromResult(fresh.Verified(pin)),"identity");
        var risky=Package("org.dev.native","1.0.0");
        File.WriteAllText(Path.Combine(risky,"build.targets"),"<Project/>");
        File.Copy(typeof(Project).Assembly.Location,Path.Combine(risky,"ThirdParty.dll"));
        await Install(a,"org.dev.native","*",new(SourceKind.Folder,risky));
        var blocked=a.ReviewExecution("org.dev.native");
        Require(blocked.Capabilities==Permission.None && blocked.Warnings.Length>=2,"Untrusted module accepted.");
        await Reject(()=>{a.Authorize(blocked,Permission.Editor);return Task.CompletedTask;},"unsupported");
        Mark("Cache tamper, traversal and build and binary execution blocked",blocked.Warnings);
        File.WriteAllText(At("Packages.json"),JsonSerializer.Serialize(checks,Json));
        return 0;
    }
}
