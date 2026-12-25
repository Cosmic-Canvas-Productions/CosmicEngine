using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text;
using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;
using Source=Cosmic.Tools.Packages.Source;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int EditorAuthoring(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh editor authoring workspace.");
        Directory.CreateDirectory(output);
        var game=NewMeridian(repo,output);
        string At(string name)=>Path.Combine(output,name);
        var scene=Path.Combine(game,"Assets","Game.scene.json");
        var document=JsonNode.Parse(File.ReadAllText(scene))!;
        var objects=document["objects"]!.AsArray();
        var ids=Enumerable.Range(100,256).Select(i=>(ulong)i).ToArray();
        foreach (var id in ids)
            objects.Add(new JsonObject {["id"]=id.ToString(),["parent"]="0",["name"]="Beacon "+id,
                ["local"]=objects[0]!["local"]!.DeepClone()});
        document["lastId"]=ids[^1].ToString();
        File.WriteAllText(scene,document.ToJsonString());
        return Program.Launch(["--project",game,"--trust-project","--raster","--profile",At("Profile"),
            "--trust-editor-code","--cache",At("Cache"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            await host.Scripts.Create("SceneSummary",true);
            Require(await host.Extensions.Reload(),"Failed to compile New Tool. "+host.Extensions.Diagnostics);
            const string panel="extension.local.scenesummary";
            s.SelectMany(ids.Take(254));
            host.Invoke(panel);
            Control Content()=>host.Dock.Panels.Single(p=>p.Id==panel).Content;
            string?[] Labels()=>Content().GetVisualDescendants().OfType<TextBlock>().Select(t=>t.Text).ToArray();
            async Task Page(string button)
            {
                Content().GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string==button)
                    .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                await Flush();
            }
            await Flush();
            Require(Labels().Contains("Selected objects   254") && Labels().Contains("Page 1 of 4"),"Initial page.");
            s.SelectMany(ids.Take(255));
            await Flush();
            Require(Labels().Contains("Selected objects   255") && Labels().Length<100,"Selection did not refresh or page.");
            for (int i=0;i<3;i++) await Page("Next page");
            Require(Labels().Contains("354   Beacon 354") && !Labels().Contains("355   Beacon 355"),"Last page.");
            s.Edit((t,r)=>t.Rename(r,"354","Renamed"));
            await Flush();
            Require(Labels().Contains("354   Renamed"),"A changed name stayed stale.");
            host.Invoke("undo");
            await Flush();
            Require(Labels().Contains("354   Beacon 354"),"Undo did not update a selection tool.");
            await Page("Previous page");
            Require(Labels().Contains("Page 3 of 4"),"Back paging.");
            s.Select(100);
            await Flush();
            Require(Labels().Contains("100   Beacon 100") && !Labels().Contains("Page 3 of 4"),"Page outside new selection.");
            s.Select(0);
            await Flush();
            Require(Labels().Contains("Selected objects   0"),"Cleared selection stayed stale.");
            File.WriteAllText(At("NewTool.json"),JsonSerializer.Serialize(new{selections=new[]{254,255,1,0},pages=4,undo=true},Json));
            await EditorReferences(host,output);
        });
    }

    private static async Task EditorReferences(StudioWindow host,string output)
    {
        const string helper="org.example.shared",alpha="org.example.first",beta="org.example.second";
        const PackageScope scope=PackageScope.Project;
        var manager=host.Packages;
        var store=manager.Store(scope);
        var service=host.Extensions;
        var s=host.Session;
        var token=s.Token;
        string Create(string id,string version)
        {
            string source=id==helper ? $$"""
                namespace SharedApi;
                public static class Counter {
                    private static int calls;
                    public static string Next() => "{{version}}/" + (++calls);
                }
                """ : $$"""
                using Cosmic.Editor.UI;
                [Tool("{{id}}.count","Shared counter {{id}}")]
                public sealed class ReportCount : IEditorCommand {
                    public void Execute(IEditorContext context) => context.Report(SharedApi.Counter.Next());
                }
                """;
            var spec=new Descriptor(1,id,version,id,"MIT",id==helper ? new() : new(){{helper,"1.x"}});
            var path=Path.Combine(output,id+"-"+version);
            PackageTree.Create(spec,new Dictionary<string,byte[]>{{"Editor/Main.cs",Encoding.UTF8.GetBytes(source)}}).Materialize(path);
            return path;
        }
        var registry=Path.Combine(output,"EditorRegistry");
        PackageCatalog.Generate(registry,[Create(helper,"1.0.0"),Create(helper,"1.1.0"),
            Create(alpha,"1.4.0"),Create(beta,"2.3.0")],token);
        var source=new Source(SourceKind.Registry,registry);
        async Task Change(PackageRequest request)
        {
            var plan=await manager.Preview(scope,request,false,token);
            await manager.Apply(plan.Token,token);
        }
        Task Decide(string id,Permission grant=Permission.Editor)=>manager.Decide(scope,store.ReviewExecution(id,token),grant,token);
        bool Active(string id)=>host.Commands.ContainsKey("extension."+id+".count");
        var calls=new List<string>();
        void Check(string id,string expected)
        {
            string? answer=null;
            void Read(string text,bool failed) {if (!failed) answer=text;}
            s.Feedback+=Read;
            try {host.Invoke("extension."+id+".count");}
            finally {s.Feedback-=Read;}
            Require(answer==expected,id+" expected "+expected+" received "+answer+" "+service.Diagnostics);
            calls.Add(answer!);
        }
        await Change(new("add",helper,"1.0.0",source));
        await Change(new("add",alpha,"1.x",source));
        await Change(new("add",beta,"2.x",source));
        await Decide(alpha);
        await Decide(beta);
        Require(!Active(alpha) && !Active(beta) &&
            (await manager.Inspect(scope,token)).Single(x=>x.Id==beta).Warning?.Contains(helper)==true,
            "An unapproved helper was available to consumers or was silently skipped.");
        await Decide(helper);
        Require(Active(alpha) && Active(beta),"Missing consumers "+service.Diagnostics);
        Check(alpha,"1.0.0/1");
        Check(beta,"1.0.0/2");
        Require(await service.Reload(true),"Reload failed "+service.Diagnostics);
        Check(beta,"1.0.0/1");
        await Change(new("remove",alpha));
        Require(!Active(alpha) && Active(beta),"Independent consumer removal.");
        Check(beta,"1.0.0/2");
        await Decide(helper,Permission.None);
        Require(!Active(beta) && host.Commands.ContainsKey("extension.local.scenesummary"),"Revocation leaked or removed unrelated tools.");
        await Decide(helper);
        Check(beta,"1.0.0/1");
        await Change(new("update",helper,"1.1.0"));
        Require(!Active(beta),"Helper changed without invalidating the consumer approval.");
        await Decide(helper);
        Require(!Active(beta),"A helper grant implicitly authorized a consumer.");
        await Decide(beta);
        Check(beta,"1.1.0/1");
        File.WriteAllText(Path.Combine(output,"EditorReferences.json"),JsonSerializer.Serialize(new{calls,service.Active},Json));
    }
}
