using System.Numerics;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int TypedTuning(string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh Play tuning workspace.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var project=GameWorkspace.NewStudioProject(At("Relay"),"Relay",chartDensity:0,camera:true);
        File.WriteAllText(Path.Combine(project.Scripts,"Tuning.cs"),"""
            using System;
            using System.Numerics;
            using Cosmic;
            [Flags] public enum Teams : byte { None=0, Red=1, Blue=4 }
            [Script(9466)]
            public sealed class Station : Behaviour
            {
                [Expose(1)] public bool Enabled;
                [Expose(2,Minimum=-2,Maximum=8)] public int Priority=1;
                [Expose(3)] public Vector3 Target=Vector3.One;
                [Expose(4)] public string Message="Hello";
                [Expose(5)] public Teams Teams=Teams.Red;
                [Expose(6,Asset=AssetKind.Material)] public AssetReference Paint=new(AssetKind.Material,2);
                [Expose(7)] public ObjectReference Other;
                [Observe(11)] public bool On;
                [Observe(12)] public int Rank;
                [Observe(13)] public Vector3 Position;
                [Observe(14)] public string Last="None";
                [Observe(15)] public int Mask;
                [Observe(16)] public int Material;
                public override void FixedUpdate(ScriptContext ctx)
                {
                    On=PlayTuning.Sample(ctx,9466,1,Enabled);
                    Rank=PlayTuning.Sample(ctx,9466,2,Priority);
                    Position=PlayTuning.Sample(ctx,9466,3,Target);
                    Last=PlayTuning.Sample(ctx,9466,4,Message);
                    Mask=(int)PlayTuning.Sample(ctx,9466,5,Teams);
                    Material=(int)PlayTuning.Sample(ctx,9466,6,Paint).Id;
                    // Wrong owner, wrong value type and missing IDs must not register.
                    _=PlayTuning.Sample(ctx,9467,1,2);
                    _=PlayTuning.Sample(ctx,9466,7,2);
                    _=PlayTuning.Sample(ctx,9466,888,2f);
                }
            }
            [Script(9467)]
            public sealed class Receiver : Behaviour
            {
                [Expose(1)] public int Channel=1;
                [Observe(2)] public int Reading;
                public override void FixedUpdate(ScriptContext ctx)=>Reading=PlayTuning.Sample(ctx,9467,1,Channel);
            }
            """);
        var store=new PackageStore(project.Root,At("Profile"));
        var plan=store.Add(new("com.cosmic.tuning","*",new(SourceKind.Kit))).GetAwaiter().GetResult();
        store.Apply(plan,plan.Token);
        store.Authorize(store.ReviewExecution("com.cosmic.tuning"),Permission.Runtime);
        return Program.Launch(["--project",project.Root,"--trust-project","--raster","--cache",
            At("Cache"),"--check",At("Evidence"),"--profile",At("Profile"),"--validation"],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var debug=s.Debugger;
            Require(s.ActiveCode!=null,"Missing assembly. "+s.CompilerOutput);
            string Stamp()=>s.Tools.Status().Revision;
            var diagnostics=new List<string>();
            s.Feedback+=(m,bad)=>{if (bad) diagnostics.Add(m);};
            var station=p.CreateBatch(p.State.Revision,[new("Station",Scripts:[9466])]);
            using var data=new MemoryStream();
            p.WriteAuthored(p.State.Revision,data);
            const int count=4097;
            var receivers=new List<ulong>(count);
            foreach (var group in Enumerable.Range(0,count).Chunk(1024))
            {
                var id=p.CreateBatch(p.State.Revision,group.Select(i=>new NewObject("Receiver "+i,Scripts:[9467])).ToArray());
                for (int i=0;i<group.Length;++i) receivers.Add(id+(ulong)i);
            }
            s.Refresh();
            s.SelectMany(receivers);
            var context=new Cosmic.Studio.EditorContext(s,s.Token){Published=true};
            var capture=context.Capture();
            Require(capture.Objects.Count==count && s.BranchRoots(receivers).Length==count,"Selection lost objects.");
            var delta=Matrix4x4.CreateTranslation(5,2,-1);
            context.SetTransforms(capture,receivers.Select(i=>new Cosmic.Editor.UI.ObjectTransform(i,delta)).ToArray());
            Require(receivers.All(id=>p.Find(id).Local==delta),"Selection transform skipped an object.");
            host.Invoke("undo");
            Require(receivers.All(id=>p.Find(id).Local==Matrix4x4.Identity),"Selection transform did not undo as one change.");
            Console.WriteLine("Passed 4,097 selected branch transforms and one-step undo");
            s.Select(station);
            await s.Save();
            s.Tools.Play(Stamp());
            s.Refresh();
            s.Step();
            s.Select(station);
            await Flush();
            var fields=debug.Fields(p.Find(station));
            Require(fields.Length==6 && fields.All(f=>f.Schema.Id<=6),"A mismatched or unsupported field was sampled.");
            TuningField Entry(uint field)=>debug.Fields(p.Find(station)).Single(f=>f.Schema.Id==field);
            void Reject(Action operation)
            {
                try {operation();}
                catch (Exception ex) when (ex is ArgumentException or InvalidOperationException) {return;}
                throw new InvalidDataException("A stale or invalid override was accepted.");
            }
            Reject(()=>debug.TuneValue(Stamp(),Entry(2),new(9466,2,99)));
            Reject(()=>debug.TuneValue(Stamp(),Entry(2),new(9466,2,1.5f)));
            Reject(()=>debug.TuneValue(Stamp(),Entry(3),new(9466,3,new Vector3(float.NaN,1,2))));
            Reject(()=>debug.TuneValue(Stamp(),Entry(4),new(9466,4,new string('Ω',513))));
            Reject(()=>debug.TuneValue(Stamp(),Entry(5),new(9466,5,2)));
            Reject(()=>debug.TuneValue(Stamp(),Entry(6),ScriptField.Asset(9466,6,ulong.MaxValue)));
            void Set(uint field,string text)
            {
                var box=host.Inspector.TuningBoxes[Entry(field).Key];
                box.Text=text;
                KeyPress(box,Key.Return);
                Require(Entry(field).Override!=null,"Failed to apply "+field+" · "+string.Join(" / ",diagnostics));
            }
            Set(1,"true");Set(2,"-2");Set(3,"-1.5, 2, 0.125");Set(4,"Signal Ω");Set(5,"5");Set(6,"3");
            Reject(()=>debug.TuneValue(Stamp(),fields.Single(f=>f.Schema.Id==1),new(9466,1,false)));
            ScriptField Read(uint field)=>p.Observe(p.State.Revision,station,9466).Single(f=>f.Id==field);
            Require(!Read(11).Boolean && Read(12).Integer==1,"Tuning leaked before a tick.");
            s.Step();
            Require(Read(11).Boolean && Read(12).Integer==-2 && Read(13).Vector==new Vector3(-1.5f,2,.125f) &&
                Read(14).Text=="Signal Ω" && Read(15).Integer==5 && Read(16).Integer==3,"Typed sampling failed.");
            await Flush();
            StudioWindow.Capture(host.Shell,At("Typed.png"));
            var targets=receivers.ToArray();
            s.SelectMany(targets);
            var last=debug.Fields(p.Find(targets[^1])).Single();
            Reject(()=>debug.TuneValue(Stamp(),last,new(9467,1,11),[targets[0],station,targets[^1]]));
            Require(debug.Fields(p.Find(targets[0])).Single().Override==null,"Partial override on a mixed selection.");
            var panel=host.Inspector;
            var groupBox=panel.TuningBoxes[last.Key];
            groupBox.Text="21";
            panel.Root.GetVisualDescendants().OfType<Button>().Single(b=>b.Content is string t && t.StartsWith("Set all ("))
                .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            s.Step();
            foreach (var target in targets)
                Require(p.Observe(p.State.Revision,target,9467).Single().Integer==21,"Truncated multi-object sample.");
            s.SelectMany([..targets,station]);
            var batch=debug.Collect(Stamp(),s.Selection.ToArray(),CopyKind.Tuning);
            Require(batch.Items.Length==count+1 && batch.Values.Length==count+6,"Copy-back was truncated.");
            host.Invoke("debug");
            await Flush();
            StudioWindow.Capture(host.Shell,At("CopyBack.png"));
            s.PlayStop();
            Require(p.GetScriptFields(station,9466).Length==0 && !s.Dirty,"A temporary value leaked into the document.");
            debug.Apply(batch.Ticket);
            var saved=p.GetScriptFields(station,9466);
            Require(saved.Length==6 && saved.All(f=>batch.Values.Single(v=>v.Key.Object==station && v.Key.Field==f.Id).Override==f) &&
                receivers.All(id=>p.GetScriptFields(id,9467).Single().Integer==21),"Saved settings differ from reviewed tuning.");
            host.Invoke("undo");
            Require(p.GetScriptFields(station,9466).Length==0 && receivers.All(id=>p.GetScriptFields(id,9467).Length==0) &&
                !s.Dirty,"Tuned capture did not undo as one edit.");
            Console.WriteLine("Passed typed tuning, rejected invalid values, sampled + copied 4,103 fields and undid them together");
            s.Tools.Play(Stamp());
            s.Refresh();
            s.Step();
            var old=Entry(2);
            debug.TuneValue(Stamp(),old,new(9466,2,6));
            s.Step();
            Require(Read(12).Integer==6,"Pre-travel tuning was lost.");
            await using var level=p.PrepareLevel(p.State.Revision,data.ToArray());
            lock (s.Tools.Commands) p.ActivateLevel(p.State.Revision,level);
            s.Refresh();
            s.Step();
            var current=Entry(2);
            Require(!debug.OriginalDocument(p.State) && old.Key.Generation!=current.Key.Generation &&
                current.Override==null && Read(12).Integer==1,"Level travel retained a stale override.");
            Reject(()=>debug.TuneValue(Stamp(),old,new(9466,2,7)));
            debug.TuneValue(Stamp(),current,new(9466,2,7));
            s.Step();
            Require(Read(12).Integer==7,"The destination level cannot be tuned.");
            Reject(()=>debug.Collect(Stamp(),[station],CopyKind.Tuning));
            Reject(()=>debug.Collect(Stamp(),[station],CopyKind.Transform));
            s.PlayStop();
            Require(!s.Dirty && p.GetScriptFields(station,9466).Length==0 && diagnostics.Count==0,
                "Travel copied back a value or triggered an unexpected error. "+string.Join(" / ",diagnostics));
            File.WriteAllText(At("Tuning.json"),JsonSerializer.Serialize(new{objects=batch.Items.Length,values=batch.Values.Length,
                saved,source=old.Key.Generation,destination=current.Key.Generation},Json));
            Console.WriteLine("Passed tuning and copy-back guards after level travel with reused IDs");
        });
    }
}
