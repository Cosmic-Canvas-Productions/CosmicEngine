using Cosmic.Tools;
using Cosmic.Studio;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using ModelContextProtocol.Server;
using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // This tool is exclusive to the checks executable. A production
    // client cannot read or manipulate a human's uncommitted input.
    private sealed record DraftState(string? Target,string? Name,string? Drive,string? X,
        bool Editable,bool Detach,int Reviews,string? Question,string? Failure,string Label);

    private sealed class InspectorProbe(Shell shell,SceneTools tools,string output,HwndSource keys)
    {
        private string? question;
        private int reviews;

        private static IEnumerable<T> Under<T>(DependencyObject root) where T:DependencyObject
        {
            for (int i=0;i<VisualTreeHelper.GetChildrenCount(root);i++)
            {
                var child=VisualTreeHelper.GetChild(root,i);
                if (child is T result) yield return result;
                foreach (var nested in Under<T>(child)) yield return nested;
            }
        }

        [McpServerTool(Name="test_inspector",UseStructuredContent=true)]
        public Task<DraftState> Inspect(string action,string? field=null,string? value=null,string? review=null)=>
            shell.Dispatcher.InvokeAsync(()=>
            {
                try { return Run(action,field,value,review); }
                catch (Exception error) { Console.Error.WriteLine($"Input {action} {field} failed. {error}"); throw; }
            }).Task;

        private DraftState Run(string action,string? field,string? value,string? review)
        {
            void Layout()
            {
                shell.Measure(new Size(1660,982));
                shell.Arrange(new Rect(0,0,1660,982));
                shell.UpdateLayout();
            }
            shell.RefreshScene(false);
            Layout();
            var panel=(Panel)shell.FindName("Properties");
            T? Named<T>(string title) where T:FrameworkElement=>Under<T>(panel)
                .SingleOrDefault(e=>AutomationProperties.GetName(e)==title);
            TextBox? ScriptField(string title)=>Named<DockPanel>(title) is { } section ?
                Under<TextBox>(section).Single() : null;
            TextBox Editor(string title)=>Named<InspectorValue>(title)?.BeginEdit() ??
                ScriptField(title) ?? Named<TextBox>(title) ?? throw new InvalidOperationException("Missing input "+title+
                " available "+string.Join(", ",Under<DockPanel>(panel).Select(p=>AutomationProperties.GetName(p))));
            Button Find(string caption)=>Under<Button>(panel)
                .Single(b=>b.Content as string==caption || b.ToolTip as string==caption);
            void Click(Button button)
            {
                Require(button.IsEnabled,"Disabled button "+button.Content);
                button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            }
            string? failure=null;
            void Observe(Exception error)=>failure=error.Message;
            shell.Failed+=Observe;
            question=null;
            shell.ConfirmReplacement=message=>
            {
                ++reviews;
                question=message;
                if (review=="race")
                {
                    var racing=Task.Run(()=>tools.Rename(tools.Status().Revision,"1","Racing change"));
                    Require(racing.Wait(TimeSpan.FromSeconds(4)),"Command gate held while reviewing");
                }
                return review is "race" or "accept";
            };
            try
            {
                switch (action)
                {
                    case "type": Editor(field!).Text=value!; break;
                    case "escape":
                        var box=Editor(field!);
                        var args=new KeyEventArgs(Keyboard.PrimaryDevice,keys,Environment.TickCount,Key.Escape)
                            { RoutedEvent=Keyboard.KeyDownEvent };
                        box.RaiseEvent(args);
                        Require(args.Handled,"Unhandled Escape");
                        break;
                    case "clear":
                        var check=Under<CheckBox>(Named<DockPanel>(field!)!).Single();
                        Require(check.IsChecked==true,"Expected active override");
                        check.IsChecked=false;
                        check.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                        break;
                    case "choose": Named<ComboBox>(field!)!.SelectedIndex=int.Parse(value!); break;
                    case "apply": Click(Find(field!)); break;
                    case "discard": Click((Button)shell.FindName("DiscardFields")); break;
                    case "rename":
                        Require(shell.NavigateBranch(Key.F2),"Missing rename shortcut");
                        Require(shell.ReadyMessage.Contains("draft"),"Shortcut targeted the pinned object");
                        break;
                    case "guard":
                        Require(!shell.ConfirmClose(()=>throw new InvalidOperationException("Unexpected question"))
                            .GetAwaiter().GetResult(),"Close ignored pending fields");
                        Reject(()=>shell.Document(Shell.FileAction.Save,Path.Combine(output,"Blocked.scene.json"))
                            .GetAwaiter().GetResult(),"inspector draft");
                        Require(!File.Exists(Path.Combine(output,"Blocked.scene.json")),"Wrote an unreviewed scene");
                        break;
                    case "capture":
                        var bitmap=new RenderTargetBitmap(1660,982,96,96,PixelFormats.Pbgra32);
                        bitmap.Render(shell);
                        var encoder=new PngBitmapEncoder();
                        encoder.Frames.Add(BitmapFrame.Create(bitmap));
                        using (var file=File.Open(Path.Combine(output,field switch
                        {
                            "playing"=>"Playing.png","after"=>"Resolved.png",_=>"Pinned.png"
                        }),FileMode.CreateNew)) encoder.Save(file);
                        break;
                    case "read": break;
                    default: throw new InvalidOperationException("Unexpected test action");
                }
            }
            finally
            {
                shell.ConfirmReplacement=null;
                shell.Failed-=Observe;
            }
            Layout();
            var name=Named<InspectorValue>("Object name");
            var detach=Under<Button>(panel).FirstOrDefault(b=>b.Content as string=="Detach");
            return new(shell.DraftTarget,name?.Text,ScriptField("Drive")?.Text,Named<InspectorValue>("Position X")?.Text,
                name?.IsEnabled==true,detach?.IsEnabled==true,reviews,question,failure,((TextBlock)shell.FindName("ObjectId")).Text);
        }
    }

    private static int DraftHost(string root,string bin,string output)
    {
        var scene=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        var catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        var dll=Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        using var source=new ScriptSource(dll);
        using var project=source.Open(scene,catalog,null);
        var tools=new SceneTools(project,output,null,project.Actions,null,source);
        var options=new Options(scene,catalog,null,dll,true,null,output,
            Path.Combine(Path.GetDirectoryName(output)!,"StudioCache"),output,true,true,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var keys=new HwndSource(new HwndSourceParameters("Cosmic inspector input",1,1){WindowStyle=0});
        using var shell=new Shell(options,project,tools);
        var probe=new InspectorProbe(shell,tools,output,keys);
        var extra=shell.StudioTools().Append(McpServerTool.Create(
            typeof(InspectorProbe).GetMethod(nameof(InspectorProbe.Inspect))!,probe)).ToArray();
        using var cancel=new CancellationTokenSource();
        var ui=app.Dispatcher;
        var server=Task.Run(async ()=>
        {
            try { await tools.Serve(true,cancel.Token,extra); }
            catch (OperationCanceledException) when (cancel.IsCancellationRequested) { }
            finally { if (!cancel.IsCancellationRequested) _=ui.InvokeAsync(()=>app.Shutdown()); }
        });
        int code;
        try { code=app.Run(); }
        finally
        {
            cancel.Cancel();
            shell.Dispose();
            server.GetAwaiter().GetResult();
        }
        Require(Host.cosmic_view_errors()==0,"Vulkan validation failed at shutdown");
        return code;
    }

    private static async Task TestDrafts(string root,string bin,string output)
    {
        if (Directory.Exists(output)) throw new IOException("Use a new check directory");
        Directory.CreateDirectory(output);
        using var cancel=new CancellationTokenSource(TimeSpan.FromSeconds(180));
        var token=cancel.Token;
        await using var client=await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name="Studio input tests", Command="dotnet",
            Arguments=[typeof(Checks).Assembly.Location,"--draft-host",root,bin,output],
            StandardErrorLines=Console.Error.WriteLine
        }),cancellationToken:token);
        int calls=0;
        async Task<CallToolResult> Send(string name,Dictionary<string,object?>? args=null,bool reject=false)
        {
            ++calls;
            var result=await client.CallToolAsync(name,args,cancellationToken:token);
            if ((result.IsError==true)!=reject)
                throw new InvalidOperationException(name+" unexpected response "+
                    string.Join(" ",result.Content.OfType<TextContentBlock>().Select(t=>t.Text)));
            return result;
        }
        async Task<JsonElement> Call(string name,Dictionary<string,object?>? args=null)=>
            (await Send(name,args)).StructuredContent!.Value;
        JsonElement status=await Call("studio_status");
        string Revision()=>status.GetProperty("state").GetProperty("revision").GetString()!;
        string Selected()=>status.GetProperty("state").GetProperty("selection").GetString()!;
        async Task<JsonElement> Change(string name,Dictionary<string,object?>? args=null)
        {
            args??=[];
            args.Add("revision",Revision());
            var result=await Call(name,args);
            status=await Call("studio_status");
            string? changed=(result.TryGetProperty("state",out var state)?state:result).GetProperty("revision").GetString();
            Require(changed==Revision(),"Display and server revisions differ");
            return result;
        }
        async Task<JsonElement> Item(string id)=>(await Call("scene_get",new(){["id"]=id})).GetProperty("objects")[0];
        async Task<JsonElement> Fields()=>(await Call("scene_script_fields",new(){["script"]="5201",["id"]="1"}))
            .GetProperty("values");
        async Task Frame()
        {
            var result=await Send("studio_frame",new(){["revision"]=Revision(),["view"]=status.GetProperty("view").GetString()});
            Require(result.Content.OfType<ImageContentBlock>().Count()==1,"Expected the shared viewport");
        }
        var options=new JsonSerializerOptions(JsonSerializerDefaults.Web);
        async Task<DraftState> Inspect(string action,string? field=null,string? value=null,string? review=null,
            bool expectFailure=false)
        {
            var args=new Dictionary<string,object?>{["action"]=action};
            if (field!=null) args["field"]=field;
            if (value!=null) args["value"]=value;
            if (review!=null) args["review"]=review;
            var result=(await Call("test_inspector",args)).Deserialize<DraftState>(options)!;
            Require(expectFailure==(result.Failure!=null),$"{action} {field} failure mismatch {result}");
            status=await Call("studio_status");
            return result;
        }
        void Pending(int count,string id="1")
        {
            string? target=status.TryGetProperty("inspectorTarget",out var field)?field.GetString():null;
            Require(status.GetProperty("pendingSections").GetInt32()==count && target==(count==0 ? null : id),
                $"Expected {count} local sections on {id}. Received {status}");
        }
        const string local="Private Ω draft";
        const string rename="Rename object   Enter";
        await Frame();
        string initial=Revision();
        var first=await Inspect("read");
        Require(first is { Name:"Marble",Editable:true,Detach:true } && Selected()=="1","Initial inspector "+first);
        var saved=await Change("scene_save_copy");
        string copy=saved.GetProperty("file").GetString()!;
        await Inspect("type","Object name",local);
        await Inspect("type","Position X","2.375");
        var typed=await Inspect("type","Drive","17");
        Pending(3);
        Require(typed is { Name:local,Drive:"17",X:"2.375",Detach:false,Label:"#1",Editable:true },
            "Did not pin three edits "+typed);
        Require(Revision()==initial && !status.GetProperty("modified").GetBoolean() &&
            !status.ToString().Contains("Private") && (await Fields()).GetArrayLength()==0,"Leaked draft to shared state");
        await Inspect("guard");
        var denied=await Send("studio_open_copy",new(){["revision"]=Revision(),["file"]=copy},true);
        Require(denied.Content.OfType<TextContentBlock>().Any(x=>x.Text.Contains("draft")),"Wrong rejection reason");
        string second=(await Change("scene_save_copy")).GetProperty("file").GetString()!;
        Require(File.ReadAllBytes(Path.Combine(output,copy)).AsSpan().SequenceEqual(File.ReadAllBytes(Path.Combine(output,second))),
            "Saving a copy persisted draft data");
        await Change("scene_select",new(){["id"]="2"});
        await Change("scene_rename",new(){["id"]="2",["name"]="Other object"});
        var pinned=await Inspect("rename");
        Require(Selected()=="2" && pinned is { Target:"1",Name:local,Drive:"17",Editable:true,X:"2.375" },
            "Selection or remote name lost input "+pinned);
        await Frame();
        await Inspect("capture");
        await Change("play_begin");
        await Change("play_step",new(){["ticks"]=8});
        await Frame();
        var playing=await Inspect("capture","playing");
        Require(playing is { Name:local,Drive:"17",Editable:false,Detach:false } &&
            (await Item("1")).GetProperty("name").GetString()=="Marble","Play consumed or reset user input "+playing);
        await Change("play_end");
        Pending(3);
        await Change("scene_set_script_fields",new(){["id"]="1",["script"]="5201",["values"]=new[]{new{field=2,integer=2}}});
        var merged=await Inspect("apply","Apply settings");
        var fields=await Fields();
        Require(merged.Reviews==0 && fields.GetArrayLength()==2 &&
            fields[0].GetProperty("number").GetSingle()==17 && fields[1].GetProperty("integer").GetInt32()==2,
            "Independent script field did not merge "+fields);
        Pending(2);
        await Change("scene_undo");
        fields=await Fields();
        Require(fields.GetArrayLength()==1 && fields[0].GetProperty("integer").GetInt32()==2,"Undo lost remote field");
        await Change("scene_rename",new(){["id"]="1",["name"]="Remote name"});
        var rejected=await Inspect("apply",rename);
        Require(rejected is { Name:local,Reviews:1 } && rejected.Question!.Contains("Remote name") &&
            rejected.Question.Contains(local),"Missing conflicting values "+rejected);
        Pending(2);
        var raced=await Inspect("apply",rename,review:"race",expectFailure:true);
        Require(raced.Reviews==2 && (await Item("1")).GetProperty("name").GetString()=="Racing change",
            "A reviewed draft overwrote a newer edit "+raced);
        Pending(2);
        var accepted=await Inspect("apply",rename,review:"accept");
        Require(accepted.Reviews==3 && accepted.Question!.Contains("Racing change") &&
            (await Item("1")).GetProperty("name").GetString()==local,"Replacement was not applied");
        Pending(1);
        await Change("scene_undo");
        Require((await Item("1")).GetProperty("name").GetString()=="Racing change","Wrong undo baseline");
        const float exact=.236123487f;
        await Change("scene_position",new(){["id"]="1",["x"]=0,["y"]=exact,["z"]=1.3});
        var completed=await Inspect("apply","Apply transform");
        var moved=(await Item("1")).GetProperty("local");
        Require(completed is { Reviews:3,Name:"Other object",Label:"#2" } && moved[12].GetSingle()==2.375f &&
            moved[13].GetSingle()==exact && Selected()=="2","Transform changed an unrelated axis or object "+completed);
        Pending(0);
        await Frame();
        await Inspect("capture","after");
        await Change("scene_select",new(){["id"]="1"});
        await Inspect("type","Drive","21");
        var reset=await Inspect("escape","Drive");
        Require(reset.Drive=="","Escape kept an override");
        Pending(0);
        await Inspect("type","Position X","NaN");
        await Inspect("apply","Apply transform",expectFailure:true);
        Pending(1);
        await Inspect("discard");
        Pending(0);
        // Resetting one override, deleting the entire component and
        // replacing the same setting must each preserve remote data.
        await Inspect("clear","Workers");
        Pending(1);
        await Change("scene_set_script_fields",new(){["id"]="1",["script"]="5201",
            ["values"]=new object[]{new{field=1,number=19},new{field=2,integer=3}}});
        var remote=await Inspect("apply","Apply settings");
        Require(remote.Question!.Contains("Workers") && remote.Question.Contains("Default") &&
            !remote.Question.Contains("Drive") && (await Fields()).GetArrayLength()==2,"Override review "+remote);
        await Inspect("apply","Apply settings",review:"accept");
        fields=await Fields();
        Require(fields.GetArrayLength()==1 && fields[0].GetProperty("number").GetSingle()==19,"Reset removed Drive");
        Pending(0);
        await Inspect("type","Drive","18");
        await Change("scene_scripts",new(){["id"]="1",["scripts"]=Array.Empty<string>()});
        var missing=await Inspect("apply","Apply settings",expectFailure:true);
        Require(missing.Drive=="18" && missing.Failure!.Contains("detached"),"Lost detached input "+missing);
        Pending(1);
        await Inspect("rename");
        await Change("scene_undo");
        await Inspect("apply","Apply settings");
        Require((await Fields())[0].GetProperty("number").GetSingle()==18,"Reattached component failed");
        Pending(0);

        async Task Parts(string id,object? mesh=null,object? camera=null,object? light=null)
        {
            await Change("scene_components",new(){["id"]=id,["components"]=new Dictionary<string,object?>
                { ["mesh"]=mesh,["camera"]=camera,["light"]=light }});
        }
        async Task<JsonElement> Components(string id)=>(await Item(id)).GetProperty("components");

        await Change("scene_select",new(){["id"]="2"});
        var camera=(await Components("2")).GetProperty("camera");
        await Inspect("type","FOV °","46");
        var lamp=new { intensity=new[]{1f,2f,3f},range=4f,radius=.1f };
        await Parts("2",camera:camera,light:lamp);
        var lens=await Inspect("apply","Apply lens");
        var actual=await Components("2");
        camera=actual.GetProperty("camera");
        Require(lens.Question==null && Math.Abs(camera.GetProperty("verticalFovRadians").GetSingle()-
            46*MathF.PI/180)<1e-6f && actual.GetProperty("light").GetProperty("range").GetSingle()==4,
            "Lens erased a new light "+actual);
        await Inspect("type","FOV °","42");
        await Inspect("type","Range","9");
        Pending(2,"2");
        await Parts("2",camera:new {verticalFovRadians=.74f},
            light:new {intensity=new[]{3f,4f,5f},range=4f,radius=.2f});
        var range=await Inspect("apply","Apply light");
        actual=await Components("2");
        var light=actual.GetProperty("light");
        Require(range.Question==null && light.GetProperty("range").GetSingle()==9 &&
            light.GetProperty("intensity")[2].GetSingle()==5 && light.GetProperty("radius").GetSingle()==.2f,
            "Independent light edit lost data "+actual);
        Pending(1,"2");
        var fov=await Inspect("apply","Apply lens");
        Require(fov.Question!.Contains("Vertical FOV") && fov.Question.Contains("42"),"Unreviewed lens "+fov);
        await Parts("2",light:light);
        var removedLens=await Inspect("apply","Apply lens",expectFailure:true);
        Require(removedLens.Failure!.Contains("removed"),"Missing lens was recreated");
        await Inspect("discard");
        Pending(0);
        await Change("scene_undo");
        await Inspect("type","RGB  cd Z","8");
        await Parts("2",camera:(await Components("2")).GetProperty("camera"),
            light:new {intensity=new[]{11f,4f,6f},range=9f,radius=.2f});
        var blocked=await Inspect("apply","Apply light");
        Require(blocked.Question!.Contains("B intensity") && !blocked.Question.Contains("R intensity"),
            "Wrong light conflict "+blocked);
        await Inspect("apply","Apply light",review:"accept");
        var rgb=(await Components("2")).GetProperty("light").GetProperty("intensity");
        Require(rgb[0].GetSingle()==11 && rgb[2].GetSingle()==8,"Unedited intensity lost");
        Pending(0);

        await Change("scene_select",new(){["id"]="3"});
        await Inspect("choose","Material","3");
        await Parts("3",new {asset="204",materials=new[]{"306"}});
        var material=await Inspect("apply","Apply mesh");
        var mesh=(await Components("3")).GetProperty("mesh");
        Require(material.Question==null && mesh.GetProperty("asset").GetString()=="204" &&
            mesh.GetProperty("materials")[0].GetString()=="304","Lost mesh or material "+mesh);
        await Inspect("choose","Material","2");
        await Parts("3",new {asset="204",materials=new[]{"302"}});
        var slot=await Inspect("apply","Apply mesh");
        Require(slot.Question!.Contains("Material 0") && slot.Question.Contains("302") &&
            slot.Question.Contains("303"),"Wrong material conflict "+slot);
        await Inspect("discard");
        Pending(0);

        await Change("scene_create",new(){["name"]="Earlier"});
        string earlier=Selected();
        await Change("scene_create",new(){["name"]="Intended parent"});
        string parent=Selected();
        await Change("scene_create",new(){["name"]="Pinned child"});
        string child=Selected();
        await Inspect("choose","Parent","128");
        Pending(1,child);
        await Change("scene_delete",new(){["id"]=earlier});
        await Change("scene_rename",new(){["id"]=parent,["name"]="Shifted parent"});
        await Inspect("apply","Apply transform");
        Require((await Item(child)).GetProperty("parent").GetString()==parent,"Reparenting used a stale slot");
        Pending(0);
        if (Selected()!=child) await Change("scene_select",new(){["id"]=child});
        await Inspect("type","Object name","Resumed");
        await Change("scene_delete",new(){["id"]=parent});
        var erased=await Inspect("apply",rename,expectFailure:true);
        Require(erased.Name=="Resumed" && erased.Failure!.Contains("Undo the deletion"),
            "Subtree deletion discarded the draft");
        Pending(1,child);
        await Change("scene_undo");
        await Inspect("apply",rename);
        Require((await Item(child)).GetProperty("name").GetString()=="Resumed","Did not resume after undo");
        Pending(0);
        if (Selected()!=child) await Change("scene_select",new(){["id"]=child});
        await Inspect("type","Object name","Revert");
        await Change("scene_select",new(){["id"]="1"});
        await Inspect("escape","Object name");
        var previous=await Inspect("read");
        Require(previous is { Label:"#1",Name:"Racing change",Drive:"18",Editable:true },
            "Escape did not return to live selection "+previous);
        Pending(0);
        await Inspect("type","Position X","3");
        await Change("scene_position",new(){["id"]="1",["x"]=5,["y"]=exact,["z"]=0});
        var transform=await Inspect("apply","Apply transform");
        Require(transform.Question!.Contains("Position") && (await Item("1")).GetProperty("local")[12].GetSingle()==5,
            "Missed a conflicting position");
        await Inspect("apply","Apply transform",review:"accept");
        moved=(await Item("1")).GetProperty("local");
        Require(moved[12].GetSingle()==3 && moved[13].GetSingle()==exact && moved[14].GetSingle()==0,
            "Position conflict overwrote other axes");
        Pending(0);
        await Frame();
        Console.WriteLine($"Studio draft checks passed in {calls} calls.");
    }
}
