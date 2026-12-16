using Cosmic;
using System.Diagnostics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static class CheckpointClient
{
    internal static async Task Run(string directory, string tools)
    {
        using var limit = new CancellationTokenSource(TimeSpan.FromSeconds(120));
        var cancel = limit.Token;
        var root = Directory.CreateDirectory(Path.Combine(directory,"Slot Ω " + Guid.NewGuid().ToString("N"))).FullName;
        var empty = Path.Combine(root,"Empty.scene.json");
        var scene = Path.Combine(root,"Delivery.scene.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        var scripts = typeof(Mileage).Assembly;
        using (var author = new Project(empty,scripts))
        {
            author.CreateBatch(author.State.Revision,[new NewObject("Cart",Scripts:[2901,2902])]);
            author.SaveNew(author.State.Revision,scene);
        }
        var game = Guid.NewGuid();
        string[] common = [tools,"--scene",scene,"--scripts",scripts.Location];
        string[] slot = ["--game-id",game.ToString("D"),"--checkpoint-directory",root,"--checkpoint-slot","5"];
        int commands = 0;
        string lastError="";
        async Task<JsonElement> RunCli(bool success, params string[] args)
        {
            ++commands;
            var start = new ProcessStartInfo("dotnet")
            {
                RedirectStandardOutput=true,RedirectStandardError=true,UseShellExecute=false,CreateNoWindow=true
            };
            foreach (string value in common.Concat(args)) start.ArgumentList.Add(value);
            using var child = Process.Start(start)!;
            var output = child.StandardOutput.ReadToEndAsync(cancel);
            var errors = child.StandardError.ReadToEndAsync(cancel);
            try { await child.WaitForExitAsync(cancel); }
            catch (OperationCanceledException) { if (!child.HasExited) child.Kill(true); throw; }
            lastError=await errors;
            Check((child.ExitCode == 0) == success,lastError);
            if (success) return JsonSerializer.Deserialize<JsonElement>(await output);
            Check(string.IsNullOrWhiteSpace(await output) && !string.IsNullOrWhiteSpace(await errors),
                  "Failed CLI command published a response");
            return default;
        }

        await RunCli(false,"--allow-checkpoint-writes");
        await RunCli(false,[..slot,"--allow-checkpoint-writes","--ticks","1"]);
        await RunCli(false,[..slot,"--checkpoint-info","--ticks","1"]);
        await RunCli(false,[..slot,"--ticks","1","--resume-checkpoint"]);
        await RunCli(false,[..slot,"--ticks","1","--write-checkpoint","old"]);
        await RunCli(false,[..slot[..^1],"05","--checkpoint-info"]);
        var fresh = await RunCli(true,[..slot,"--checkpoint-info"]);
        Check(fresh.GetProperty("Version").GetString()=="empty" && fresh.GetProperty("Records").GetInt32()==0,
              "CLI returned a nonempty slot");
        var first = await RunCli(true,[..slot,"--ticks","130","--write-checkpoint","empty"]);
        Check(first.GetProperty("Objects")[0].GetProperty("Local")[12].GetSingle()==390,"Wrong saved transform");
        var current = await RunCli(true,[..slot,"--checkpoint-info"]);
        string version = current.GetProperty("Version").GetString()!;
        Check(version!="empty" && current.GetProperty("Selected").GetString()=="1" &&
              current.GetProperty("Tick").GetString()=="130","Wrong save revision");
        await RunCli(false,[..slot,"--ticks","4","--write-checkpoint","empty"]);
        var disk = new GameSaveSlot(root,game,5);
        var before = disk.Read().Revision;
        var continued = await RunCli(true,[..slot,"--resume-checkpoint","--ticks","52"]);
        var control = await RunCli(true,"--ticks","182");
        Check(continued.GetProperty("Objects").GetRawText()==control.GetProperty("Objects").GetRawText() &&
              disk.Read().Revision==before,"CLI load changed disk or resumed incorrectly");

        int calls = 0;
        const string inspect="checkpoint_status",save="checkpoint_save",load="checkpoint_restore";
        // Full inventory verification distinguishes metadata and restore
        // access from write permission and from the scene-copy directory.
        await using (var off = await SceneClient.Connect("dotnet",
            [..common,"--stdio","--save-directory",root],cancel,ui:true))
            calls += off.Calls;
        await using var read = await SceneClient.Connect("dotnet",[ ..common,..slot,"--stdio" ],cancel,ui:true);
        var info = await read.Call(inspect);
        Check(info.GetProperty("version").GetString()==version && !info.GetProperty("writable").GetBoolean(),
              "Read client gained write access");
        await read.ExpectFailure(load,new(){["revision"]=read.Revision,["version"]="wrong"});
        var loaded = await read.Change(load,new(){["version"]=version});
        Check(loaded.GetProperty("state").GetProperty("tick").GetString()=="0" &&
              loaded.GetProperty("state").GetProperty("gameTick").GetString()=="130" &&
              loaded.GetProperty("state").GetProperty("restoredTick").GetString()=="130" &&
              loaded.GetProperty("checkpoint").GetProperty("tick").GetString()=="130","Session clock mismatch");
        await read.ExpectFailure(load,new(){["revision"]=read.Revision,["version"]=version});
        await read.Change("play_step",new(){["ticks"]=52});
        var observed = (await read.Call("scene_get",new(){["id"]="1"})).GetProperty("objects")[0];
        Check(observed.GetProperty("world")[12].GetSingle()==546 && observed.GetProperty("world")[13].GetSingle()==14,
              "MCP play did not resume");
        await read.Change("play_end");

        await using var writer = await SceneClient.Connect("dotnet",[ ..common,..slot,"--stdio","--allow-checkpoint-writes" ],cancel,ui:true);
        await writer.ExpectFailure(save,new(){["revision"]=writer.Revision,["version"]=version});
        await writer.Change(load,new(){["version"]=version});
        string stale = writer.Revision;
        await writer.Change("play_step",new(){["ticks"]=52});
        await writer.ExpectFailure(save,new(){["revision"]=stale,["version"]=version});
        await writer.ExpectFailure(save,new(){["revision"]=writer.Revision,["version"]="empty"});
        Check(before==disk.Read().Revision,"Rejected commands made a file change");
        var committed = await writer.Call(save,new(){["revision"]=writer.Revision,["version"]=version});
        var next = committed.GetProperty("checkpoint");
        string second = next.GetProperty("version").GetString()!;
        Check(next.GetProperty("writable").GetBoolean() && next.GetProperty("selected").GetString()=="2" &&
              next.GetProperty("tick").GetString()=="182" && second!=version,"Missing save receipt");
        await writer.ExpectFailure(save,new(){["revision"]=writer.Revision,["version"]=version});
        await read.ExpectFailure(load,new(){["revision"]=read.Revision,["version"]=version});
        await read.Change(load,new(){["version"]=second});
        var updated = (await read.Call("scene_get",new(){["id"]="1"})).GetProperty("objects")[0];
        Check(updated.GetProperty("world").GetRawText()==observed.GetProperty("world").GetRawText(),
              "Second client saw the wrong snapshot");
        await writer.Change("play_end");
        await read.Change("play_end");
        await RunCli(false,[..slot,"--ticks","1","--write-checkpoint",version]);
        await RunCli(true,[..slot,"--resume-checkpoint","--ticks","18","--write-checkpoint",second]);
        var end = await writer.Call(inspect);
        Check(end.GetProperty("selected").GetString()=="3" && end.GetProperty("tick").GetString()=="200",
              "CLI and MCP slot heads differ");

        // Deliberate damage to the newest generated test file. The
        // read-only host must report recovery and leave the file alone.
        var damaged = Path.Combine(root,game.ToString("N"),"slot-5","save-0000000000000003.csave");
        File.WriteAllBytes(damaged,[1,2,3]);
        var rollback = await RunCli(true,[..slot,"--resume-checkpoint","--ticks","18"]);
        Check(lastError.Contains("Checkpoint 3 is damaged. Using 2.") &&
              rollback.GetProperty("Objects")[0].GetProperty("Local")[12].GetSingle()==600,
              "CLI omitted the fallback warning or resumed the wrong generation");
        var recovered = await read.Call(inspect);
        Check(recovered.GetProperty("latest").GetString()=="3" && recovered.GetProperty("selected").GetString()=="2" &&
              recovered.GetProperty("recovered").GetBoolean(),"Missing recovery status");
        await read.Change(load,new(){["version"]=recovered.GetProperty("version").GetString()});
        await read.Change("play_end");
        Check(new FileInfo(damaged).Length==3,"Read-only caller replaced a damaged save");
        calls += writer.Calls + read.Calls;
        Console.WriteLine($"Checkpoint CLI commands={commands}, MCP calls={calls}. Disabled, read, write, stale clients, recovery and 200 ticks passed");
    }
}
