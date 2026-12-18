// Supplementary QA. Perform the accessibility actions on a new, empty desktop.
// Never switch to it. Only use the handle from the Studio process started here.
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using System.IO;
using System.Diagnostics;

internal static class Bootstrap
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct Start
    {
        public uint Size;
        public nint Reserved;
        public string Desktop;
        public nint Title;
        public uint X,Y,Width,Height,ConsoleWidth,ConsoleHeight,Fill,Flags;
        public ushort Show,ReservedSize;
        public nint Reserved2,Input,Output,Error;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct ProcessInfo
    {
        public nint Process, Thread;
        public uint Pid, Tid;
    }
    [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
    static extern nint CreateDesktopW(string name,nint device,nint mode,uint flags,uint access,nint security);
    [DllImport("user32.dll")] static extern bool CloseDesktop(nint desk);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(nint handle);
    [DllImport("kernel32.dll",SetLastError=true)]
    static extern uint WaitForSingleObject(nint handle,uint timeout);
    [DllImport("kernel32.dll",SetLastError=true)]
    static extern bool GetExitCodeProcess(nint process,out int status);
    [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
    static extern bool CreateProcessW(string exe,StringBuilder args,nint p,nint t,bool inherit,uint flags,
        nint environment,string directory,ref Start start,out ProcessInfo result);

    [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] static extern nint GetThreadDesktop(uint id);
    [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
    static extern bool GetUserObjectInformationW(nint obj,int index,StringBuilder buffer,uint bytes,out uint written);
    static string AttachedTo()
    {
        StringBuilder name=new(128);
        if (!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),2,name,256,out _))
            throw new Win32Exception();
        return name.ToString();
    }

    [MTAThread]
    static int Main(string[] args)
    {
        try
        {
            string root=Directory.GetCurrentDirectory();
            if (!File.Exists(Path.Combine(root,"Fresh","Inspect Bellwater.cmd")) ||
                !File.Exists(Path.Combine(root,"Verified.json"))) throw new InvalidOperationException("Run the ZIP check first.");
            if(args is ["--private"] && Environment.GetEnvironmentVariable("COSMIC_UIA") is {Length:>14} token &&
                token==File.ReadAllText("Desktop.txt") && token==AttachedTo())
                return File.Exists("Collaboration.txt") ? ExternalTest.TestSession() :
                    File.Exists("Mcp.json") ? ReviewMcp.Run() : ExternalTest.Run();
            if(args.Length!=0 || File.Exists("Desktop.txt")) throw new InvalidOperationException("Use a new check directory.");
            string name="CosmicUia"+Guid.NewGuid().ToString("N");
            const uint read=1, window=2, menu=4, enumerate=64, write=128;
            nint desk=CreateDesktopW(name,0,0,0,read|window|menu|enumerate|write,0);
            if(desk==0) throw new Win32Exception();
            try
            {
                File.WriteAllText("Desktop.txt",name);
                Environment.SetEnvironmentVariable("COSMIC_UIA",name);
                Start startup=new(){Size=(uint)Marshal.SizeOf<Start>(),Desktop=name};
                string exe=Environment.ProcessPath!;
                if(!CreateProcessW(exe,new StringBuilder("\""+exe+"\" --private"),0,0,false,0x08000000,
                    0,root,ref startup,out var process)) throw new Win32Exception();
                CloseHandle(process.Thread);
                try
                {
                    if(WaitForSingleObject(process.Process,250000)!=0) throw new TimeoutException("Private UIA process.");
                    if(!GetExitCodeProcess(process.Process,out int code)) throw new Win32Exception();
                    return code;
                }
                finally{CloseHandle(process.Process);}
            }
            finally{CloseDesktop(desk);}
        }
        catch(Exception ex)
        {
            File.AppendAllText("Failure.txt",ex+Environment.NewLine);
            return 1;
        }
    }
}
