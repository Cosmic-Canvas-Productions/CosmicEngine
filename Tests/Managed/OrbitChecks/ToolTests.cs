using System.Diagnostics;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Run each startup in its own real desktop process. The first deliberately
    // terminates its test host while the constructor is on the stack.
    private static int EditorLifecycle(string repo,string output,string stage)
    {
        if (stage is not ("interrupt" or "repair" or "promote")) throw new ArgumentException("Expected interrupt, repair or promote.");
        string fixture=Path.Combine(output,"Fixture.txt");
        string game=Path.Combine(output,"Meridian");
        string source=Path.Combine(repo,"Templates","Editor","Composition.cs");
        string tool=Path.Combine(game,"Editor","Composition.cs");
        string evidence=Path.Combine(output,stage);
        if (stage=="interrupt")
        {
            if (Path.Exists(output)) throw new IOException("Use a new tools folder.");
            Directory.CreateDirectory(output);
            game=NewMeridian(repo,output);
            File.WriteAllText(fixture,game);
            File.Copy(Path.Combine(repo,"Templates","Editor","Advanced.cs"),Path.Combine(game,"Editor","Advanced.cs"));
            File.WriteAllText(tool,File.ReadAllText(source).Replace("public void Draw(",
                "public Alignment() { Environment.Exit(37); } public void Draw("));
        }
        else Require(File.ReadAllText(fixture)==game,"Wrong fixture.");
        return Program.Launch(["--project",game,"--trust-project","--raster","--profile",Path.Combine(output,"Profile"),
            "--trust-editor-code","--allow-avalonia","--cache",Path.Combine(output,"Cache"),"--check",evidence],async host=>
        {
            var service=host.Extensions;
            var session=host.Session;
            var play=host.Play.TranslatePoint(default,host);
            var marker=Path.Combine(session.Profile.Workspace,"StartingEditorTools.json");
            if (stage=="interrupt") throw new Exception("Test extension never ran. "+service.Diagnostics);
            if (stage=="repair")
            {
                Require(service.Safe && service.Publications==0 && File.Exists(marker) && session.ActiveCode==null,
                    "Unclean startup did not enter recovery mode.");
                File.Copy(source,tool,true);
                var dialog=service.Manage();
                if (Application.Current?.ApplicationLifetime is not IClassicDesktopStyleApplicationLifetime desktop)
                    throw new InvalidOperationException("A desktop is required.");
                await Until(()=>desktop.Windows.Any(x=>x.Title=="Safe mode"),"Missing repair dialog.");
                await Flush();
                var box=desktop.Windows.Single(x=>x.Title=="Safe mode");
                box.GetVisualDescendants().OfType<Button>().Single(x=>x.Content as string=="Clear warning")
                    .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                await dialog;
                Require(service.Safe && !File.Exists(marker) && !service.Tools.Any() &&
                    host.Play.TranslatePoint(default,host)==play,"Warning or Play moved.");
                File.WriteAllText(Path.Combine(evidence,"Repair.json"),JsonSerializer.Serialize(new{service.Safe,service.Publications,
                    cleared=!File.Exists(marker),session.ActiveCode},Json));
                return;
            }
            Require(!service.Safe && service.Tools.Count()==4,"Restart failed. "+service.Diagnostics);
            session.Select(13);
            const string id="org.workshop.composition";
            const string window="extension.workshop.align";
            const string advanced="extension.workshop.readout";
            var token=session.Token;
            var manager=host.Packages;
            const PackageScope scope=PackageScope.Project;
            var store=manager.Store(scope);
            host.Invoke(advanced);
            host.Invoke(window);
            await Flush();
            TextBox Note()=>host.Dock.Panels.Single(p=>p.Id==window).Content.GetVisualDescendants().OfType<TextBox>().Single();
            void Type()=>Note().Text="Preserve me";
            Type();
            var prop=new Property(PropertyKind.Script,Script:4109,Field:1);
            TextBox Draft()=>(TextBox)host.Inspector.Fields[prop];
            Draft().Text=".43";
            var tree=await Task.Run(()=>EditorCompiler.Promote(game,id,"Workshop",true,output,token));
            Require(tree.Paths.Count()==3 && tree.FileBytes("Editor/Composition.cs").SequenceEqual(File.ReadAllBytes(source)),
                "Source changed during promotion.");
            await service.SetPermissions(false,false);
            var preview=await manager.Preview(scope,new("add",id,"*",new(SourceKind.Folder,Path.Combine(output,id))),false,token);
            await manager.Apply(preview.Token,token);
            Require(!service.Tools.Any() && !host.Commands.ContainsKey(window),"Package activation before approval.");
            var review=store.ReviewExecution(id);
            Require(review.Capabilities==(Permission.Editor|Permission.Advanced),"Wrong access level.");
            try {await manager.Decide(scope,review,Permission.Editor,token);throw new Exception("Partial approval accepted.");}
            catch (InvalidOperationException e) when (e.Message.Contains("Unsupported")) {}
            await manager.Decide(scope,review,review.Capabilities,token);
            Require(service.Tools.Count()==4 && service.Tools.All(e=>e.Origin==scope+"/"+id),"Wrong package origin.");
            var samples=new List<double>();
            for (int i=0;i<12;i++)
            {
                long start=Stopwatch.GetTimestamp();
                Require(await service.Reload(true),"Reactivation "+service.Diagnostics);
                samples.Add(Stopwatch.GetElapsedTime(start).TotalMilliseconds);
                host.Invoke(advanced);
                host.Invoke(window);
                await Flush();
                Require(Note().Text=="Preserve me" && Draft().Text==".43" && host.Play.TranslatePoint(default,host)==play,
                    "Lost the draft or moved Play.");
            }
            StudioWindow.Capture(host.Shell,Path.Combine(evidence,"Promoted.png"));
            var broken=Path.Combine(game,"Editor","Invalid.cs");
            File.WriteAllText(broken,"uncompilable");
            await service.SetPermissions(true,true);
            Require(service.Diagnostics!=null && service.Tools.Count()==4,"Working version was lost.");
            await manager.Decide(scope,review,Permission.None,token);
            Require(service.Diagnostics!=null && !service.Tools.Any() && !host.Commands.ContainsKey(window),
                "A failed local build kept a revoked package active.");
            await service.SetPermissions(false,false);
            File.WriteAllText(broken,"// Fixed during review.");
            await Flush();
            for (int i=0;i<5;i++)
            {
                await Task.Run(()=>{GC.Collect();GC.WaitForPendingFinalizers();GC.Collect();});
                await Flush();
            }
            var retained=service.Retired.Select((item,index)=>(index,item.IsAlive)).Where(x=>x.IsAlive).Select(x=>x.index).ToArray();
            samples.Sort();
            File.WriteAllText(Path.Combine(evidence,"Tools.json"),JsonSerializer.Serialize(new{review,service.Publications,samples,
                median=samples[samples.Count/2],worst=samples[^1],retired=service.Retired.Count,retained},Json));
            Require(retained.Length==0,"Tool assemblies retained "+string.Join(",",retained));
        });
    }
}
