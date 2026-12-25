using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;
using Source=Cosmic.Tools.Packages.Source;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int DecoderBrowser(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh decoder workspace.");
        Directory.CreateDirectory(output);
        var game=NewMeridian(repo,output);
        string At(string name)=>Path.Combine(output,name);
        var file=At("Plate.STL");
        File.WriteAllBytes(file,AsciiTriangle());
        return Program.Launch(["--project",game,"--trust-project","--raster","--profile",At("Profile"),
            "--cache",At("Cache"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            var manager=host.Packages;
            const string id="com.cosmic.stl";
            const PackageScope scope=PackageScope.Project;
            var token=s.Token;
            var store=manager.Store(scope);
            var plan=await manager.Preview(scope,new("add",id,"1.x",new Source(SourceKind.Kit)),false,token);
            await manager.Apply(plan.Token,token);
            Require(manager.ModelWorkers.Count==0,"A decoder was activated before review.");
            var review=store.ReviewExecution(id,token);
            await manager.Decide(scope,review,Permission.Worker,token);
            var worker=manager.ModelWorkers.Single();
            var pane=host.ProjectPane;
            var operations=pane.Operations;
            var original=s.Project.Library;
            var settings=new Dictionary<string,string>();
            using (var pending=await operations.Decode(worker,file,settings,token))
            {
                try
                {
                    await operations.Import(new(pending.Model),"Plate",_=>
                    {
                        store.Revoke(id);
                        return Task.FromResult(true);
                    },token,pending);
                    throw new Exception("Grant revoked during review still allowed publication.");
                }
                catch (InvalidOperationException e) when (e.Message.Contains("approved")) {}
            }
            Require(s.Project.Library.Digest==original.Digest && !Directory.Exists(Path.Combine(game,"ProjectSettings","Importers")),
                "Revocation left a model or history.");
            await manager.Decide(scope,review,Permission.Worker,token);
            async Task Act(Task task,string title,string action,string? scale=null)
            {
                Window? dialog=null;
                await Until(()=>task.IsCompleted || (dialog=host.OwnedWindows.SingleOrDefault(x=>x.Title==title))!=null,
                    "Missing "+title,120);
                if (dialog==null) {await task;throw new Exception("No dialog for "+title);}
                await Flush();
                if (scale!=null)
                {
                    var box=dialog.GetVisualDescendants().OfType<TextBox>().Single(x=>x.Text=="0.001");
                    box.Text=scale;
                }
                StudioWindow.Capture((Control)dialog.Content!,At(title+".png"));
                PressButton(dialog.GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string==action));
            }
            var import=pane.Import(file);
            await Act(import,"Import model","Review import");
            await Act(import,"Review imported resources","Import");
            await import;
            var model=s.Project.ModelAt(original.Models);
            var source=s.Project.SourceAt(model.File);
            var (history,input)=DecoderRecipe.Read(s.Game!,source);
            Require(s.Project.Library.Models==original.Models+1 && history.Package==id &&
                history.Options["scale"]=="0.001" && File.ReadAllBytes(input).SequenceEqual(File.ReadAllBytes(file)),
                "Missing decoder settings or original input.");
            var item=pane.Matches.Single(x=>x.Model?.Id==model.Id);
            var update=pane.ReimportDecoded(item,false);
            await Act(update,"Reimport model","Review conversion","0.002");
            await Act(update,"Review model replacement","Reimport");
            await update;
            var next=s.Project.ModelAt(original.Models);
            var nextSource=s.Project.SourceAt(next.File);
            var (changed,second)=DecoderRecipe.Read(s.Game!,nextSource);
            Require(s.Project.Library.Models==original.Models+1 && next.Id==model.Id && nextSource.Digest!=source.Digest &&
                changed.Options["scale"]=="0.002" && changed.ModelHash!=history.ModelHash && second!=input &&
                File.ReadAllBytes(input).SequenceEqual(File.ReadAllBytes(second)) && !Directory.EnumerateDirectories(
                    s.Game!.Cache,"Decoder-*").Any(),"Reimport changed identity, lost settings or left staging files.");
            await DropFiles(host,pane.Root,new(10,10),DragDropEffects.Copy,file);
            await Until(()=>!pane.Importing,"Direct decoder drop required another review.",120);
            Require(s.Project.Library.Models==original.Models+2,"Direct decoder drop failed.");
            var dropped=s.Project.ModelAt(original.Models+1);
            var (defaults,copy)=DecoderRecipe.Read(s.Game!,s.Project.SourceAt(dropped.File));
            Require(dropped.Name=="Plate" && defaults.Options["scale"]=="0.001" &&
                File.ReadAllBytes(copy).SequenceEqual(File.ReadAllBytes(file)),"Decoder drop lost defaults or original bytes.");
            await manager.Decide(scope,review,Permission.None,token);
            Require(manager.ModelWorkers.Count==0,"Revoked worker stayed registered.");
            await DropFiles(host,pane.Root,new(10,10),DragDropEffects.None,file);
            await operations.Reload(token);
            Require(s.Project.ModelAt(original.Models).Id==model.Id,"A published GLB required its package to load.");
            File.WriteAllText(At("DecoderBrowser.json"),JsonSerializer.Serialize(new{history,changed,model.Id},Json));
        });
    }
}
