using Cosmic.Tools.Packages;
using Cosmic.Studio;
using System.Reflection;
using System.Text;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using Permission=Cosmic.Tools.Packages.Permission;
using Source=Cosmic.Tools.Packages.Source;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task<int> PackageStudio(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new package workspace.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=NewMeridian(repo,output);
        var registry=At("Registry");
        var folder=At("Evidence");
        string profile=At("Profile");
        string tool=At("Chart");
        PackageCatalog.Create(tool,"org.team.chart","Chart and notes",false);
        PackageCatalog.Create(At("Scale"),"org.team.scale","Runtime scale",true);
        PackageCatalog.Create(At("Notes"),"org.dev.notes","Private notes",false);
        var user=new PackageStore(game,profile,PackageScope.User);
        var install=await user.Add(new("org.dev.notes","*",new(SourceKind.Folder,At("Notes"))));
        user.Apply(install,install.Token);
        user.Authorize(user.ReviewExecution("org.dev.notes"),Permission.Editor);
        PackageCatalog.Generate(registry,[tool,At("Scale")],default);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        var cancel=limit.Token;
        var launch=new StdioClientTransport(new()
        {
            Name="Package Studio",Command="dotnet",Arguments=[Assembly.GetExecutingAssembly().Location,
                "--package-host",output,"--project",game,"--trust-project","--raster","--cache",
                Path.Combine(repo,"out","Phase3","Cache"),"--check",folder,"--stdio","--profile",profile,
                "--allow-package-changes","--package-registry",registry,"--no-user-packages"],
            StandardErrorLines=Console.Error.WriteLine
        });
        await using var agent=await McpClient.CreateAsync(launch,cancellationToken:cancel);
        var events=new List<object>();
        async Task<JsonElement> Call(string name,Dictionary<string,object?>? args=null,bool reject=false)
        {
            var reply=await agent.CallToolAsync(name,args,cancellationToken:cancel);
            string text=string.Join(" ",reply.Content.OfType<TextContentBlock>().Select(t=>t.Text));
            Require((reply.IsError==true)==reject,name+" "+text);
            events.Add(new{name,args,error=reply.IsError==true,data=reply.StructuredContent});
            return reply.StructuredContent ?? default;
        }
        await Until(()=>File.Exists(At("Review.ready")) || File.Exists(At("Failure.txt")),"Package UI did not prepare.");
        if (File.Exists(At("Failure.txt"))) throw new InvalidOperationException(File.ReadAllText(At("Failure.txt")));
        var inventory=await Call("studio_packages");
        Require(!inventory.GetProperty("executionAllowed").GetBoolean() &&
            inventory.GetProperty("packages").GetArrayLength()==1,"Execution or personal tools leaked.");
        var preview=await Call("studio_package_preview",new(){["operation"]="add",["id"]="org.team.chart",["range"]="0.x"});
        var token=preview.GetProperty("token").GetString();
        await Call("studio_package_apply",new(){["token"]="stale"},true);
        var result=await Call("studio_package_apply",new(){["token"]=token});
        Require(result.GetProperty("packages").GetArrayLength()==2,"Agent package install failed.");
        var report=await Call("studio_storage");
        var footprint=report.GetProperty("packages");
        Require(footprint.GetProperty("complete").GetBoolean() && footprint.GetProperty("lockedEntries").GetInt32()==2 &&
            footprint.GetProperty("lockedBytes").GetInt64()>0 && !footprint.GetRawText().Contains("org.team"),
            "Shared package usage was missing or exposed private identities.");
        await Call("studio_package_apply",new(){["token"]=token},true);
        var list=await agent.ListToolsAsync(cancellationToken:cancel);
        Require(!list.Any(t=>t.Name is "studio_package_trust" or "studio_package_activate"),"An agent can grant execution.");
        File.WriteAllText(At("Mcp.json"),JsonSerializer.Serialize(events,Json));
        await Until(()=>File.Exists(At("Passed.json")) || File.Exists(At("Failure.txt")),"Package export.",100);
        if (File.Exists(At("Failure.txt"))) throw new InvalidOperationException(File.ReadAllText(At("Failure.txt")));
        Console.WriteLine("Passed Package Manager, CLI-compatible lock, MCP permission and export checks.");
        return 0;
    }

    private static async Task WithPackages(StudioWindow host,string output)
    {
        string At(string name)=>Path.Combine(output,name);
        try
        {
            var s=host.Session;
            var manager=host.Packages;
            var pane=host.PackagePane;
            var store=manager.Store(PackageScope.Project);
            var project=s.Game!;
            var cancel=s.Token;
            Require(!host.Extensions.Tools.Any(),"User tools ran while disabled.");
            host.Invoke("show.packages");
            await Until(()=>!pane.Working && pane.Status.Contains("installed"),"Package Manager never opened.");
            pane.SourceKindBox.SelectedItem=SourceKind.Registry;
            pane.Location.Text=At("Registry");
            pane.Id.Text="org.team.scale";
            pane.Range.Text="0.x";
            Button Action(string caption)=>pane.Root.GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string==caption);
            void Click(string caption)=>Action(caption).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Click("Add");
            await Until(()=>!pane.Working,"Cannot preview package.");
            Require(pane.Status=="Awaiting review" && !store.Exists,"No preview. "+pane.Status);
            await Flush();
            StudioWindow.Capture(host.Shell,At("Review.png"));
            Click("Apply reviewed changes");
            await Until(()=>!pane.Working,"Install did not finish.");
            Require(store.Read().Resolved.Packages.Length==1,"Missing lock. "+pane.Status);
            var review=store.ReviewExecution("org.team.scale");
            try {project.Capture();throw new Exception("Unapproved runtime compiled.");}
            catch (InvalidOperationException e) when (e.Message.Contains("Review runtime")) {}
            await manager.Decide(PackageScope.Project,review,Permission.Runtime,cancel);
            var file=Path.Combine(project.Scripts,"Meridian.cs");
            File.WriteAllText(file,File.ReadAllText(file).Replace("Height = .52f","Height = Tools_org_team_scale.Range.Fraction(52,100)"));
            await s.Compile();
            Require(project.Last?.Succeeded==true,"Runtime package build. "+s.CompilerOutput);
            File.WriteAllText(At("Review.ready"),"OK");
            await Until(()=>File.Exists(At("Mcp.json")),"Package MCP did not finish.");
            host.Invoke("storage");
            await Until(()=>host.Storage.PackageUsage!=null,"Storage manager did not scan locked packages");
            Require(host.Storage.PackageUsage is {Complete:true,LockedEntries:2,MissingEntries:0,LockedBytes:>0},
                "Storage manager did not report current pins.");
            await Flush();
            StudioWindow.Capture(host.Shell,At("Storage.png"));
            host.Invoke("show.packages");
            var tool=store.ReviewExecution("org.team.chart");
            Require(!host.Extensions.Tools.Any(),"Agent activated unapproved code.");
            await manager.Decide(PackageScope.Project,tool,Permission.Editor,cancel);
            Require(host.Extensions.Tools.Single().Id=="org.team.chart.selection","Tool activation "+host.Extensions.Diagnostics);
            await pane.Refresh(cancel);
            pane.Installed.SelectedIndex=0;
            await Flush();
            StudioWindow.Capture(host.Shell,At("Installed.png"));
            var engine=manager.Store(PackageScope.Engine);
            var bundled=await manager.Preview(PackageScope.Engine,new("add","com.cosmic.selection","*",new(SourceKind.Kit)),false,cancel);
            await manager.Apply(bundled.Token,cancel);
            await manager.Decide(PackageScope.Engine,engine.ReviewExecution("com.cosmic.selection"),Permission.Editor,cancel);
            Require(host.Extensions.Tools.Count()==2,"Kit catalog "+host.Extensions.Diagnostics);
            var path=At("Standalone");
            var exported=await project.Export(s.Tools,s.Tools.Status().Revision,null,path,cancel);
            var files=Directory.EnumerateFiles(path,"*",SearchOption.AllDirectories)
                .Select(p=>Path.GetRelativePath(path,p)).ToArray();
            Require(File.Exists(Path.Combine(path,"Play.exe")) && files.All(p=>!p.Contains("Avalonia") &&
                !p.Contains("Editor") && !p.Contains("Studio") && !p.Contains("selection") && !p.Contains("notes") &&
                !p.Contains("chart") && !p.EndsWith(".cs")),"Editor dependencies in export.");
            await manager.Decide(PackageScope.Project,tool,Permission.None,cancel);
            Require(host.Extensions.Tools.Single().Id=="cosmic.selection.coordinates","Revoked tool still registered.");
            File.WriteAllText(At("Passed.json"),JsonSerializer.Serialize(new{review,tool,exported,files},Json));
        }
        catch (Exception e)
        {
            File.WriteAllText(At("Failure.txt"),e.ToString());
            throw;
        }
    }
}
