// Process.MainWindowHandle may identify a titleless rendering surface.
// Select only visible top-level windows owned by our child on this desktop.
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Text.Json;
using System.Runtime.InteropServices;

internal static class StudioWindows
{
    internal sealed record Window(long Handle,string Class,string Title,bool Visible,string Desktop);
    static string? known;
    delegate bool Visit(nint hwnd,nint arg);
    [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] static extern nint GetThreadDesktop(uint id);
    [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
    static extern bool GetUserObjectInformationW(nint obj,int index,StringBuilder buffer,uint bytes,out uint written);
    [DllImport("user32.dll",SetLastError=true)]
    static extern bool EnumDesktopWindows(nint desk, Visit callback, nint arg);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(nint hwnd,out uint pid);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(nint hwnd);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)]
    static extern int GetWindowTextW(nint hwnd,StringBuilder text,int capacity);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)]
    static extern int GetClassNameW(nint hwnd,StringBuilder text,int capacity);
    [DllImport("user32.dll")] static extern bool PostMessageW(nint hwnd,uint message,nuint key,nint details);

    static string Desk(uint thread)
    {
        StringBuilder text=new(128);
        return GetUserObjectInformationW(GetThreadDesktop(thread),2,text,256,out _) ? text.ToString() : "";
    }
    static List<Window> Read(Process studio)
    {
        var result=new List<Window>();
        if(studio.HasExited) return result;
        string expected=Environment.GetEnvironmentVariable("COSMIC_UIA")!;
        if(!expected.StartsWith("CosmicUia")||Desk(GetCurrentThreadId())!=expected) throw new InvalidOperationException("Private desktop required.");
        int pid=studio.Id;
        EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),(handle,_)=>{
            uint tid=GetWindowThreadProcessId(handle,out uint id);
            if(id!=pid || tid==0) return true;
            StringBuilder title=new(256),name=new(128);
            GetWindowTextW(handle,title,title.Capacity);
            GetClassNameW(handle,name,name.Capacity);
            result.Add(new Window((long)handle,name.ToString(),title.ToString(),IsWindowVisible(handle),Desk(tid)));
            return true;
        },0);
        string info=JsonSerializer.Serialize(result);
        if(known!=info)
        {
            known=info;
            studio.Refresh();
            var desktops=new HashSet<string>();
            foreach(ProcessThread t in studio.Threads) desktops.Add(Desk((uint)t.Id));
            File.AppendAllText("Windows.jsonl",JsonSerializer.Serialize(new{time=DateTime.UtcNow,expected,pid,desktops,result})+Environment.NewLine);
        }
        return result;
    }
    static Window? FindStudio(Process p)=>Read(p).FirstOrDefault(w=>w.Visible && w.Title.StartsWith("Cosmic Studio",StringComparison.Ordinal));
    internal static nint Handle(Process p)=>(nint)(FindStudio(p)?.Handle??0);
    internal static string Title(Process p)=>FindStudio(p)?.Title??"";
    internal static nint Dialog(Process p,string title)=>(nint)(Read(p).FirstOrDefault(w=>w.Visible&&w.Title==title)?.Handle??0);
    internal static bool Close(Process p)
    {
        var handle=Handle(p);
        return handle!=0 && GetWindowThreadProcessId(handle,out var pid)!=0 && pid==p.Id && PostMessageW(handle,0x10,0,0);
    }
}
