// An out-of-process Windows UI Automation client. This program has no Cosmic or
// Avalonia references and exercises the unmodified executable from a clean ZIP.
using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Windows.Automation;
using System.Security.Cryptography;

internal sealed partial class ExternalTest
{
    readonly Stopwatch clock=Stopwatch.StartNew();
    readonly List<object> events=[];
    readonly Process studio=new();
    readonly string game=Path.GetFullPath("Fresh/Bellwater");
    readonly JsonSerializerOptions pretty=new(){WriteIndented=true};
    const string Play="Play or Stop  F5", Pause="Pause or resume  F7", Step="Step one tick  F6";

    internal static int Run()=>new ExternalTest().Check();
    void Mark(string action,object? proof=null)
    {
        events.Add(new {seconds=clock.Elapsed.TotalSeconds,action,proof});
        File.WriteAllText("Transcript.json",JsonSerializer.Serialize(events,pretty));
    }
    static string Hash(string path)
    {
        using var file=File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(file));
    }
    Dictionary<string,string> Snapshot()=>Directory.EnumerateFiles(game,"*",SearchOption.AllDirectories)
        .ToDictionary(f=>Path.GetRelativePath(game,f),Hash,StringComparer.OrdinalIgnoreCase);
    void Verify(Dictionary<string,string> original,bool inspectOnly)
    {
        if(inspectOnly && Snapshot().Count!=original.Count) throw new InvalidDataException("Inspection wrote project files.");
        foreach(var (path,hash) in original)
        {
            if(Hash(Path.Combine(game,path))!=hash) throw new InvalidDataException("Changed source "+path);
        }
        Mark(inspectOnly?"Read-only inspection preserved all files":"Authored files unchanged on exit",original.Count);
    }
    AutomationElement Wait(string name,ControlType type,bool enabled=true,int seconds=25,string? title=null)
    {
        Stopwatch timer=Stopwatch.StartNew();
        string last="";
        var condition=new AndCondition(
            new PropertyCondition(AutomationElement.ControlTypeProperty,type),
            new PropertyCondition(AutomationElement.NameProperty,name));
        do
        {
            if(studio.HasExited) throw new InvalidOperationException("Studio closed "+studio.ExitCode);
            studio.Refresh();
            try
            {
                if(StudioWindows.Handle(studio)!=0 && StudioWindows.Title(studio).StartsWith("Cosmic Studio",StringComparison.Ordinal)
                    && (title==null || StudioWindows.Title(studio).Contains(title,StringComparison.Ordinal)))
                {
                    var app=AutomationElement.FromHandle(StudioWindows.Handle(studio));
                    if(app.Current.ProcessId!=studio.Id) throw new InvalidDataException("Wrong process.");
                    var match=app.FindFirst(TreeScope.Descendants,condition);
                    if(match!=null)
                    {
                        var state=match.Current;
                        if(state.ProcessId!=studio.Id) throw new InvalidDataException("Foreign child.");
                        if(state.IsEnabled==enabled)
                        {
                            var rect=state.BoundingRectangle;
                            Mark("Observed "+name,new {window=StudioWindows.Title(studio),enabled,state.IsOffscreen,
                                x=rect.X,y=rect.Y,width=rect.Width,height=rect.Height});
                            return match;
                        }
                        last=state.Name+" enabled="+state.IsEnabled;
                    }
                }
            }
            catch(ElementNotAvailableException){ }
            Thread.Sleep(180);
        }while(timer.Elapsed.TotalSeconds<seconds);
        Dump();
        throw new TimeoutException("Awaiting "+name+" "+last+" in "+StudioWindows.Title(studio));
    }
    void Dump()
    {
        if(studio.HasExited || StudioWindows.Handle(studio)==0) return;
        var app=AutomationElement.FromHandle(StudioWindows.Handle(studio));
        if(app.Current.ProcessId!=studio.Id) return;
        var elements=app.FindAll(TreeScope.Descendants,Condition.TrueCondition);
        var names=new List<object>();
        foreach(AutomationElement entry in elements)
        {
            var c=entry.Current;
            if(c.ProcessId==studio.Id && !string.IsNullOrEmpty(c.Name)) names.Add(new {kind=c.ControlType.ProgrammaticName,c.Name,c.IsEnabled});
            if(names.Count>=450) break;
        }
        File.WriteAllText("Controls.json",JsonSerializer.Serialize(names,pretty));
    }
    AutomationElement Button(string name,bool enabled=true,int seconds=25,string? title=null)=>
        Wait(name,ControlType.Button,enabled,seconds,title);
    void Invoke(AutomationElement element)
    {
        var c=element.Current;
        if(!c.IsEnabled || c.ProcessId!=studio.Id || c.ControlType!=ControlType.Button ||
            c.IsOffscreen || c.BoundingRectangle.IsEmpty) throw new InvalidDataException("Unusable control "+c.Name);
        string name=c.Name;
        ((InvokePattern)element.GetCurrentPattern(InvokePattern.Pattern)).Invoke();
        Mark("Invoked "+name);
    }
    void Mode(string text)=>Wait(text,ControlType.Text,title:"Bellwater");

    int Check()
    {
        var original=Snapshot();
        var exe=Path.GetFullPath("Fresh/Studio/bin/Cosmic.Studio/release/Cosmic.Studio.exe");
        var profile=Path.GetFullPath("Isolated profile");
        if(original.Count!=36 || Path.Exists(profile)) throw new InvalidDataException("Expected fresh extraction.");
        studio.StartInfo=new(exe)
        {
            UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=Path.GetFullPath("Fresh"),RedirectStandardError=true,
            ArgumentList={"--inspect",game,"--raster","--profile",profile,"--no-user-packages","--validation"}
        };
        Mark("Verified clean game and isolated Windows desktop",new {files=original.Count,studioSha256=Hash(exe)});
        if(!studio.Start()) throw new InvalidOperationException("Launch failed.");
        var log=studio.StandardError.ReadToEndAsync();
        try
        {
            var open=Button("Open trusted project",title:"Read-only inspection");
            Button("Load recognized data with game compilation and optional tools disabled.");
            Verify(original,true);
            Invoke(open);
            var play=Button(Play,seconds:90,title:"Bellwater");
            Button(Pause,false);
            Button(Step,false);
            Mode("Edit");
            Invoke(play);
            Mode("Playing");
            Button(Step);
            Invoke(Button(Pause));
            Mode("Paused");
            Invoke(Button(Step));
            Thread.Sleep(300);
            Mode("Paused");
            Invoke(Button(Pause));
            Mode("Playing");
            Invoke(Button(Play));
            Mode("Edit");
            Button(Step,false);
            Button(Pause,false);
            if(!StudioWindows.Close(studio) || !studio.WaitForExit(20000)) throw new TimeoutException("Studio did not close.");
            if(studio.ExitCode!=0) throw new InvalidOperationException("Editor exit "+studio.ExitCode);
            Mark("Closed Studio",studio.ExitCode);
            Verify(original,false);
            if(!Path.Exists(Path.Combine(profile,"RecentProjects.json"))) throw new InvalidDataException("No local history.");
            Mark("Passed");
            return 0;
        }
        finally
        {
            if(!studio.HasExited)
            {
                StudioWindows.Close(studio);
                if(!studio.WaitForExit(12000)) {studio.Kill();studio.WaitForExit(5000);}
            }
            if(log.Wait(5000)) File.WriteAllText("Studio.log",log.Result);
            studio.Dispose();
        }
    }
}
