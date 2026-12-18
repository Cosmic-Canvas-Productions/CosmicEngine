// Out-of-process collaboration test, from two independent public surfaces.
// Only touch the new editor process inside this test's private desktop.
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Windows.Automation;

internal sealed partial class ExternalTest
{
    const string HierarchySearch="Name, #ID or t:mesh, t:camera, t:light, t:script, t:body followed by an optional name";
    const string Axis="Position X";
    const string Target="4";
    const string ScenePath="Assets/Game.scene.json";
    [DllImport("user32.dll",SetLastError=true)]
    static extern bool PostMessageW(nint window,uint message,nuint key,nint details);
    [DllImport("user32.dll",SetLastError=true)]
    static extern uint GetWindowThreadProcessId(nint window,out uint process);
    static void Expect(bool value,string message)
    {
        if(!value) throw new InvalidDataException(message);
    }

    // Do not manipulate global keyboard state or send input to the user's
    // desktop. Only Enter and Escape on this process's focused text control.
    void Key(AutomationElement input,bool escape=false)
    {
        studio.Refresh();
        var handle=StudioWindows.Handle(studio);
        var thread=GetWindowThreadProcessId(handle,out uint owner);
        Expect(!studio.HasExited && handle!=0 && thread!=0 && owner==studio.Id &&
            input.Current.ProcessId==studio.Id && input.Current.ControlType==ControlType.Edit &&
            input.Current.IsEnabled && !input.Current.IsOffscreen && input.Current.HasKeyboardFocus,
            "The tested text box must own keyboard focus.");
        uint code=escape ? 27u : 13u;
        uint bits=1|((escape ? 1u : 28u)<<16);
        if(!PostMessageW(handle,0x0100,code,(nint)bits) ||
            !PostMessageW(handle,0x0101,code,(nint)(bits|0xC0000000u))) throw new Win32Exception();
        Mark(escape?"Escape":"Enter",input.Current.Name);
        Thread.Sleep(180);
    }
    static string ReadField(AutomationElement box)=>((ValuePattern)box.GetCurrentPattern(ValuePattern.Pattern)).Current.Value;
    AutomationElement TypeField(string name,string text)
    {
        var input=Wait(name,ControlType.Edit,title:"Bellwater");
        Expect(input.Current.ProcessId==studio.Id && !input.Current.IsOffscreen &&
            !input.Current.BoundingRectangle.IsEmpty,"Inactive input "+name);
        var pattern=(ValuePattern)input.GetCurrentPattern(ValuePattern.Pattern);
        Expect(!pattern.Current.IsReadOnly,"Read-only input "+name);
        input.SetFocus();
        Thread.Sleep(120);
        pattern.SetValue(text);
        Thread.Sleep(180);
        Expect(ReadField(input)==text,"Value did not reach "+name);
        Mark("Edited "+name,text);
        return input;
    }

    // Restrict the search to windows owned by our Studio process in this
    // test desktop. A modal close review is a separate top-level window.
    void SaveInReview()
    {
        Expect(StudioWindows.Close(studio),"Expected an open window.");
        var button=new AndCondition(new PropertyCondition(AutomationElement.ControlTypeProperty,ControlType.Button),
            new PropertyCondition(AutomationElement.NameProperty,"Save"));
        var timer=Stopwatch.StartNew();
        do {
            Thread.Sleep(180);
            Expect(!studio.HasExited,"The save review was skipped.");
            nint owner=StudioWindows.Dialog(studio,"Unsaved scene");
            if(owner==0) continue;
            var dialog=AutomationElement.FromHandle(owner);
            if(dialog==null || dialog.Current.ProcessId!=studio.Id) continue;
            var commit=dialog.FindFirst(TreeScope.Descendants,button);
            if(commit==null) continue;
            Invoke(commit);
            return;
        }while(timer.Elapsed.TotalSeconds<12);
        throw new TimeoutException("Save on close dialog.");
    }

    static string Revision(JsonElement state)=>state.GetProperty("revision").GetString()!;
    static JsonElement SnapshotOf(ReviewMcp agent)=>agent.Tool("studio_status");
    static JsonElement ObjectIn(ReviewMcp agent)
    {
        var entity=agent.Tool("scene_get",new {id=Target}).GetProperty("objects")[0];
        Expect(entity.GetProperty("id").GetString()==Target,"Wrong selected object.");
        return entity;
    }
    void CheckObject(ReviewMcp agent,float x,float y,float z,int drafts,string? visible,string action)
    {
        var current=SnapshotOf(agent);
        var position=ObjectIn(agent).GetProperty("local");
        string revision=Revision(current.GetProperty("state"));
        Expect(position[12].GetSingle()==x && position[13].GetSingle()==y && position[14].GetSingle()==z &&
            current.GetProperty("pendingSections").GetInt32()==drafts &&
            current.GetProperty("state").GetProperty("objectCount").GetInt32()==349,"Changed selection, coordinates or draft count at "+action);
        if(visible!=null)
        {
            string value=ReadField(Wait(Axis,ControlType.Edit,title:"Bellwater"));
            Expect(float.Parse(value,CultureInfo.InvariantCulture)==float.Parse(visible,CultureInfo.InvariantCulture),
                "Inspector value "+value+" at "+action);
        }
        Mark(action,new {revision,x,y,z,drafts,visible});
    }

    void RoundTrip(ReviewMcp client)
    {
        var initial=SnapshotOf(client);
        var local=ObjectIn(client).GetProperty("local");
        float y=local[13].GetSingle(),z=local[14].GetSingle();
        Expect(local[12].GetSingle()==0 && initial.GetProperty("pendingSections").GetInt32()==0,"Expected a fresh Skipper.");
        Mode("Edit");
        var search=TypeField(HierarchySearch,"Skipper");
        Key(search);
        var selected=SnapshotOf(client);
        Expect(selected.GetProperty("inspectorTarget").GetString()==Target,"Hierarchy selection did not reach the Inspector.");
        CheckObject(client,0,y,z,0,"0","Selected Skipper in the virtualized hierarchy");

        TypeField(Axis,"0.75");
        CheckObject(client,0,y,z,1,"0.75","Private field edit pending");
        var change=new {revision=Revision(SnapshotOf(client).GetProperty("state")),id=Target,x=0.25f,y,z};
        string published=Revision(client.Tool("scene_position",change));
        client.Tool("scene_position",change,true);
        Expect(published!=change.revision,"MCP edit should advance revision.");
        CheckObject(client,.25f,y,z,1,"0.75","Stale second write refused and draft retained");
        var field=Wait(Axis,ControlType.Edit,title:"Bellwater");
        field.SetFocus();
        Thread.Sleep(100);
        Key(field);
        CheckObject(client,.25f,y,z,1,"0.75","Enter did not replace the incoming change");
        field=Wait(Axis,ControlType.Edit,title:"Bellwater");
        field.SetFocus();
        Thread.Sleep(100);
        Key(field,true);
        CheckObject(client,.25f,y,z,0,"0.25","Escape loaded the current value");

        string undone=Revision(client.Tool("scene_undo",new {revision=published}));
        CheckObject(client,0,y,z,0,"0","Undid only the MCP edit");
        string redone=Revision(client.Tool("scene_redo",new {revision=undone}));
        CheckObject(client,.25f,y,z,0,"0.25","Reapplied the MCP edit");
        Key(TypeField(Axis,"-0.5"));
        CheckObject(client,-.5f,y,z,0,"-0.5","Committed a local Inspector edit");
        string revision=Revision(SnapshotOf(client).GetProperty("state"));
        Expect(revision!=redone,"Expected a new local edit revision.");
        client.Tool("scene_undo",new {revision},true);
        client.Tool("studio_save",new {revision},true);
        CheckObject(client,-.5f,y,z,0,"-0.5","MCP could neither undo nor save the local edit");
        studio.StandardInput.Close();
        Thread.Sleep(850);
        Expect(!studio.HasExited,"Connection end stopped the editor.");
        SaveInReview();
    }
    void StartShared(bool reopen)
    {
        var start=new ProcessStartInfo(Path.GetFullPath("Fresh/Studio/bin/Cosmic.Studio/release/Cosmic.Studio.exe"))
        {
            WorkingDirectory=Path.GetFullPath("Fresh"),UseShellExecute=false,CreateNoWindow=true,
            RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true,
            StandardInputEncoding=new UTF8Encoding(false),StandardOutputEncoding=Encoding.UTF8,StandardErrorEncoding=Encoding.UTF8,
            ArgumentList={"--project",game,"--trust-project","--profile",Path.GetFullPath("Shared profile"),
                "--cache",Path.GetFullPath("Shared cache"),"--raster","--validation","--no-user-packages",
                "--stdio",reopen?"--mcp-read-only":"--allow-project-save"}
        };
        studio.StartInfo=start;
        Expect(studio.Start(),"Launch failed.");
        Mark(reopen?"Reopened the project":"Opened the project",new {pid=studio.Id});
        var log=studio.StandardError.ReadToEndAsync();
        using var client=new ReviewMcp(studio);
        try{
            var grants=client.Negotiate();
            Mark("Session grants",grants);
            if(reopen)
            {
                Expect(grants.SequenceEqual(["Inspect"]),"Expected read-only reopen.");
                CheckObject(client,-.5f,.506f,0,0,null,"Fresh process confirmed the saved scene");
                studio.StandardInput.Close();
                Thread.Sleep(900);
                Expect(StudioWindows.Close(studio),"Could not close the reopened workspace.");
            }
            else
            {
                Expect(grants.Contains("Save") && grants.Contains("Scene") && !grants.Contains("WriteSource"),
                    "Expected access to scene editing and save, with no C# write access.");
                RoundTrip(client);
            }
            Expect(studio.WaitForExit(22000) && studio.ExitCode==0,"Editor did not close normally.");
        }catch{
            try{Dump();}catch(Exception e){File.WriteAllText("DumpError.txt",e.ToString());}
            throw;
        }
        finally
        {
            if(!studio.HasExited)
            {
                studio.StandardInput.Close();
                StudioWindows.Close(studio);
                if(!studio.WaitForExit(5000)){studio.Kill();studio.WaitForExit(5000);}
            }
            if(log.Wait(5000)) File.WriteAllText(reopen?"Reopen.log":"Studio.log",log.Result);
            studio.Close();
        }
    }

    int Joint()
    {
        var original=Snapshot();
        var scene=Path.Combine(game,ScenePath);
        var expected=JsonNode.Parse(File.ReadAllText(scene))!;
        var target=expected["objects"]!.AsArray().Single(o=>o!["id"]!.GetValue<string>()==Target)!;
        Expect(original.Count==36 && target["name"]!.GetValue<string>()=="Skipper","Unexpected starting game.");
        target["local"]![12]=-.5f;
        void VerifySaved()
        {
            var changed=original.Where(f=>Hash(Path.Combine(game,f.Key))!=f.Value).Select(f=>f.Key.Replace('\\','/')).ToArray();
            Expect(changed.SequenceEqual([ScenePath]),"Expected only the scene to change. Check "+string.Join(",",changed));
            Expect(JsonNode.DeepEquals(expected,JsonNode.Parse(File.ReadAllText(scene))),"Unrelated scene changes.");
        }
        try {
            StartShared(false);
            VerifySaved();
            string committed=Hash(scene);
            StartShared(true);
            VerifySaved();
            Expect(Hash(scene)==committed,"Reopen changed the scene.");
            Mark("Passed",new {unchanged=35,scene=committed});
            File.WriteAllText("Shared.json",JsonSerializer.Serialize(new {status="Passed",seconds=clock.Elapsed.TotalSeconds,
                checks=events.Count,files=36,unchanged=35,objects=349,scene=committed,rejected=3,
                draft=.75,incoming=.25,committed=-.5,reopened=true},pretty));
            return 0;
        }finally{studio.Dispose();}
    }

    internal static int TestSession()=>new ExternalTest().Joint();
}
