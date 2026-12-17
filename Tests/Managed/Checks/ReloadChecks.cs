using Cosmic;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static class ReloadChecks
{
    private static ScriptField[] Values(int speed, bool draft = false) => [
        new(6101,1,speed),new(6101,2,0.1f),new(6101,3,true),new(6101,4,new Vector3(3,0,0)),
        new(6101,5,"Crane Ω"),draft ? ScriptField.Draft(6101,6,1) : ScriptField.Reference(6101,6,2)
    ];

    private static void Reject(Action operation, string description)
    {
        try { operation(); }
        catch (Exception failure) when (failure is ArgumentException or InvalidOperationException)
        {
            if (failure.Message.Contains(description,StringComparison.OrdinalIgnoreCase)) return;
            throw new Exception($"Expected {description}, received {failure.Message}",failure);
        }
        throw new Exception("Replacement accepted despite " + description);
    }

    private static string Drive(string root, string variant) => Path.Combine(root,variant,"out","Drive.dll");
    private static string Gears(string root, string variant) => Path.Combine(root,variant,"out","Gearbox.dll");

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference Exercise(Project game, string root, Assembly original)
    {
        var next = new AssemblyLoadContext("Changed",isCollectible:true);
        try
        {
            var weak = new WeakReference(next,true);
            next.LoadFromAssemblyPath(Gears(root,"FAST"));
            var revised = next.LoadFromAssemblyPath(Drive(root,"REVISED"));
            var state = game.State;
            game.ReloadScripts(state.Revision,revised);
            var fresh = game.State;
            Check(fresh.Revision == state.Revision with { Edit = state.Revision.Edit+1 } &&
                  state with { Revision = fresh.Revision } == fresh && game.ScriptTypes.Count == 2 &&
                  game.DescribeScript(6101)[0].Name == "Velocity" && game.Actions.Buttons[0].Controls[0] == "Key.G",
                  "Replacement lost metadata, controls or state");
            Reject(() => game.ReloadScripts(state.Revision,original),"Stale");
            Reject(() => game.SetScriptFields(state.Revision,1,6101,Values(6)),"Stale");
            game.Redo(game.State.Revision);
            Check(game.GetScriptFields(1,6101).SequenceEqual(Values(12)),"Could not restore a saved value");
            game.Undo(game.State.Revision);
            Check(game.GetScriptFields(1,6101).SequenceEqual(Values(5)),"Undo failed across a build");
            game.Play(game.State.Revision);
            Reject(() => game.ReloadScripts(game.State.Revision,original),"Stop play");
            var playing = game.State;
            var live = game.Observe(playing.Revision,1,6101);
            Check(live[0].Integer == 2 && live[2].Text == "Crane Ω" && live[3].Integer == 1 &&
                  game.Find(1).Local.M42 == 23,"Script did not bind the new class or saved values");
            // Exercise every typed accessor in a collectible script assembly.
            // Neither the batch storage nor its compiled readers may keep
            // this assembly alive after the next successful replacement.
            var batch=new ScriptField[live.Length*2];
            Check(game.ReadObservations(playing.Revision,6101,[1,1],batch)==batch.Length &&
                  batch.AsSpan(0,live.Length).SequenceEqual(live) && batch.AsSpan(live.Length).SequenceEqual(live),
                  "The reloaded component has stale observed values");
            game.Advance(playing.Revision,65536);
            Check(game.Find(1).Local.M41 == 30*65536 && game.ScriptAllocatedBytes == 0,
                  $"Changed game ran stale code or allocated per tick. Position {game.Find(1).Local.M41}, allocated {game.ScriptAllocatedBytes} bytes");
            live=game.Observe(game.State.Revision,1,6101);
            Check(game.ReadObservations(game.State.Revision,6101,[1],batch)==live.Length &&
                  batch.AsSpan(0,live.Length).SequenceEqual(live),"Batch readers lost the reloaded component");
            game.Stop(game.State.Revision);
            game.ReloadScripts(game.State.Revision,original);
            return weak;
        }
        finally { next.Unload(); }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference Prepared(Project game, string blank, string root, Assembly original)
    {
        var next=new AssemblyLoadContext("Batch",isCollectible:true);
        var conflict=new AssemblyLoadContext("Conflicting",isCollectible:true);
        try
        {
            var weak=new WeakReference(next,true);
            next.LoadFromAssemblyPath(Gears(root,"FAST"));
            conflict.LoadFromAssemblyPath(Gears(root,"STANDARD"));
            var code=next.LoadFromAssemblyPath(Drive(root,"BATCH"));
            var bad=conflict.LoadFromAssemblyPath(Drive(root,"CONFLICT"));
            Revision Now()=>game.State.Revision;
            var before=game.State;
            var stamp=before.Revision;
            try { game.PrepareScripts(stamp,code,new(true)); throw new Exception("Cancelled candidate compiled"); }
            catch (OperationCanceledException) {}
            try { game.PrepareScripts(stamp,bad); throw new Exception("Ambiguous fixed update accepted"); }
            catch (ArgumentException error) when (error.Message.Contains("cannot override",StringComparison.Ordinal)) {}
            using (var discarded=game.PrepareScripts(stamp,code))
            {
                discarded.Dispose();
                Reject(()=>game.PublishScripts(stamp,discarded),"discarded");
            }
            using var peer=new Project(blank,null,true);
            using var stale=game.PrepareScripts(stamp,code);
            using var candidate=Task.Run(()=>game.PrepareScripts(stamp,code)).GetAwaiter().GetResult();
            Check(candidate.Origin==stamp && candidate.ScriptTypes.Count==1 &&
                  candidate.Actions.Buttons[0].Controls[0]=="Key.E","Wrong candidate metadata");
            Reject(()=>peer.PublishScripts(stamp,candidate),"project");
            Check(before==game.State,"Failed preparation changed the active project");
            game.PublishScripts(stamp,candidate);
            Reject(()=>game.PublishScripts(stamp,candidate),"already used");
            Reject(()=>game.PublishScripts(Now(),stale),"stale");
            Reject(()=>game.PublishScripts(stamp,stale),"stale");
            Reject(()=>game.PublishScripts(stamp,stale),"already used");
            var committed=game.State;
            Check(committed.CanRedo && committed.Revision.Edit==stamp.Edit+1,"Duplicate script commit");
            game.Play(Now());
            game.Advance(Now(),4096);
            Check(game.Find(1).Local.M41==4096*15 && game.ScriptAllocatedBytes==0,
                  "Batched reload changed state or allocated");
            game.Stop(Now());
            game.ReloadScripts(Now(),original);
            return weak;
        }
        finally { next.Unload(); conflict.Unload(); }
    }

    private static void Local(string root, string work)
    {
        string blank = Path.Combine(work,"Empty.scene.json");
        File.WriteAllText(blank,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        using var game = new Project(blank,null,true);
        var original = new AssemblyLoadContext("Original",isCollectible:true);
        var narrow = new AssemblyLoadContext("Narrow",isCollectible:true);
        try
        {
            original.LoadFromAssemblyPath(Gears(root,"STANDARD"));
            var entry = original.LoadFromAssemblyPath(Drive(root,"FIRST"));
            narrow.LoadFromAssemblyPath(Gears(root,"STANDARD"));
            var incompatible = narrow.LoadFromAssemblyPath(Drive(root,"NARROW"));
            game.ReloadScripts(game.State.Revision,entry);
            game.CreateBatch(game.State.Revision,[
                new("Cargo",Scripts:[6101],Fields:Values(5,true)),new("Pivot",Local:Matrix4x4.CreateTranslation(0,23,0))]);
            game.Select(game.State.Revision,2);
            game.SaveNew(game.State.Revision,Path.Combine(work,"Line.scene.json"));
            game.Play(game.State.Revision);
            var trace = new TickInput[4];
            game.Advance(game.State.Revision,4);
            Check(game.Find(1).Local.M41==20,"Wrong first build");
            InputReplay.Capture(game.Actions,trace,game.WorldDigest(game.State.Revision)).SaveNew(Path.Combine(work,"Drive.creplay"));
            game.Stop(game.State.Revision);
            game.SetScriptFields(game.State.Revision,1,6101,Values(12));
            var state = game.State;
            Reject(() => game.ReloadScripts(state.Revision,incompatible),"Scene object 1");
            Check(state == game.State && game.GetScriptFields(1,6101).SequenceEqual(Values(12)),"Rejected build changed fields");
            game.Undo(game.State.Revision);
            state = game.State;
            Reject(() => game.ReloadScripts(state.Revision,incompatible),"Edit history object 1");
            Check(state == game.State && state.CanRedo,"Failed build displaced redo");
            var weak = Exercise(game,root,entry);
            for (int i=0; i<10 && weak.IsAlive; ++i)
            {
                GC.Collect();
                GC.WaitForPendingFinalizers();
            }
            Check(!weak.IsAlive,"A retired context stayed rooted after using exposed fields and observations");
            for (int i=0; i<64; ++i)
            {
                var stamp = game.State.Revision;
                Task<bool> Send() => Task.Run(() =>
                {
                    try { game.ReloadScripts(stamp,entry); return true; }
                    catch (InvalidOperationException failure) when (failure.Message.Contains("Stale")) { return false; }
                });
                var race = Task.WhenAll(Send(),Send()).GetAwaiter().GetResult();
                Check(race[0] != race[1] && game.State.Revision.Edit == stamp.Edit+1, "Double publication");
            }
            game.Play(game.State.Revision);
            game.Advance(game.State.Revision,2);
            game.Stop(game.State.Revision);
            var logs = new DiagnosticEntry[4];
            Check(game.ReadDiagnostics(0,logs).Count == 3 && logs[0].Message == "Started version=1" &&
                  logs[1].Message == "Started version=2" && logs[2].Message == logs[0].Message,
                  "Script replacement erased the log or reused the wrong game");
            var batch=Prepared(game,blank,root,entry);
            for (int i=0;i<12 && batch.IsAlive;++i)
            {
                GC.Collect();
                GC.WaitForPendingFinalizers();
            }
            Check(!batch.IsAlive,"A prepared or retired batch pinned a game assembly");
            Console.WriteLine("Prepared reload kept the previous build on cancellation, conflict, foreign, discarded and stale attempts");
            Console.WriteLine("C# reload kept six field types, undo/redo and script logs. Retired code and observation readers collected after 65536 ticks. All 64 races had one winner.");
        }
        finally { original.Unload(); narrow.Unload(); }
    }

    private static async Task Agent(string root, string work, string host, int cycles)
    {
        string main = Path.Combine(work,"Drive.dll"), gear = Path.Combine(work,"Gearbox.dll");
        string probe = Path.Combine(work,"Constructors.txt");
        void Replace(string variant, string helper = "STANDARD")
        {
            File.Copy(Gears(root,helper),gear,true);
            File.Copy(Drive(root,variant),main,true);
        }
        Replace("FIRST");
        const string bindings = "{\"cosmicBindings\":1,\"controls\":{\"Boost\":[\"Key.P\"]}}";
        File.WriteAllText(Path.Combine(work,"Override.json"),bindings);
        var start = new ProcessStartInfo("dotnet")
        {
            WorkingDirectory=work, UseShellExecute=false, CreateNoWindow=true,
            RedirectStandardInput=true, RedirectStandardOutput=true,
            ArgumentList =
            {
                host,"--scene","Line.scene.json","--scripts","Drive.dll","--reload-scripts","--diagnostics","--stdio",
                "--bindings","Override.json","--replay","Drive.creplay","--save-directory",work
            }
        };
        start.Environment["COSMIC_RELOAD_CONSTRUCTOR_PROBE"] = probe;
        await McpSoak.WithServer(start,TimeSpan.FromMinutes(2 + cycles/120.0),async (client,server,token) =>
        {
            var tools = await client.ListToolsAsync(cancellationToken:token);
            McpChecks.Inventory(tools.Select(t=>t.Name),scripts:true,observations:true,copies:true,replay:true,diagnostics:true,reload:true);
            int calls = 0;
            async Task<CallToolResult> Send(string name, Dictionary<string,object?>? values = null)
            {
                ++calls;
                return await client.CallToolAsync(name,values,cancellationToken:token);
            }
            static string Error(CallToolResult response) =>
                string.Join(" ",response.Content.OfType<TextContentBlock>().Select(t=>t.Text));
            async Task<JsonElement> Call(string name, Dictionary<string,object?>? values = null)
            {
                var response = await Send(name,values);
                if (response.IsError == true || response.StructuredContent == null) throw new Exception(name+" failed. "+Error(response));
                return response.StructuredContent.Value;
            }
            static string Text(JsonElement v, string name) => v.GetProperty(name).GetString()!;
            static string Revision(JsonElement v) => Text(v,"revision");
            static string Stamp(JsonElement v) => Revision(v.GetProperty("state"));
            Task<JsonElement> Inspect() => Call("scene_script_status");
            var status = await Inspect();
            string revision = Stamp(status);
            string active = Text(status,"active");
            Check(Text(status,"onDisk")==active && active.Length==64 && status.GetProperty("assemblies").GetInt32()==2,
                  "Missing managed dependency or initial fingerprint");
            Dictionary<string,object?> Request(string key) => new() { ["revision"]=revision,["onDisk"]=key };
            async Task RejectBuild(string digest, string message)
            {
                var rejected = await Send("scene_reload_scripts",Request(digest));
                if (rejected.IsError!=true || !Error(rejected).Contains(message,StringComparison.OrdinalIgnoreCase))
                    throw new Exception("Expected "+message+", received "+Error(rejected));
                var after = await Inspect();
                Check(Stamp(after)==revision && Text(after,"active")==active,"Rejected build displaced working scripts");
            }
            async Task Mutate(string command, Dictionary<string,object?>? args=null)
            {
                args ??= [];
                args.Add("revision",revision);
                revision = Revision(await Call(command,args));
            }
            async Task CheckPlay(int generation, int distance, bool checkStatic=true)
            {
                await Mutate("play_begin");
                var live = await Call("play_observe",new() { ["id"]="1",["script"]="6101",["revision"]=revision });
                var initial = live.GetProperty("fields");
                Check(initial[0].GetProperty("value").GetProperty("integer").GetInt32()==generation &&
                      (!checkStatic || initial[3].GetProperty("value").GetProperty("integer").GetInt32()==1),
                      "Unexpected class version or shared static data survived in a new build");
                var batch = await Call("play_observe_batch",new() { ["ids"]=new[]{"1","1"},["script"]="6101",["revision"]=revision });
                var rows=batch.GetProperty("rows");
                Check(rows.GetArrayLength()==2 && initial.GetArrayLength()==batch.GetProperty("columns").GetArrayLength(),
                      "Wrong live schema after reload");
                for (int j=0;j<initial.GetArrayLength();j++)
                    Check(rows[0].GetProperty("values")[j].GetRawText()==initial[j].GetProperty("value").GetRawText() &&
                          rows[1].GetProperty("values")[j].GetRawText()==initial[j].GetProperty("value").GetRawText(),
                          "Batch reader bound a retired component");
                await Mutate("play_step",new() { ["ticks"]=2,["held"]=new[]{"Boost"} });
                var item = await Call("scene_get",new() { ["id"]="1" });
                Check(item.GetProperty("objects")[0].GetProperty("local")[12].GetSingle()==distance,"Wrong compiled movement");
                await Mutate("play_end");
            }

            var untouched = await Call("scene_reload_scripts",Request(active));
            Check(Stamp(untouched)==revision && !untouched.GetProperty("changed").GetBoolean(),"No-op reload invalidated clients");
            await Mutate("scene_set_script_fields",new() { ["id"]="1",["script"]="6101",
                ["values"]=new[] { new {field=1,integer=12} } });
            await Mutate("scene_undo");
            await Mutate("scene_select",new() { ["id"]="2" });
            File.WriteAllText(Path.Combine(work,"Override.json"),"invalid later binding");
            string motor = Path.Combine(work,"ValidationMotor.dll");
            File.WriteAllBytes(motor,[1,2,3]);
            status = await Inspect();
            Check(Text(status,"issue").Contains("Native game libraries"),"The new native module was missed");
            await RejectBuild(active,"Restart");
            File.Move(motor,motor+".unused");
            using (File.Open(main,FileMode.Open,FileAccess.Write,FileShare.None))
            {
                status = await Inspect();
                Check(Text(status,"active")==active && !string.IsNullOrEmpty(Text(status,"issue")),
                      "An in-progress build looked ready");
                await RejectBuild(active,"load");
            }
            File.Copy(Gears(root,"FAST"),main,true);
            await RejectBuild(Text(await Inspect(),"onDisk"),"assembly name changed");
            Replace("NARROW");
            string narrow = Text(await Inspect(),"onDisk");
            await RejectBuild(narrow,"Edit history object 1");
            Replace("OTHER_INPUT");
            await RejectBuild(Text(await Inspect(),"onDisk"),"previous game actions");
            Replace("DUPLICATE");
            await RejectBuild(Text(await Inspect(),"onDisk"),"Duplicate script");
            File.WriteAllBytes(main,[1,2,3]);
            status = await Inspect();
            Check(Text(status,"active")==active && status.GetProperty("issue").GetString()!.Length>0 && Stamp(status)==revision,
                  "Malformed DLL displaced the active image");
            await RejectBuild(active,"load");
            Replace("REVISED");
            string candidate = Text(await Inspect(),"onDisk");
            Replace("REVISED","FAST");
            string changed = Text(await Inspect(),"onDisk");
            Check(candidate!=changed,"Helper-only change did not affect the build digest");
            await RejectBuild(candidate,"changed");
            File.Move(gear,gear+".old");
            await RejectBuild(Text(await Inspect(),"onDisk"),"load");
            File.Move(gear+".old",gear);
            Check(!File.Exists(probe),"Inspection or schema checks constructed a script");
            await Mutate("play_begin");
            await RejectBuild(changed,"Stop play");
            var played = await Call("play_replay",new() { ["revision"]=revision });
            Check(played.GetProperty("matched").GetBoolean(),"Rejection changed the old replay");
            revision=Stamp(played);
            await Mutate("play_end");

            var requests = await Task.WhenAll(Send("scene_reload_scripts",Request(changed)),Send("scene_reload_scripts",Request(changed)));
            Check(requests.Count(r=>r.IsError==true)==1,"Replacement committed twice");
            var winner = requests.Single(r=>r.IsError!=true).StructuredContent!.Value;
            Check(Text(winner,"active")==changed && winner.GetProperty("changed").GetBoolean() &&
                  Text(winner.GetProperty("state"),"selection")=="2" && winner.GetProperty("state").GetProperty("canRedo").GetBoolean(),
                  "Successful replacement lost selection or redo");
            revision=Stamp(winner);
            active=changed;
            var schema=(await Call("scene_script_fields",new() { ["script"]="6101",["id"]="1" })).GetProperty("schema");
            Check(Text(schema[0],"name")=="Velocity" &&
                  (await Call("scene_script_types")).GetProperty("scripts").GetArrayLength()==2 &&
                  (await Call("play_actions")).GetProperty("buttons")[0].GetProperty("controls")[0].GetString()=="Key.P",
                  "Lost candidate controls, schema or pinned binding overrides");
            await Mutate("scene_redo");
            await Mutate("scene_undo");
            File.Move(gear,gear+".moved");
            File.Move(main,main+".moved");
            await CheckPlay(2,120);
            File.Move(main+".moved",main);
            File.Move(gear+".moved",gear);
            var copy=await Call("scene_save_copy",new() { ["revision"]=revision });
            Check(File.ReadAllBytes(Path.Combine(work,Text(copy,"file"))).SequenceEqual(File.ReadAllBytes(Path.Combine(work,"Line.scene.json"))),
                  "Replacing code or play changed serialized data");

            string output = Path.Combine(work,"Replacements.csv");
            using var trace = new StreamWriter(new FileStream(output,FileMode.CreateNew,FileAccess.Write));
            trace.WriteLine("Cycle,Version,Calls,ReplaceMs,Pending,PrivateBytes,WorkingSetBytes,Handles,Digest");
            for (int i=0; i<cycles; ++i)
            {
                int version = i%2+1;
                Replace(version==1 ? "FIRST" : "REVISED",version==1 ? "STANDARD" : "FAST");
                var inspected = await Inspect();
                Check(Stamp(inspected)==revision && active==Text(inspected,"active"),"Stale script state");
                string digest=Text(inspected,"onDisk");
                long before=Stopwatch.GetTimestamp();
                var result=await Call("scene_reload_scripts",Request(digest));
                double ms=Stopwatch.GetElapsedTime(before).TotalMilliseconds;
                Check(result.GetProperty("changed").GetBoolean() && Text(result,"active")==digest &&
                      result.GetProperty("unloadErrors").GetInt32()==0 && Stamp(result)!=revision,
                      "Replacement skipped or teardown failed");
                revision=Stamp(result);
                active=digest;
                await CheckPlay(version,version==1 ? 20 : 120);
                server.Refresh();
                int pending=result.GetProperty("pendingUnloads").GetInt32();
                trace.WriteLine(FormattableString.Invariant(
                    $"{i+1},{version},{calls},{ms:F4},{pending},{server.PrivateMemorySize64},{server.WorkingSet64},{server.HandleCount},{digest}"));
            }
            var log=await Call("play_logs",new(){ ["limit"]=1 });
            Check(ulong.Parse(Text(log,"latest"),CultureInfo.InvariantCulture)==(ulong)cycles+2 &&
                  File.ReadAllLines(probe).Length==cycles+2, "Reload ran code outside play or lost log history");
            Replace("FAULT");
            var duringFault = await Call("scene_reload_scripts",Request(Text(await Inspect(),"onDisk")));
            revision = Stamp(duringFault);
            await CheckPlay(1,20);
            Replace("REVISED","FAST");
            string rollback = Text(await Inspect(),"onDisk");
            var retiring = Call("scene_reload_scripts",Request(rollback));
            using (var deadline = CancellationTokenSource.CreateLinkedTokenSource(token))
            {
                deadline.CancelAfter(TimeSpan.FromSeconds(15));
                while (!File.Exists(probe+".unloading") && !retiring.IsCompleted)
                    await Task.Delay(10,deadline.Token);
                Check(File.Exists(probe+".unloading"),"The game did not begin unloading");
                try
                {
                    var during = await Inspect();
                    Check(Stamp(during)!=revision && Text(during,"active")==rollback,"Publication awaited game teardown");
                    var rejected = await Send("scene_reload_scripts",new() { ["revision"]=Stamp(during),["onDisk"]=rollback });
                    Check(rejected.IsError==true && Error(rejected).Contains("in progress") &&
                          !File.Exists(probe+".timeout"),"The retiring game locked the scene or allowed a second reload");
                }
                finally { File.WriteAllText(probe+".continue","done"); }
            }
            var recovered = await retiring;
            revision = Stamp(recovered);
            Check(recovered.GetProperty("changed").GetBoolean() &&
                  recovered.GetProperty("unloadErrors").GetInt32()==1 &&
                  (await Inspect()).GetProperty("unloadErrors").GetInt32()==1,
                  "A throwing unload handler erased or misreported the successful replacement");
            await CheckPlay(2,120);
            Console.WriteLine("The working build survived a locked file, a changed native module and an unrelated DLL. A paused unload handler left the scene responsive. Its exception was reported and the new game ran.");
            Console.WriteLine($"MCP ran {cycles} replacement cycles plus rejection and recovery checks across {calls} calls. Old code survived invalid images, a missing dependency, changed checksums, invalid history and input conflicts.");
            Console.WriteLine("Script replacement trace "+output);
        });
    }

    internal static async Task Run(string root, string tool, int cycles)
    {
        if (cycles is < 1 or > 10000) throw new ArgumentOutOfRangeException(nameof(cycles));
        var work = Directory.CreateDirectory(Path.Combine(root,"Workspace Ω " + Guid.NewGuid().ToString("N"))).FullName;
        Local(root,work);
        await Agent(root,work,tool,cycles);
    }
}
