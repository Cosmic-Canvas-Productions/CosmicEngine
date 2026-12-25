using Cosmic;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

[Script(2101)]
public sealed class FollowProbe : Behaviour
{
    [Expose(1, Minimum = -4, Maximum = 4)] public float Gain = 1;
    [Expose(2)] public Vector3 Offset;
    [Expose(3)] public ObjectReference Target;
    [Expose(4)] public bool Enabled = true;
    [Expose(5)] public int Priority;
    [Expose(6)] public string Caption = "default";
    public int Hidden;
    internal static int Starts, Expired, Constructed;
    internal static ObjectReference Prior;
    internal static string LastCaption = "";

    public FollowProbe() => ++Constructed;
    public override void OnStart(ScriptContext item)
    {
        ++Starts;
        LastCaption = Caption;
        if (Prior.IsSet)
        {
            try { _ = item.WorldOf(Prior); }
            catch (InvalidOperationException) { ++Expired; }
        }
        Prior = Target;
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (Enabled && Target.IsSet)
        {
            ref readonly var pose = ref item.WorldOf(Target);
            item.Local.M41 = pose.M41 * Gain + Offset.X;
            item.Local.M42 = Offset.Y + Priority;
            item.Local.M43 = Offset.Z;
        }
    }
}

internal static class FieldChecks
{
    private static ScriptField[] Values() =>
    [
        new(2101, 1, 1.5f), new(2101, 2, new Vector3(3, 5, -1)), ScriptField.Reference(2101, 3, 2),
        new(2101, 4, true), new(2101, 5, -2), new(2101, 6, "Dial Ω\n✦")
    ];

    private static void Reject(Action operation)
    {
        try { operation(); }
        catch (Exception error) when (error is InvalidOperationException or ArgumentException) { return; }
        throw new Exception("Invalid field operation succeeded");
    }

    private static void Patches(string empty)
    {
        using var project = new Project(empty, typeof(FollowProbe).Assembly);
        int constructed = FollowProbe.Constructed;
        ScriptField[] all = Values();
        project.CreateBatch(project.State.Revision, [
            new("First", Scripts: [2101], Fields: [all[0], all[1], ScriptField.Draft(2101,3,1), all[3], all[4], all[5]]),
            new("Second", Scripts: [2101], Fields: [all[1], all[4]])
        ]);
        var original = project.State.Revision;
        ScriptField gain = new(2101,1,3.5f);
        project.PatchScriptFields(original,1,2101,[gain],[5]);
        var changed = project.State.Revision;
        ScriptField[] after = [gain, all[1], all[2], all[3], all[5]];
        Check(project.GetScriptFields(1,2101).SequenceEqual(after), "Scalar patch changed unrelated fields");
        project.PatchScriptFields(changed,1,2101,[gain],[5]);
        Reject(() => project.PatchScriptFields(original,1,2101,[],[1]));
        Reject(() => project.PatchScriptFields(changed,1,2101,[]));
        Reject(() => project.PatchScriptFields(changed,1,2101,[],[7]));
        Reject(() => project.PatchScriptFields(changed,1,2101,[gain],[1]));
        Reject(() => project.PatchScriptFields(changed,1,2101,[],[2,2]));
        Reject(() => project.PatchScriptFields(changed,1,2101,[gain,gain]));
        Reject(() => project.PatchScriptFields(changed,1,2101,[],new uint[65]));
        Reject(() => project.PatchScriptFields(changed,1,2101,[new(2102,1,1f)]));
        Reject(() => project.PatchScriptFields(changed,1,2101,[new(2101,1,4.1f)]));
        Reject(() => project.PatchScriptFields(changed,1,2101,[ScriptField.Draft(2101,3,0)]));
        Reject(() => project.PatchScriptFieldsBatch(changed,[]));
        Reject(() => project.PatchScriptFieldsBatch(changed,new ScriptFieldPatch[Project.MaximumSceneObjects+1]));
        Reject(() => project.PatchScriptFieldsBatch(changed,[new(1,2101)]));
        Reject(() => project.PatchScriptFieldsBatch(changed,[new(1,2101,[all[4]]),new(1,2101,Reset:[3])]));
        Reject(() => project.PatchScriptFieldsBatch(changed,[
            new(1,2101,[all[4]]),new(2,2101,[ScriptField.Reference(2101,3,3)])]));
        Check(project.State.Revision == changed && project.GetScriptFields(1,2101).SequenceEqual(after),
              "Invalid or repeated patch committed changes");
        project.PatchScriptFieldsBatch(changed, [
            new(2,2101,[all[5],all[0]],[2]),new(1,2101,[new(2101,6,"Ωβ")],[2,4])]);
        var both = project.State.Revision;
        Check(project.GetScriptFields(2,2101).SequenceEqual([all[0],all[4],all[5]]) &&
              project.GetScriptFields(1,2101).SequenceEqual([gain,all[2],new(2101,6,"Ωβ")]),
              "Batch failed to preserve UTF-8, numeric values or references");
        project.Undo(both);
        Check(project.GetScriptFields(1,2101).SequenceEqual(after) &&
              project.GetScriptFields(2,2101).SequenceEqual([all[1],all[4]]), "Partial batch undo");
        project.Redo(project.State.Revision);
        project.PatchScriptFieldsBatch(project.State.Revision,[new(1,2101,Reset:[6]),new(2,2101,Reset:[5])]);
        project.PatchScriptFields(project.State.Revision,2,2101,[],[6]);
        Check(project.GetScriptFields(1,2101).SequenceEqual([gain,all[2]]) &&
              project.GetScriptFields(2,2101).SequenceEqual([all[0]]) && FollowProbe.Constructed == constructed,
              "Reset ran a constructor or changed unrelated values");
    }

    private static string Local(string empty, string root)
    {
        using var project = new Project(empty, typeof(FollowProbe).Assembly, true);
        int constructed = FollowProbe.Constructed;
        var schema = project.DescribeScript(2101);
        Check(schema.Count == 6 && schema[0].Name == "Gain" && schema[0].Minimum == -4 &&
              schema[0].Maximum == 4 && schema[2].Kind == ScriptFieldKind.Object, "Wrong script field descriptions");
        var first = project.CreateBatch(project.State.Revision, [
            new("Pointer", Scripts: [2101], Fields: [ScriptField.Draft(2101, 3, 1)]),
            new("Dial", Local: Matrix4x4.CreateTranslation(4,0,0))
        ]);
        Check(first == 1 && project.GetScriptFields(1,2101).Single().Target == 2, "Unresolved draft reference");
        var before = project.State.Revision;
        var values = Values();
        project.SetScriptFields(before, 1, 2101, values);
        var saved = project.State.Revision;
        Check(FollowProbe.Constructed == constructed && project.GetScriptFields(1,2101).SequenceEqual(values),
              "Inspection ran a constructor or lost data");
        Reject(() => project.SetScriptFields(before,1,2101,[]));
        foreach (var invalid in new ScriptField[]
        {
            new(2101, 1, true), new(2101, 1, 4.1f), new(2101, 2, new Vector3(0,0,float.NaN)),
            new(2101, 7, 42), new(2101, 6, "\0"), new(2101, 6, new string('Ω', 513)),
            new(2101, 6, "\udfff"), ScriptField.Draft(2101, 3, 0), ScriptField.Reference(2101, 3, 3)
        }) Reject(() => project.SetScriptFields(saved,1,2101,[invalid]));
        Reject(() => project.SetScriptFields(saved,1,2101,[values[0],values[0]]));
        Reject(() => project.CreateBatch(saved,[new("A", Scripts: [2101], Fields: [ScriptField.Draft(2101,3,1)])]));
        Reject(() => project.CreateBatch(saved,[new("A", Fields: [values[0]])]));
        Check(project.State.Revision == saved && project.GetScriptFields(1,2101).SequenceEqual(values),
              "Rejected fields replaced valid values");
        project.Undo(saved);
        Check(project.GetScriptFields(1,2101).Length == 1, "Undo lost prior overrides");
        project.Redo(project.State.Revision);
        string file = Path.Combine(root, "Fields.scene.json");
        project.SaveNew(project.State.Revision, file);
        FollowProbe.Prior = default;
        int expired = FollowProbe.Expired;
        project.Play(project.State.Revision);
        project.Advance(project.State.Revision, 2048);
        Check(project.Find(1).Local.Translation == new Vector3(9,3,-1) &&
              FollowProbe.LastCaption == values[5].Text, "Failed to apply startup fields");
        Reject(() => project.SetScriptFields(project.State.Revision,1,2101,[]));
        Reject(() => project.PatchScriptFields(project.State.Revision,1,2101,[],[1]));
        long allocations = project.ScriptAllocatedBytes;
        project.Advance(project.State.Revision, 65536);
        Check(project.ScriptAllocatedBytes == allocations, "Linked script allocated during fixed updates");
        using (var other = new Project(file, typeof(FollowProbe).Assembly))
        {
            other.Play(other.State.Revision);
            Check(FollowProbe.Expired == expired + 1, "Reference crossed projects");
            other.Stop(other.State.Revision);
        }
        project.Stop(project.State.Revision);
        project.SetScriptFields(project.State.Revision, 1, 2101, []);
        project.Play(project.State.Revision);
        Check(FollowProbe.LastCaption == "default" && FollowProbe.Expired == expired + 2,
              "Old link or field values survived play restart");
        project.Stop(project.State.Revision);
        using var inspection = new Project(file);
        Check(inspection.GetScriptFields(1,2101).SequenceEqual(values),"Unloaded fields changed");
        Reject(() => inspection.SetScriptFields(inspection.State.Revision,1,2101,values));
        Reject(() => inspection.SetScriptFields(inspection.State.Revision,1,2101,[]));
        Reject(() => inspection.PatchScriptFields(inspection.State.Revision,1,2101,[],[1]));
        var unknown = Path.Combine(root,"Unknown.scene.json");
        var json = JsonNodeFrom(file);
        json["objects"]![0]!["scriptFields"]![0]!["id"] = 9876;
        // Earlier constructor side effects must not escape a bad binding
        // on a later object, even when the file order differs from play.
        json["objects"]![0]!["id"] = "3";
        json["objects"]![1]!["scripts"] = new System.Text.Json.Nodes.JsonArray("2101");
        json["lastId"] = "3";
        File.WriteAllText(unknown,json.ToJsonString());
        int starts = FollowProbe.Starts;
        constructed = FollowProbe.Constructed;
        using var mismatch = new Project(unknown, typeof(FollowProbe).Assembly);
        var stale=mismatch.ReviewScripts(mismatch.State.Revision);
        Check(stale is {Current:1,Historical:0} && stale.Issues is
            [{Object:3,Script:2101,Field:9876,Reason:ScriptIssueReason.MissingField}] &&
            FollowProbe.Constructed==constructed,"Review missed a stale field or ran a constructor");
        Reject(() => mismatch.Play(mismatch.State.Revision));
        Check(!mismatch.State.Playing && mismatch.Find(3).Local == Matrix4x4.Identity && FollowProbe.Starts == starts &&
              FollowProbe.Constructed == constructed,
              "Stale assembly started a partially bound scene");
        mismatch.SetScriptFields(mismatch.State.Revision,3,2101,values);
        mismatch.SetScripts(mismatch.State.Revision,3,[9999]);
        var unresolved=mismatch.ReviewScripts(mismatch.State.Revision,capacity:1);
        Check(unresolved.Current==1 && unresolved.Historical>=1 && unresolved.HasMore &&
            unresolved.Issues is [{Object:3,Script:9999,Action:0,Reason:ScriptIssueReason.MissingScript}],
            "The live missing script was not the first issue");
        var page=mismatch.ReviewScripts(mismatch.State.Revision,offset:1);
        Check(page.Issues.Length==(int)unresolved.Total-1 && page.Issues.All(i=>i.Action>0) && !page.HasMore,
            "Script review page lost a history issue");
        Reject(() => mismatch.Play(mismatch.State.Revision));
        Check(!mismatch.State.Playing && FollowProbe.Constructed == constructed, "Missing script ran a constructor");
        mismatch.Undo(mismatch.State.Revision);
        mismatch.Play(mismatch.State.Revision);
        mismatch.Advance(mismatch.State.Revision,1);
        Check(mismatch.Find(3).Local.Translation == new Vector3(9,3,-1),"Failed to repair stale binding and restart");
        mismatch.Stop(mismatch.State.Revision);
        Console.WriteLine("C# field schema, UTF-8, strict ranges, unscripted targets, 65536 linked ticks and play isolation passed");
        return file;
    }

    private static System.Text.Json.Nodes.JsonNode JsonNodeFrom(string path) =>
        System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(path))!;

    private static async Task Agent(string file, string root, string host, bool trusted)
    {
        using var cancel = new CancellationTokenSource(TimeSpan.FromSeconds(60));
        var token = cancel.Token;
        List<string> args = [Path.GetFullPath(host), "--stdio", "--scene", file, "--save-directory",root];
        if (trusted) args.AddRange(["--scripts",typeof(FollowProbe).Assembly.Location]);
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "CosmicFields", Command = "dotnet", Arguments = args.ToArray(),
            StandardErrorLines = Console.Error.WriteLine
        }), cancellationToken: token);
        var tools = await client.ListToolsAsync(cancellationToken: token);
        McpChecks.Inventory(tools.Select(tool => tool.Name), scripts: trusted, copies: true, observations: trusted, ui: trusted);
        async Task<CallToolResult> Send(string name, Dictionary<string,object?>? values = null) =>
            await client.CallToolAsync(name, values, cancellationToken: token);
        async Task<JsonElement> Call(string name, Dictionary<string,object?>? values = null)
        {
            var result = await Send(name,values);
            if (result.IsError == true || result.StructuredContent == null)
                throw new Exception(name + " failed. " + string.Join(" ",result.Content.OfType<TextContentBlock>().Select(t => t.Text)));
            return result.StructuredContent.Value;
        }
        async Task<JsonElement> Inspect(string id) =>
            await Call("scene_script_fields", new() { ["id"] = id, ["script"] = "2101" });
        var initial = await Inspect("1");
        Check(initial.GetProperty("registered").GetBoolean() == trusted &&
              initial.GetProperty("schema").GetArrayLength() == (trusted ? 6 : 0) &&
              initial.GetProperty("values")[5].GetProperty("text").GetString() == Values()[5].Text,
              "Agent inspector lost schema or text");
        static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
        string revision = Stamp(initial.GetProperty("state"));
        var review=await Call("scene_review_scripts",new(){["revision"]=revision});
        Check(Stamp(review.GetProperty("state"))==revision && review.GetProperty("current").GetUInt64()==(trusted ? 0ul : 1ul),
            "Script review changed state or skipped an unloaded ID");
        if (!trusted)
        {
            Check(review.GetProperty("issues")[0].GetProperty("script").GetString()=="2101","Wrong missing script ID");
            var failure=await Send("play_begin",new(){["revision"]=revision});
            Check(failure.IsError==true && Stamp(await Call("scene_status"))==revision,"Invalid play changed scene state");
            return;
        }
        Task<CallToolResult> Set(object[] values) => Send("scene_set_script_fields", new() {
            ["id"] = "1", ["script"] = "2101", ["revision"] = revision, ["values"] = values });
        foreach (object bad in new object[] {
            new { field = 1, number = 5 }, new { field = 1, boolean = true, number = 2 },
            new { field = 1, number = 2, typo = 3 }, new { field = 2, vector = new[] { 1,2 } },
            new { field = 3, targetIndex = 0 }, new { field = 3, target = "02" },
            new { field = 3, target = "999" }, new { field = 1, number = 2, script = "2001" }
        }) Check((await Set([bad])).IsError == true, "Untrusted parameter accepted");
        Check(Stamp(await Call("scene_status")) == revision,"Rejected inspector mutation advanced revision");
        var race = await Task.WhenAll(Set([new {field=1, number=2}]), Set([new {field=1, number=3}]));
        Check(race.Count(r => r.IsError == true) == 1, "Competing inspector edits both succeeded");
        revision = Stamp(race.Single(r => r.IsError != true).StructuredContent!.Value);
        Check((await Inspect("1")).GetProperty("values").GetArrayLength() == 1, "Old settings leaked across edit");
        revision = Stamp(await Call("scene_undo",new() { ["revision"] = revision }));
        var group = await Call("scene_create_batch",new() { ["revision"] = revision, ["objects"] = new object[] {
            new {name="Follower", scripts = new[]{"2101"}, fields = new object[] {
                new {script="2101",field=1,number=2.5}, new {script="2101",field=3,targetIndex=1},
                new {script="2101",field=6,text="Guide Ω"}, new {script="2101",field=4,boolean=true}
            }},
            new {name="Anchor",parentIndex=0,local=new float[]{1,0,0,0,0,1,0,0,0,0,1,0,2,0,0,1}}
        }});
        var ids = group.GetProperty("ids");
        var owner = ids[0].GetString()!;
        var anchor = ids[1].GetString()!;
        revision = Stamp(group.GetProperty("state"));
        Check((await Inspect(owner)).GetProperty("values")[1].GetProperty("target").GetString() == anchor,
              "Agent draft target was not remapped");
        var play = await Call("play_begin",new() { ["revision"] = revision });
        var step = await Call("play_step",new() { ["revision"] = Stamp(play), ["ticks"] = 1 });
        var page = await Call("scene_get",new() { ["id"] = owner });
        Check(page.GetProperty("objects")[0].GetProperty("local")[12].GetSingle() == 5,
              "Agent settings did not reach gameplay");
        var stop = await Call("play_end",new() { ["revision"] = Stamp(step) });
        var save = await Call("scene_save_copy",new() { ["revision"] = Stamp(stop) });
        using var reopened = new Project(Path.Combine(root,save.GetProperty("file").GetString()!),typeof(FollowProbe).Assembly);
        Check(reopened.GetScriptFields(1,2101).SequenceEqual(Values()) &&
              reopened.GetScriptFields(3,2101)[3].Text == "Guide Ω","MCP field save and reopen");

        const string tool = "scene_set_script_fields_batch";
        const int count = 1024;
        var marker = new { name = "Marker", scripts = new[] { "2102" },
                           local = new float[] { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,2,1 } };
        var create = await Call("scene_create_batch", new() {
            ["revision"] = Stamp(stop), ["objects"] = Enumerable.Repeat(marker,count).ToArray() });
        var markers = create.GetProperty("ids").EnumerateArray().Select(e => e.GetString()!).ToArray();
        revision = Stamp(create.GetProperty("state"));
        Task<CallToolResult> EditBatch(object[] changes) =>
            Send(tool, new() { ["revision"] = revision, ["changes"] = changes });
        object Change(int i, string target) => new { id = markers[i], script = "2102", values = new object[] {
            new {field=1, number=.25}, new {field=3, target} } };
        var edits = Enumerable.Range(0,count).Select(i => Change(i,markers[(i+1) % count])).ToArray();
        var tail = edits[^1];
        edits[^1] = Change(count-1, "99999");
        Check((await EditBatch(edits)).IsError == true, "Missing target accepted at end of batch");
        edits[^1] = edits[0];
        Check((await EditBatch(edits)).IsError == true && (await EditBatch([])).IsError == true &&
              (await EditBatch([.. edits,tail])).IsError == true && Stamp(await Call("scene_status")) == revision,
              "Invalid batch made a partial change");
        edits[^1] = tail;
        var started = System.Diagnostics.Stopwatch.GetTimestamp();
        var concurrent = await Task.WhenAll(EditBatch(edits),EditBatch(edits));
        double duration = System.Diagnostics.Stopwatch.GetElapsedTime(started).TotalMilliseconds;
        Check(concurrent.Count(r => r.IsError == true) == 1, "Field batch lost a revision conflict");
        revision = Stamp(concurrent.Single(r => r.IsError != true).StructuredContent!.Value);
        async Task<JsonElement> FieldsAt(int index) => (await Call("scene_script_fields",
            new() { ["id"] = markers[index], ["script"] = "2102" })).GetProperty("values");
        Check((await FieldsAt(0))[1].GetProperty("target").GetString() == markers[1] &&
              (await FieldsAt(count-1))[1].GetProperty("target").GetString() == markers[0],
              "Circular batch references lost");
        revision = Stamp(await Call("scene_undo",new() { ["revision"] = revision }));
        Check((await FieldsAt(0)).GetArrayLength() == 0 && (await FieldsAt(count-1)).GetArrayLength() == 0,
              "One undo failed to restore all script initializers");
        revision = Stamp(await Call("scene_redo",new() { ["revision"] = revision }));
        const string patch = "scene_patch_script_fields";
        Task<CallToolResult> Patch(object[] changes) =>
            Send(patch, new() { ["revision"] = revision, ["changes"] = changes });
        var patches = markers.Select(id => (object)new
            { id, script = "2102", values = new[] { new { field = 1, number = .75 } } }).ToArray();
        var lastPatch = patches[^1];
        foreach (object bad in new object[] {
            patches[0], new { id = markers[^1], script="2102", reset = new[] { 4 } },
            new { id = markers[^1], script="2102", values = new[] { new {field=3,target="99999"} } },
            new { id = markers[^1], script="2102", values = new[] { new {field=1,number=1} }, reset = new[] {1} }
        })
        {
            patches[^1] = bad;
            Check((await Patch(patches)).IsError == true, "Invalid final component in patch");
        }
        patches[^1] = lastPatch;
        Check((await Patch([])).IsError == true &&
              (await Patch([.. patches, lastPatch])).IsError == true &&
              (await Patch([new { id=markers[0], script="2102", reset=new[] { 1 }, typo=42 }])).IsError == true &&
              (await Patch([new { id=markers[0], script="2102" }])).IsError == true &&
              Stamp(await Call("scene_status")) == revision &&
              (await FieldsAt(0))[0].GetProperty("number").GetSingle()==.25f, "Partial patch committed");
        var before = revision;
        var winners = await Task.WhenAll(Patch(patches),Patch(patches));
        Check(winners.Count(r => r.IsError == true) == 1, "Patch lost a revision conflict");
        revision = Stamp(winners.Single(r => r.IsError != true).StructuredContent!.Value);
        Check(revision != before && (await FieldsAt(0))[0].GetProperty("number").GetSingle()==.75f &&
              (await FieldsAt(count-1))[1].GetProperty("target").GetString()==markers[0],
              "Patch changed a link");
        var repeated = await Patch(patches);
        Check(repeated.IsError != true && Stamp(repeated.StructuredContent!.Value) == revision,
              "Identical patch changed its revision");
        var multiple = await Patch([
            new { id=markers[0], script="2102", reset=new[] {1} },
            new { id=owner, script="2101", values=new[] {new {field=6,text="Å = Ω"}}, reset=new[] {4} }]);
        Check(multiple.IsError != true, "Mixed assignment and reset failed");
        revision = Stamp(multiple.StructuredContent!.Value);
        var mixed = (await Inspect(owner)).GetProperty("values");
        Check((await FieldsAt(0)).GetArrayLength()==1 && mixed.GetArrayLength()==3 &&
              mixed[1].GetProperty("target").GetString()==anchor && mixed[2].GetProperty("text").GetString()=="Å = Ω",
              "Mixed patch lost unrelated settings");
        revision = Stamp(await Call("scene_undo",new() { ["revision"] = revision }));
        Check((await FieldsAt(0))[0].GetProperty("number").GetSingle()==.75f &&
              (await Inspect(owner)).GetProperty("values")[3].GetProperty("text").GetString()=="Guide Ω",
              "Patch undo failed");
        revision = Stamp(await Call("scene_undo",new() { ["revision"] = revision }));
        Check((await FieldsAt(count-1))[0].GetProperty("number").GetSingle()==.25f,
              "One undo failed to restore the complete patch");
        revision = Stamp(await Call("scene_redo",new() { ["revision"] = revision }));
        play = await Call("play_begin",new() { ["revision"] = revision });
        step = await Call("play_step",new() { ["revision"] = Stamp(play), ["ticks"] = 1 });
        for (int offset = 0; offset < count; offset += 128)
        {
            var chunk = await Call("scene_list",new() { ["offset"] = offset+4, ["limit"] = 128 });
            Check(chunk.GetProperty("objects").GetArrayLength() == 128 &&
                  chunk.GetProperty("objects").EnumerateArray().All(
                      obj => obj.GetProperty("world")[12].GetSingle() == -190.5f),
                  "Batch edit failed to reach every scripted object");
        }
        await Call("play_end",new() { ["revision"] = Stamp(step) });
        Console.WriteLine($"MCP applied 1024 linked scripts, rejected a concurrent request in {duration:F2} ms total, verified undo, redo and every pose");
        Console.WriteLine("MCP patched all 1024 linked scripts, preserved their links, reset fields and verified every pose");
        Console.WriteLine("MCP schema, typed creation, link resolution, optimistic edits, replay and save-copy passed");
    }

    internal static async Task Run(string directory, string host)
    {
        var root = Directory.CreateDirectory(Path.Combine(directory,"Fields-" + Guid.NewGuid().ToString("N"))).FullName;
        var empty = Path.Combine(root,"Blank.scene.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        FieldSchemaChecks.Run(empty);
        ScriptWriteChecks.Run(empty);
        await ObservationChecks.Run(empty,root,host);
        await VisibilityChecks.Run(empty,root,host);
        await DiagnosticChecks.Run(empty,root,host);
        ActionChecks.Run(empty, root);
        await ReplayChecks.Run(empty, root, host);
        ProfileChecks.Run(empty);
        Patches(empty);
        string file = Local(empty,root);
        await InspectorChecks.Run(file,root,host);
        await Agent(file,root,host,false);
        await Agent(file,root,host,true);
    }
}

