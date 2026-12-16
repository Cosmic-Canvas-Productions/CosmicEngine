using Cosmic.Tools;
using ModelContextProtocol;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task TestExport(string root)
    {
        if (Directory.Exists(root)) throw new IOException("Choose a new test directory");
        Directory.CreateDirectory(root);
        var game=GameWorkspace.Create(Path.Combine(root,"Desk & Θ"),"Στροφές • Démo",ProjectTemplate.DeskFan);
        string motor=Path.Combine(game.Scripts,"Rotor.cs");
        string text=File.ReadAllText(motor);
        string published=Path.Combine(root,"Windows x64");
        string attempt=Path.Combine(root,"Rejected");
        string scene=File.ReadAllText(game.Scene);
        File.WriteAllText(Path.Combine(game.Root,"Private.txt"),"Only in the original");
        File.WriteAllText(Path.Combine(game.Scripts,"Rotor.cs.bak"),"Stale backup");

        // A custom project references a second assembly lazily. Neither
        // unrelated files nor a private copy of Cosmic.dll should follow it.
        string helper=Directory.CreateDirectory(Path.Combine(game.Root,"Support")).FullName;
        File.WriteAllText(Path.Combine(helper,"Maths.csproj"),
            """<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><TargetFramework>net10.0</TargetFramework></PropertyGroup></Project>""");
        File.WriteAllText(Path.Combine(helper,"Ratio.cs"),"public static class Ratio { public static float Read() => 45f; }");
        File.WriteAllText(game.ProjectFile,File.ReadAllText(game.ProjectFile).Replace("</ItemGroup>",
            """<ProjectReference Include="Support/Maths.csproj" /></ItemGroup>"""));
        text=text.Replace(" = 45;"," = Ratio.Read();");
        File.WriteAllText(motor,text);

        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=new Project(game.Scene,catalogFile:game.Assets);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source);
        var activation=await game.Start(tools);
        Require(activation.Succeeded,activation.Output+activation.Issue);
        string Stamp()=>tools.Status().Revision;
        Revision Now()=>project.State.Revision;
        string digest=game.Capture().Digest;
        var start=Stamp();

        void Clean()
        {
            Require(!Directory.EnumerateDirectories(root,".cosmic-game-*").Any() &&
                !Directory.EnumerateDirectories(Path.Combine(game.Cache,"ScriptBuilds"),".export-*").Any(),
                "An abandoned stage or compiler folder is still present");
        }
        async Task Failed(string expected,Func<Task> run)
        {
            bool refused=false;
            try { await run(); }
            catch (Exception failure) when (failure is McpException or InvalidOperationException or IOException or
                                           InvalidDataException or OperationCanceledException)
            {
                Require(failure.Message.Contains(expected,StringComparison.OrdinalIgnoreCase),
                    "Unexpected rejection. "+failure);
                refused=true;
            }
            Require(refused && !Path.Exists(attempt),"An invalid game reached publication");
            Clean();
        }

        string original=project.Find(1).Name;
        project.Rename(Now(),1,"Only in the live scene");
        await Failed("stale",()=>game.Export(tools,start,digest,attempt,default));
        await Failed("sources",()=>game.Export(tools,Stamp(),new string('F',64),attempt,default));
        project.Play(Now());
        await Failed("stop play",()=>game.Export(tools,Stamp(),digest,attempt,default));
        project.Stop(Now());

        foreach (var phase in new[] { ExportStep.Scene,ExportStep.Player,ExportStep.Scripts,ExportStep.Verify,ExportStep.Publish })
        {
            using var cancel=new CancellationTokenSource();
            await Failed("canceled",()=>game.Export(tools,Stamp(),digest,attempt,cancel.Token,
                step=>{ if (step==phase) cancel.Cancel(); }));
        }
        await Failed("stale",()=>game.Export(tools,Stamp(),digest,attempt,default,step=>
        {
            if (step==ExportStep.Publish) project.Rename(Now(),1,"Intervening rename");
        }));
        Require(project.Find(1).Name=="Intervening rename","Build rollback erased a later edit");
        project.Undo(Now());
        await Failed("sources changed",()=>game.Export(tools,Stamp(),digest,attempt,default,step=>
        {
            if (step==ExportStep.Publish) File.AppendAllText(motor,"\n// Changed elsewhere");
        }));
        File.WriteAllText(motor,text);
        File.WriteAllText(motor,text+"\n#error Intentional export failure");
        await Failed("could not compile",()=>game.Export(tools,Stamp(),game.Capture().Digest,attempt,default));
        File.WriteAllText(motor,text.Replace("[Script(1)]","[Script(817)]"));
        await Failed("player rejected",()=>game.Export(tools,Stamp(),game.Capture().Digest,attempt,default));
        File.WriteAllText(motor,text);

        // A destination can appear while a verification process runs.
        string other=Path.Combine(root,"Keep me");
        await Failed("",()=>game.Export(tools,Stamp(),digest,other,default,step=>
        {
            if (step!=ExportStep.Publish) return;
            Directory.CreateDirectory(other);
            File.WriteAllText(Path.Combine(other,"Document.txt"),"Keep me");
        }));
        Require(File.ReadAllText(Path.Combine(other,"Document.txt"))=="Keep me","Output collision overwrote a file");
        using (game.Lease()) await Failed("",()=>game.Export(tools,Stamp(),digest,attempt,default));

        // Exercise the real Windows directory move, including a reader that
        // allows delete sharing. The control callback runs after a failed move
        // so the test never needs to race a timer or sleep on the UI thread.
        async Task<ExportedGame> WithReader(string output,int release,Action<string>? change=null,
            bool cancelAfterWait=false)
        {
            using var cancel=new CancellationTokenSource();
            FileStream? reader=null;
            int attempts=0;
            string stage="";
            void Report(ExportStep step)
            {
                if (step==ExportStep.Publish)
                {
                    stage=Directory.EnumerateDirectories(root,".cosmic-game-*").Single();
                    reader=new FileStream(Path.Combine(stage,"Assets","Display.clut"),
                        FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
                }
                if (step!=ExportStep.Waiting) return;
                Require(!Monitor.IsEntered(tools.Commands) && !Path.Exists(output),
                    "A blocked export held the command gate or exposed a partial game");
                if (++attempts!=release) return;
                reader!.Dispose();
                reader=null;
                if (cancelAfterWait) cancel.Cancel();
                change?.Invoke(stage);
            }
            try
            {
                var result=await game.Export(tools,Stamp(),digest,output,cancel.Token,Report);
                Require(attempts>=release && reader==null,"The reader did not block publication");
                return result;
            }
            finally { reader?.Dispose(); }
        }

        if (OperatingSystem.IsWindows())
        {
            int retries=0;
            using (File.OpenRead(Path.Combine(other,"Document.txt")))
            {
                await Failed("",()=>tools.CommitBuild(Stamp(),other,attempt,()=>{},retry=>{ if (retry) ++retries; },default));
                Require(retries==6 && File.ReadAllText(Path.Combine(other,"Document.txt"))=="Keep me",
                    "A persistent reader escaped the bounded retry limit");
            }
            await Failed("stale",()=>WithReader(attempt,1,_=>project.Rename(Now(),1,"Edit while waiting")));
            Require(project.Find(1).Name=="Edit while waiting","The last edit was lost on publication failure");
            project.Undo(Now());
            await Failed("sources changed",()=>WithReader(attempt,1,_=>File.AppendAllText(motor,"\n// Changed during retry")));
            File.WriteAllText(motor,text);
            await Failed("manifest changed",()=>WithReader(attempt,1,dir=>
                File.AppendAllText(Path.Combine(dir,"Game.cosmicbuild")," ")));
            await Failed("file check failed",()=>WithReader(attempt,1,dir=>
            {
                string path=Path.Combine(dir,"Scripts","Game.dll");
                var bytes=File.ReadAllBytes(path);
                bytes[^1]^=1;
                File.WriteAllBytes(path,bytes);
            }));
            await Failed("canceled",()=>WithReader(attempt,1,cancelAfterWait:true));
            Console.WriteLine("Publication blocked by a Windows reader, verified the bounded retry, scene, sources, manifest, player bytes and cancellation");
        }
        var result=OperatingSystem.IsWindows() ? await WithReader(published,2)
            : await game.Export(tools,Stamp(),digest,published,default);
        Clean();
        Require(result.Revision==Stamp() && result.Sources==digest && result.Verification.Contains(game.Name),
            "Build did not identify this revision and project");
        Require(File.ReadAllText(game.Scene)==scene && project.Find(1).Name=="Only in the live scene" &&
            project.Find(1).Name!=original,"Export touched the authoring world or saved file");
        string moved=Path.Combine(root,"Moved & Θ");
        Directory.Move(published,moved);
        string manifest=Path.Combine(moved,"Game.cosmicbuild");
        string authored=Path.Combine(moved,"Assets","Game.scene.json");
        using (var json=JsonDocument.Parse(File.ReadAllBytes(authored)))
            Require(json.RootElement.GetProperty("objects").EnumerateArray()
                .Single(x=>x.GetProperty("id").GetString()=="1").GetProperty("name").GetString()=="Only in the live scene",
                "The exporter read a stale copy of the scene");
        var files=Directory.EnumerateFiles(moved,"*",SearchOption.AllDirectories).ToArray();
        Require(files.Length==result.Files && files.Sum(f=>new FileInfo(f).Length)==result.Bytes &&
            files.All(f=>Path.GetExtension(f) is not (".pdb" or ".cs" or ".csproj" or ".bak")) &&
            !files.Any(f=>Path.GetFileName(f)=="Private.txt") &&
            Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(manifest))).Equals(result.Manifest,StringComparison.OrdinalIgnoreCase),
            "The build contains unrelated files or an incorrect receipt");
        string scripts=Path.Combine(moved,"Scripts");
        string sidecar=Path.Combine(scripts,"Maths.dll");
        string entry=Path.Combine(scripts,"Game.dll");
        Require(File.Exists(sidecar) && Directory.GetFiles(scripts).Length==2 &&
            File.ReadAllBytes(entry).AsSpan().IndexOf(Encoding.UTF8.GetBytes(game.Root))<0,
            "Game dependency, PDB path or duplicate API problem");

        async Task Validate(bool accepted)
        {
            var check=await ProjectCompiler.CheckGame(moved,default);
            Require((check.ExitCode==0)==accepted,"Unexpected game verification result. "+check.Output);
        }
        await Validate(true);
        foreach (var file in new[]{sidecar,entry,authored,Path.Combine(moved,"Assets","Display.clut")})
        {
            byte[] baseline=File.ReadAllBytes(file);
            byte[] broken=(byte[])baseline.Clone();
            broken[^1]^=1;
            File.WriteAllBytes(file,broken);
            await Validate(false);
            File.WriteAllBytes(file,baseline);
        }
        string jsonText=File.ReadAllText(manifest);
        foreach (string invalid in new[]{jsonText.Insert(1,"\"cosmicBuild\":1,"),
            jsonText.Replace("Assets/Game.scene.json","../Private.txt"),jsonText.Insert(1,"\"launch\":\"other.exe\",")})
        {
            Require(invalid!=jsonText,"Manifest challenge was empty");
            File.WriteAllText(manifest,invalid);
            await Validate(false);
        }
        File.WriteAllText(manifest,jsonText);
        await Validate(true);
        await Failed("new game",()=>game.Export(tools,Stamp(),digest,moved,default));
        project.Play(Now());
        project.Advance(Now(),120);
        project.Stop(Now());
        Require(game.Capture().Digest==digest && File.ReadAllText(game.Scene)==scene,"Project was changed");
        Console.WriteLine($"Export verified {result.Files} files, live unsaved scene, dependency closure, five cancellation phases, races, schema, seven corruptions, relocation and replay");
    }
}
