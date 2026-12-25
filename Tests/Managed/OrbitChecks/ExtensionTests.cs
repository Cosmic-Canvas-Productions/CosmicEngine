using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int Extensions(string repo,string output,string mode)
    {
        if (Path.Exists(output)) throw new IOException("Use a new check directory.");
        Directory.CreateDirectory(output);
        var game=NewMeridian(repo,output);
        var folder=Path.Combine(output,"Evidence");
        string path=Path.Combine(game,"Editor","Composition.cs");
        File.Copy(Path.Combine(repo,"Templates","Editor","Composition.cs"),path);
        if (mode!="standard") File.Copy(Path.Combine(repo,"Templates","Editor","Advanced.cs"),Path.Combine(game,"Editor","Advanced.cs"));
        var args=new List<string>{"--project",game,"--trust-project","--raster","--cache",
            Path.Combine(repo,"out","Phase3","Cache"),"--check",folder};
        if (mode!="unknown") args.Add("--trust-editor-code");
        if (mode!="standard" && mode!="limited") args.Add("--allow-avalonia");
        if (mode=="safe") args.Add("--safe-mode");
        if (mode is "safe" or "unknown")
        {
            var trap=File.ReadAllText(path).Replace("public void Draw(", "public Alignment() => System.IO.File.WriteAllText(@\""+
                Path.Combine(output,"Executed")+"\",\"unexpected\");\n    public void Draw(");
            File.WriteAllText(path,trap);
        }
        return Program.Launch(args.ToArray(),async w=>
        {
            var service=w.Extensions;
            var s=w.Session;
            var inspector=w.Inspector;
            var failures=new List<string>();
            s.Feedback+=(m,failed)=>{if (failed) failures.Add(m);};
            var start=Stopwatch.GetTimestamp();
            if (mode is "safe" or "unknown" or "limited")
            {
                Require(service.Publications==0 && !service.Tools.Any() && !File.Exists(Path.Combine(output,"Executed")),
                    "An unapproved extension ran.");
                Require(mode!="limited" || service.Diagnostics?.Contains("Avalonia")==true,"Expected compiler diagnostics.");
                Require(service.Safe==(mode=="safe"),"Safe mode not active.");
                File.WriteAllText(Path.Combine(folder,"Inactive.json"),JsonSerializer.Serialize(new{mode,service.Safe,
                    service.Trusted,service.Publications,service.Diagnostics},Json));
                return;
            }
            Require(service.Publications==1 && service.Tools.Count()==(mode=="standard" ? 3 : 4),
                "Discovery "+service.Diagnostics);
            string panel="extension.workshop.align";
            Require(w.Dock.Find(panel)==null,"Tool stole a tab.");
            var controls=w.Play.TranslatePoint(default,w);
            string initial=service.Active;
            s.Select(13);
            await Flush();
            Require(inspector.Root.GetVisualDescendants().OfType<TextBlock>().Any(x=>x.Text=="Lift height"),"Inspector not active.");
            var prop=new Property(PropertyKind.Script,Script:4109,Field:1);
            TextBox Draft()=>(TextBox)inspector.Fields[prop];
            Draft().Text=".87";
            w.Invoke(panel);
            await Flush();
            Control Content()=>w.Dock.Panels.Single(p=>p.Id==panel).Content;
            var text=Content().GetVisualDescendants().OfType<TextBox>().Single();
            text.Text="Staged note";
            var y=s.Project.Find(13).Local.M42;
            Content().GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string=="Raise by 0.25 m")
                .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Require(s.Project.Find(13).Local.M42==y+.25f,"Shared command did not apply.");
            w.Invoke("undo");
            Require(s.Project.Find(13).Local.M42==y && Draft().Text==".87","Undo disturbed pending values.");
            StudioWindow.Capture(w.Shell,Path.Combine(folder,"Local.png"));
            Button Tool(string name)=>Content().GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string==name);
            s.Select(1);
            s.Select(13,true);
            var context=new EditorContext(s,s.Token){Published=true};
            var group=context.Capture();
            Require(group.Objects.Count==2 && group.Objects.All(t=>t.Local==s.Project.Find(t.Id).Local &&
                t.Parent==s.Project.Find(t.Id).Parent && t.Position==t.Local.Translation),"Inaccurate tool snapshot.");
            var changed=Matrix4x4.CreateTranslation(80,0,0);
            void Refuse(Action edit,string reason)
            {
                var old=s.Project.State.Revision;
                bool blocked=false;
                try { edit(); }
                catch (Exception e) when (e is InvalidOperationException or ArgumentException or OperationCanceledException)
                {
                    blocked=true;
                }
                Require(blocked && old==s.Project.State.Revision,"Invalid extension edit was not atomic. "+reason);
            }
            Refuse(()=>context.SetTransforms(group,[new(1,changed),new(1,changed)]),"Duplicate");
            Refuse(()=>context.SetTransforms(group,[new(1,changed),new(2,changed)]),"Outside selection");
            Refuse(()=>context.AssignMaterial(group,13,-1,s.Assets.First(a=>a.Kind==AssetKind.Material)),"Slot");
            Refuse(()=>context.AssignMaterial(group,13,0,s.Assets.First(a=>a.Kind==AssetKind.Mesh)),"Wrong type");
            Refuse(()=>new EditorContext(s,s.Token){Published=false}.SetTransforms(group,[new(1,changed)]),"Unpublished");
            Refuse(()=>new EditorContext(s,new CancellationToken(true)){Published=true}.SetTransforms(group,[new(1,changed)]),"Retired");
            PressButton(Tool("Raise by 0.25 m"));
            Require(group.Objects.All(t=>s.Project.Find(t.Id).Local.M42==t.Position.Y+.25f),"Partial selection update.");
            Refuse(()=>context.SetTransforms(group,[new(1,changed)]),"Stale");
            w.Invoke("undo");
            Require(group.Objects.All(t=>s.Project.Find(t.Id).Local==t.Local),"Batch did not undo together.");
            s.Select(13);
            var materials=s.Project.Find(13).Mesh!.Materials.ToArray();
            Require(context.Capture().Objects.Single().MaterialSlots==materials.Length,"Wrong material metadata.");
            async Task<Picker<AssetInfo>> Choose()
            {
                PressButton(Tool("Choose material for slot 0…"));
                var picker=w.OwnedWindows.OfType<Picker<AssetInfo>>().Single();
                picker.Search.Text="Gold";
                await Flush();
                Require(picker.Results.ItemCount==1,"Missing extension picker result.");
                return picker;
            }
            var invalid=await Choose();
            s.Select(1);
            var mark=s.Project.State.Revision;
            invalid.Accept();
            Require(mark==s.Project.State.Revision && s.Project.Find(13).Mesh!.Materials.SequenceEqual(materials),
                "Extension applied a stale picker result.");
            s.Select(13);
            var picker=await Choose();
            StudioWindow.Capture((Control)picker.Content!,Path.Combine(folder,"ToolPicker.png"));
            picker.Accept();
            var gold=materials.ToArray();
            gold[0]=9;
            Require(s.Project.Find(13).Mesh!.Materials.SequenceEqual(gold),"Tool material assignment lost a sibling.");
            w.Invoke("undo");
            Require(s.Project.Find(13).Mesh!.Materials.SequenceEqual(materials) && Draft().Text==".87" &&
                text.Text=="Staged note","Tool edit disturbed a draft or undo.");
            Console.WriteLine("Passed selection transactions, stale and unauthorized rejection, material picker and Undo.");
            if (mode=="full")
            {
                w.Invoke("extension.workshop.readout");
                await Flush();
                StudioWindow.Capture(w.Shell,Path.Combine(folder,"Advanced.png"));
                w.Invoke(panel);
            }
            var good=File.ReadAllText(path);
            File.WriteAllText(path,good+"\nnot valid C#");
            await Until(()=>!service.Busy && service.Diagnostics?.Contains("error CS")==true,"No compiler failure.");
            string? broken=service.Diagnostics;
            Require(service.Active==initial && Draft().Text==".87" && text.Text=="Staged note","Failed build changed a tool.");
            File.WriteAllText(path,good.Replace("workshop.recenter","workshop.align"));
            await Until(()=>!service.Busy && service.Diagnostics?.Contains("Duplicate")==true,"No duplicate rejection.");
            File.WriteAllText(path,good.Replace("workshop.align","core.play"));
            await Until(()=>!service.Busy && service.Diagnostics?.Contains("reserved")==true,"Core command override.");
            File.WriteAllText(path,good.Replace("public void Draw(","public Alignment()=>throw new Exception(\"on load\"); public void Draw("));
            await Until(()=>!service.Busy && service.Diagnostics?.Contains("on load")==true,"Startup failure not retained.");
            File.WriteAllText(path,good.Replace("Describe(Schema schema)=>new(","Describe(Schema schema)=>schema.Script==4109 ? throw new Exception(\"bad provider\") : new("));
            await Until(()=>!service.Busy && service.Publications==2,"Inspector fallback publication.");
            Require(failures.Any(f=>f.Contains("bad provider")) && Draft().Text==".87","Missing built-in fallback.");
            File.WriteAllText(path,good.Replace("Lift height","Travel height"));
            await Until(()=>!service.Busy && service.Publications==3,"Editor save not discovered.");
            await Flush();
            Require(service.Active!=initial && Draft().Text==".87" && s.Edits.Pending==1 &&
                Content().GetVisualDescendants().OfType<TextBox>().Single().Text=="Staged note","Draft not restored.");
            Require(inspector.Root.GetVisualDescendants().OfType<TextBlock>().Any(x=>x.Text=="Travel height"),
                "Replacement inspector missing.");
            Require(w.Play.TranslatePoint(default,w)==controls,"Tool moved Play.");
            StudioWindow.Capture(w.Shell,Path.Combine(folder,"Recovered.png"));
            KeyPress(Draft(),Key.Escape);
            if (mode=="standard")
            {
                // Retire the only provider. The host can still show the raw
                // text and discard it without drawing the withdrawn tool.
                File.WriteAllText(path,"// Retired editor tools");
                await Until(()=>!service.Busy && !service.Tools.Any(),"The editor tool was not retired.");
                var p=s.Project;
                var lamp=p.CreateBatch(p.State.Revision,[new("Lamp",Light:new(Vector3.One,10,.1f))]);
                s.Refresh();
                s.Select(lamp);
                var range=(TextBox)inspector.Fields[new(PropertyKind.Range)];
                range.Text="29";
                var stale=s.Edits.Review().Single(input=>input.Text=="29");
                range.Text="31";
                Require(!stale.Discard(),"An obsolete discard removed a newer draft.");
                p.SetComponents(p.State.Revision,lamp,null,null,null);
                s.Refresh();
                Require(s.Edits.AllPending==2 && !inspector.Fields.ContainsKey(new(PropertyKind.Range)),
                    "Expected both a missing field and a withdrawn provider.");
                w.Invoke("edit.pending");
                await Flush();
                var dialog=w.OwnedWindows.OfType<PendingInputs>().Single();
                Require(dialog.Inputs.ItemCount==2 && dialog.Preview.Text=="31","The orphaned inspector input was lost.");
                PressButton(dialog.Discard);
                Require(dialog.Inputs.ItemCount==1 && dialog.Preview.Text=="Staged note","The retired tool input was lost.");
                PressButton(dialog.Discard);
                Require(s.Edits.AllPending==0 && !dialog.IsVisible,"A retired provider kept the scene blocked.");

                await s.Open(s.Game!.Scene,discardAt:s.Tools.Status().Revision);
                s.Select(8);
                inspector.Lock();
                var locked=inspector.Snapshot();
                string workspace=w.Workspaces.Active;
                w.Workspaces.Switch("Programming");
                var detached=Path.Combine(folder,"Unrelated.scene.json");
                File.Copy(s.Game.Scene,detached);
                await s.Open(detached);
                Require(s.Tree.Objects.ContainsKey(8),"Expected the copied scene to reuse an object ID.");
                w.Workspaces.Switch(workspace);
                Require(!inspector.Locked && locked.Targets(s)==null,"A workspace lock selected an unrelated object.");
                inspector.Restore(locked with {LockScope=null});
                Require(!inspector.Locked,"Legacy unscoped target IDs leaked across documents.");
                await s.Open(s.Game.Scene);
                inspector.Restore(locked);
                Require(inspector.Locked && inspector.Target==8,"The matching scene could not restore its lock.");
                inspector.Lock();
                Console.WriteLine("Passed independent pending input review, provider retirement and document-scoped locks.");
            }
            object? playback=null;
            if (mode=="full") playback=await Gameplay(w,game);
            File.WriteAllText(Path.Combine(folder,"Extensions.json"),JsonSerializer.Serialize(new{mode,
                elapsedMs=Stopwatch.GetElapsedTime(start).TotalMilliseconds,service.Publications,initial,service.Active,broken,
                failures,registered=service.Tools.Select(x=>x.Id),retired=service.Retired.Count,playback},Json));
            Console.WriteLine("Passed "+mode+" tool lifecycle.");
        });
    }

    private static async Task<object> Gameplay(StudioWindow w,string game)
    {
        var s=w.Session;
        string original=s.ActiveCode ?? throw new InvalidOperationException("No gameplay code.");
        var file=Path.Combine(game,"Scripts","Meridian.cs");
        var source=File.ReadAllText(file);
        var changed=source.Replace("Height = .52f","Height = .31f");
        var edit=s.Project.Find(13).Local;
        w.Invoke("play");
        var session=s.Project.State.Revision.Generation;
        File.WriteAllText(file,changed);
        await s.Compile();
        var prepared=s.QueuedCode;
        Require(prepared!=null && prepared!=original && s.ActiveCode==original && s.State.Playing,
            "Pending build "+s.CompileIssue+" "+s.CompilerOutput);
        w.Invoke("pause");
        var tick=s.Project.State.Revision.Tick;
        w.Invoke("step");
        Require(s.Project.State.Revision.Tick==tick+1 && s.ActiveCode==original,"Step on wrong code.");
        w.Invoke("pause");
        File.WriteAllText(file,changed+"\nBad syntax.");
        await s.Compile();
        var issue=s.CompileIssue;
        Require(issue!=null && s.QueuedCode==null && s.ActiveCode==original && s.Project.State.Revision.Generation==session,
            "Broken latest save must invalidate the pending build.");
        w.Invoke("play");
        await s.Activation;
        Require(s.ActiveCode==original && !s.State.Playing,"Older build activated.");
        w.Invoke("play");
        File.WriteAllText(file,source.Replace("Height = .52f","Height = .42f"));
        await s.Compile();
        string? fixedCode=s.QueuedCode;
        Require(fixedCode!=null && fixedCode!=original && fixedCode!=prepared,"Fixed build missing.");
        File.WriteAllText(file,source.Replace("Height = .52f","Height = .61f"));
        w.Invoke("play");
        await s.Activation;
        Require(s.ActiveCode==original && s.CompileIssue?.Contains("stale")==true,"Stale code activated at Stop.");
        w.Invoke("play");
        await s.Compile();
        string? latest=s.QueuedCode;
        Require(latest!=null && latest!=fixedCode && s.ActiveCode==original,"Latest not queued.");
        w.Invoke("play");
        await s.Activation;
        Require(s.ActiveCode==latest && s.Project.Find(13).Local==edit && !s.State.Playing,"Activation "+s.CompileIssue);
        w.Invoke("play");
        Require(s.ActiveCode==latest && s.Project.State.Playing,"Next Play did not activate latest.");
        w.Invoke("play");
        return new{session,original,prepared,tick,issue,fixedCode,latest};
    }
}
