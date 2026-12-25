using Cosmic.Tools;
using ModelContextProtocol;
using System.IO;
using System.Numerics;
using System.Text;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void Decline(Action operation)
    {
        try { operation(); }
        catch (Exception e) when (e is ArgumentException or IOException or InvalidOperationException or
                                      InvalidDataException or JsonException or McpException or OperationCanceledException)
        { return; }
        throw new InvalidOperationException("An invalid project operation succeeded");
    }

    private static void FilesAndTemplates(string folder)
    {
        var path=Path.Combine(folder,"Ζωή & 1");
        var game=GameWorkspace.Create(path,"Παράδειγμα",ProjectTemplate.Empty);
        var original=File.ReadAllText(game.Manifest);
        var duplicate=original.Replace("{","{\"name\":\"copy\",");
        foreach (var bad in new[]{duplicate,"{}",original.Replace("catalog",".."),original.Replace(
            "\"cosmicProject\": 1","\"cosmicProject\": 2"),original.Replace("{","{\"scene\":\"../escape\",")})
        {
            File.WriteAllText(game.Manifest,bad);
            Decline(()=>GameWorkspace.Open(game.Manifest));
        }
        File.WriteAllText(game.Manifest,original);
        Require(GameWorkspace.Open(path).Name==game.Name && GameWorkspace.Open(game.Manifest).Id==game.Id,
            "The project did not reopen");
        Decline(()=>GameWorkspace.Create(path,"Another",ProjectTemplate.DeskFan));
        Decline(()=>GameWorkspace.Create(Path.Combine(folder,"Bad"),"\r",ProjectTemplate.DeskFan));
        using (var project=new Project(game.Scene,catalogFile:game.Assets))
        {
            Require(project.State.Count==1 && project.Find(1).Camera!=null,"The empty template needs one camera");
        }
        foreach (var bad in new[]{"","..","A.cs","A:B","A/Other","B\\Other","COM9","CON","Lpt1","PRN",
            "A\runsafe","7","Class<T>","lowercase",new string('A',65)})
            Decline(()=>game.NewScript(bad,game.Capture().Digest));
        var all=game.Capture();
        Require(all.Files.Count==0,"Camera-only template installed an unrelated game script");
        foreach (var bad in new[]{"Scripts\\Rotor.cs","scripts/Rotor.cs","Scripts/../Game.csproj","../Game.csproj",
                                  "Game.csproj","Scripts/Rotor.cs:$DATA",Path.Combine(path,"Scripts","Rotor.cs")})
        {
            Decline(()=>game.ReadScript(bad));
            Decline(()=>game.WriteScript(bad,all.Digest,"no"));
        }
        var generated=game.NewScript("Oscillator",all.Digest);
        Decline(()=>game.NewScript("Oscillator",game.Capture().Digest));
        Decline(()=>game.NewScript("Stale",all.Digest));
        var text=game.ReadScript(generated.Path);
        Require(generated.Digest==text.Digest && text.Text.Contains(generated.Id) &&
            text.Text.Contains("class Oscillator"),"Missing persistent generated ID");
        var empty=game.WriteScript(text.Path,text.Digest,"");
        Require(game.ReadScript(text.Path).Text=="","Empty C# source was lost");
        Decline(()=>game.WriteScript(text.Path,text.Digest,text.Text));
        Decline(()=>game.WriteScript(text.Path,empty.Digest,"\0"));
        Decline(()=>game.WriteScript(text.Path,empty.Digest,"\ud800"));
        Decline(()=>game.WriteScript(text.Path,empty.Digest,new string('Ω',524289)));
        var previous=empty;
        for (int i=0;i<20;i++) previous=game.WriteScript(text.Path,previous.Digest,$"// {i}\r\n");
        Require(Directory.GetFiles(game.Scripts,"*.bak").Length==1,"Script backup rotation failed");
        var file=Path.Combine(path,text.Path);
        File.WriteAllText(file,"// α",new UTF8Encoding(true));
        var bom=game.ReadScript(text.Path);
        game.WriteScript(text.Path,bom.Digest,"// β");
        Require(bom.Text=="// α" && File.ReadAllBytes(file).AsSpan().StartsWith(Encoding.UTF8.Preamble),
            "Lost UTF-8 BOM or source content");
        using (game.Lease())
        {
            var other=GameWorkspace.Open(game.Manifest);
            Decline(()=>other.WriteScript(bom.Path,other.ReadScript(text.Path).Digest,"// busy"));
        }
        var index=game.Capture();
        var results=Enumerable.Range(0,12).Select(i=>Task.Run(()=>
        {
            try { GameWorkspace.Open(path).NewScript("Race"+i,index.Digest); return true; }
            catch (IOException) { return false; }
        })).ToArray();
        Task.WaitAll(results);
        Require(results.Count(task=>task.Result)==1,"Multiple writers accepted the same revision");
        Require(!Directory.EnumerateFiles(path,"*.part",SearchOption.AllDirectories).Any() &&
                !Directory.EnumerateFiles(path,"*.cosmic-lock",SearchOption.AllDirectories).Any(),
                "Project temporaries leaked");
        Console.WriteLine("Project identity, two path forms, empty scene, validation, exact UTF-8, rotation and twelve writers passed");
    }

    private static async Task ProjectTest(string folder)
    {
        if (Directory.Exists(folder)) throw new IOException("Use a new check directory");
        Directory.CreateDirectory(folder);
        FilesAndTemplates(folder);
        using var buffer=new StringReader(new string('t',ProjectCompiler.OutputLimit-1)+"🌌"+new string('x',2_000_000));
        string bounded=await ProjectCompiler.Drain(buffer,default);
        Require(bounded.Length<ProjectCompiler.OutputLimit+100 && bounded.Contains("omitted") &&
                !bounded.Any(char.IsSurrogate) && buffer.Peek()==-1,"Compiler output was not bounded or drained");
        string path=Path.Combine(folder,"Fan & Ω");
        var game=GameWorkspace.Create(path,"Desk fan",ProjectTemplate.DeskFan);
        string destination=Path.Combine(folder,"Editable & Ω");
        var stale=CatalogCopy.Plan(game.Manifest,destination,default);
        string existing=Directory.CreateDirectory(Path.Combine(game.Root,"Assets","Gallery")).FullName;
        File.WriteAllText(Path.Combine(existing,"Notes.txt"),"Artist files");
        try
        {
            await CatalogCopy.Publish(game.Root,destination,stale.Id,default);
            throw new Exception("Stale conversion receipt was accepted");
        }
        catch (InvalidDataException) when (!Directory.Exists(destination)) { }
        Decline(()=>CatalogCopy.Plan(game.Manifest,Path.Combine(path,"Nested"),default));
        string saved=Path.Combine(game.Saves,"Workshop.scene.json");
        File.WriteAllText(saved,"""{"cosmicScene":1,"lastId":"0","objects":[null]}""");
        var broken=CatalogCopy.Plan(game.Manifest,destination,default);
        try
        {
            await CatalogCopy.Publish(game.Root,destination,broken.Id,default);
            throw new Exception("A catalog copy with an invalid saved scene was published");
        }
        catch (IOException error) when (error.Message.Contains("Scenes/Workshop.scene.json") && !Directory.Exists(destination)) { }
        Require(new ProjectInventory(path,default).Fingerprint==broken.SourceDigest,"Failed conversion changed the project");
        File.Copy(game.Scene,saved,true);
        var reviewed=CatalogCopy.Plan(game.Manifest,destination,default);
        string converted=await CatalogCopy.Publish(game.Root,destination,reviewed.Id,default);
        var editable=GameWorkspace.OpenForUse(converted);
        Require(game.Id==editable.Id && editable.EditableLibrary && !GameWorkspace.Open(game.Manifest).Imported &&
            File.ReadAllText(Path.Combine(editable.Root,"Assets","Gallery","Notes.txt"))=="Artist files" &&
            File.Exists(Path.Combine(editable.Root,"Assets",reviewed.SourceDirectory,"Source.gltf")) &&
            File.ReadAllBytes(game.Scene).SequenceEqual(File.ReadAllBytes(editable.Scene)) &&
            File.ReadAllBytes(saved).SequenceEqual(File.ReadAllBytes(Path.Combine(editable.Saves,"Workshop.scene.json"))) &&
            File.ReadAllBytes(game.Assets).SequenceEqual(File.ReadAllBytes(Path.Combine(editable.Root,"Assets","Game.assets.json"))) &&
            new ProjectInventory(path,default).Fingerprint==reviewed.SourceDigest,"Catalog conversion changed the source or lost its identities");
        Decline(()=>CatalogCopy.Plan(game.Root,destination,default));
        Decline(()=>CatalogCopy.Plan(editable.Root,Path.Combine(folder,"Again"),default));
        Console.WriteLine("Editable library creation retained original names, IDs, catalog, authored notes and scene.");
        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=source.Open(game.Scene,game.Assets,null);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source);
        string Revision()=>tools.Status().Revision;
        Task<ProjectBuild> Build(bool force=false)=>game.Build(tools,Revision(),game.Capture().Digest,default,force);
        void Play(float expected)
        {
            var edit=project.Find(1).Local;
            tools.Play(Revision());
            tools.Step(Revision(),120);
            var matrix=project.Find(1).Local;
            Require(Math.Abs(matrix.M11-MathF.Cos(expected*(MathF.PI/180)))<.00005f &&
                    Math.Abs(matrix.M12-MathF.Sin(expected*(MathF.PI/180)))<.00005f,"Unexpected fan angle");
            tools.Stop(Revision());
            Require(project.Find(1).Local==edit,"The fan changed the authored scene");
        }

        var first=await game.Start(tools);
        if (!first.Succeeded) throw new InvalidOperationException(first.Issue+Environment.NewLine+first.Output);
        Require(first is {Changed:true,Cached:false,Active:not null} && project.ScriptTypes.Count==1,
                "The first build did not install its schema");
        Play(45);
        var hit=await Build();
        Require(hit.Succeeded && hit.Cached && !hit.Changed && hit.Active==first.Active,"Unchanged code rebuilt");
        Console.WriteLine($"Desk fan cold build {first.Milliseconds:F2} ms, cached {hit.Milliseconds:F2} ms, digest {first.Active}");

        var draft=game.NewScript("Spin",first.Sources);
        var added=await Build();
        Require(added.Succeeded && added.Changed && project.ScriptTypes.Count==2,"A new script failed to load. "+added.Output);
        var target=tools.Create(Revision(),"Pivot").Selection;
        var attached=tools.Scripts(Revision(),target,[draft.Id]);
        Require(attached.CanUndo && tools.Get(target).Objects[0].Scripts.Single()==draft.Id,"Missing script attachment");
        tools.Play(Revision());
        var early=Build();
        try { await early; throw new InvalidOperationException("A build started in play"); }
        catch (McpException) { }
        tools.Step(Revision(),120);
        Require(Math.Abs(project.Find(ulong.Parse(target)).Local.M11-.5f)<.0001f,"The new behaviour did not run");
        tools.Stop(Revision());
        tools.Undo(Revision());
        Require(tools.Get(target).Objects[0].Scripts.Length==0,"Undo did not remove the attachment");
        var good=game.ReadScript("Scripts/Rotor.cs");
        var stable=Revision();
        var invalid=game.WriteScript(good.Path,good.Digest,"public broken!");
        var syntax=await Build();
        Require(!syntax.Succeeded && syntax.Output.Contains("error CS") && Revision()==stable && syntax.Active==added.Active,
            "Syntax error replaced running scripts or lost the compiler message");
        using (var secondSource=new ScriptSource(game.AssemblyPath,deferred:true))
        using (var second=secondSource.Open(game.Scene,game.Assets,null))
        {
            var other=new SceneTools(second,game.Saves,null,second.Actions,null,secondSource);
            var recovered=await GameWorkspace.Open(path).Start(other);
            Require(!recovered.Succeeded && recovered.Cached && recovered.Active==added.Active &&
                second.ScriptTypes.Count==2,"The previous compatible build was lost on restart. "+recovered.Issue);
        }
        var wrong=game.WriteScript(good.Path,invalid.Digest,good.Text.Replace("[Script(1)]","[Script(401)]"));
        var schema=await Build();
        Require(!schema.Succeeded && schema.Active==added.Active && Revision()==stable &&
                tools.Status().CanRedo,"An incompatible schema changed the scene or history");
        Console.WriteLine($"Rejected compiler and schema errors. {schema.Issue}");
        var result=game.WriteScript(good.Path,wrong.Digest,good.Text.Replace(" = 45;"," = 90;"));
        var corrected=await Build();
        Require(corrected.Succeeded && corrected.Changed && corrected.Active!=added.Active && tools.Status().CanRedo,
                "Repair did not replace scripts or preserved the wrong state");
        tools.Redo(Revision());
        Require(tools.Get(target).Objects[0].Scripts.Single()==draft.Id,"A valid redo entry was lost");
        Play(90);
        Console.WriteLine($"Repair {corrected.Milliseconds:F2} ms. New script and repaired behaviour both ran. Angle 45 to 90.");

        async Task DuringBuild(Action action,CancellationToken cancel)
        {
            var run=game.Build(tools,Revision(),game.Capture().Digest,cancel,true);
            string marker=Path.Combine(path,".authoring.cosmic-lock");
            using var until=new CancellationTokenSource(15000);
            while (!File.Exists(marker) && !run.IsCompleted) await Task.Delay(1,until.Token);
            Require(!run.IsCompleted,"Expected the compiler to be running");
            await Task.Delay(100,until.Token);
            action();
            try
            {
                var response=await run;
                Require(!response.Succeeded,"An invalidated build was published");
            }
            catch (OperationCanceledException) when (cancel.IsCancellationRequested) { }
            catch (McpException error) when (error.Message.Contains("stale",StringComparison.OrdinalIgnoreCase)) { }
            Require(!File.Exists(marker) && tools.ActiveScripts().Active==corrected.Active,"Pending build leaked after rejection");
        }
        await DuringBuild(()=>tools.Rename(Revision(),target,"Concurrent edit"),default);
        using (var cancel=new CancellationTokenSource()) await DuringBuild(cancel.Cancel,cancel.Token);
        string rotor=Path.Combine(path,result.Path);
        var lines=File.ReadAllText(rotor);
        await DuringBuild(()=>File.WriteAllText(rotor,lines.Replace(" = 90;"," = 80;")),default);
        var latest=await Build();
        Require(latest.Succeeded,"The compiler did not recover after cancellation and source contention. "+latest.Output);
        Play(80);
        Console.WriteLine("Build cancellation, concurrent scene edit, external source replacement and subsequent repair passed");
        string index=Path.Combine(game.Cache,"ScriptBuilds","Accepted.json");
        var receipt=JsonDocument.Parse(File.ReadAllBytes(index));
        string entry=receipt.RootElement.GetProperty("Folder").GetGuid().ToString("N");
        string cache=Path.Combine(game.Cache,"ScriptBuilds",entry,"Game.dll");
        File.WriteAllBytes(cache,[0,1,2]);
        var healed=await Build();
        Require(healed.Succeeded && !healed.Cached && healed.Active==latest.Active,"Trusted a corrupt cache entry");
        var final=await Build();
        Require(final.Succeeded && final.Cached && !final.Changed,"Rebuilt a repaired cache");
        Console.WriteLine("Corrupt binary rejected and rebuilt. Cache hit checked again.");

        string ide=game.AssemblyPath;
        Require(!File.Exists(ide),"Studio put compiler output in the IDE build directory");
        Directory.CreateDirectory(Path.GetDirectoryName(ide)!);
        File.WriteAllBytes(ide,[78,82,89]);
        string csproj=File.ReadAllText(game.ProjectFile);
        File.WriteAllText(game.ProjectFile,csproj.Replace("</PropertyGroup>","<AssemblyName>Other</AssemblyName></PropertyGroup>"));
        var missing=await Build();
        File.WriteAllText(game.ProjectFile,csproj);
        Require(!missing.Succeeded && missing.Active==latest.Active && File.ReadAllBytes(ide).SequenceEqual(new byte[]{78,82,89}),
            "An absent output loaded or modified an unrelated IDE build");
        Require(!Directory.EnumerateDirectories(Path.Combine(game.Cache,"ScriptBuilds"),".compile-*").Any(),
            "Temporary compiler output was retained");
        Console.WriteLine("An SDK build producing a different assembly could not adopt stale IDE output.");

        // An imported property file can change the compiled action set
        // without changing a single script, API or project-file byte.
        string custom=Path.Combine(game.Scripts,"OutputTest.cs");
        File.WriteAllText(custom,"#if FAST\n[assembly: Cosmic.GameAction(17, \"Boost\", \"Key.F\")]\n#endif\n");
        string props=Path.Combine(path,"Settings.props");
        File.WriteAllText(props,"<Project />");
        File.WriteAllText(game.ProjectFile,csproj.Replace("</Project>","<Import Project=\"Settings.props\" /></Project>"));
        var plain=await Build();
        Require(plain.Succeeded && !plain.Cached && tools.Actions().Buttons.Count==0,"Custom project failed");
        const string flags="<Project><PropertyGroup><DefineConstants>FAST</DefineConstants></PropertyGroup></Project>";
        File.WriteAllText(props,flags);
        var customized=await Build();
        Require(customized.Succeeded && !customized.Cached && plain.Sources==customized.Sources &&
            customized.Changed && tools.Actions().Buttons.Single().Name=="Boost",
            "A custom project reused a stale compile result");
        File.WriteAllText(game.ProjectFile,csproj);
        string ambient=Path.Combine(path,"Directory.Build.props");
        File.WriteAllText(ambient,flags);
        var inherited=await Build();
        Require(inherited.Succeeded && !inherited.Cached && tools.Actions().Buttons.Count==0,
            "An unrelated Directory.Build.props changed Studio's isolated build");
        File.Move(ambient,ambient+".off");
        var stock=await Build();
        Require(stock.Succeeded && stock.Cached && inherited.Sources==stock.Sources &&
                tools.Actions().Buttons.Count==0,"A removed override changed the isolated build");
        Play(80);
        Console.WriteLine("Custom imports refreshed without C# edits. Ambient Directory.Build.props stayed isolated.");
    }
}
