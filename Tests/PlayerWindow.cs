// Test harness for an exported Player. Run the actual process on a private
// desktop without switching desktops, sending input or inheriting handles.
using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

public static class PlayerWindowCheck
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

    [DllImport("kernel32.dll",SetLastError=true)]
    static extern bool TerminateProcess(nint process,uint status);

    public static int Run(string build,string output,string[] arguments)
    {
        string exe=Path.GetFullPath(Path.Combine(build,"Play.exe"));
        var command=new StringBuilder().Append('"').Append(exe).Append('"');
        foreach (var argument in arguments)
        {
            if (argument.Contains('"') || argument.EndsWith("\\") || argument.Contains('\0'))
                throw new ArgumentException("Expected a file name or simple test argument.");
            command.Append(" \"").Append(argument).Append('"');
        }
        const uint read=1,window=2,menu=4,enumerate=64,write=128;
        var name="CosmicPlayer"+Guid.NewGuid().ToString("N");
        nint desktop=CreateDesktopW(name,0,0,0,read|window|menu|enumerate|write,0);
        if (desktop==0) throw new Win32Exception();
        try
        {
            Start start=new(){Size=(uint)Marshal.SizeOf<Start>(),Desktop=name};
            if (!CreateProcessW(exe,command,0,0,false,0x08000000,0,Path.GetFullPath(output),ref start,out var child))
                throw new Win32Exception();
            CloseHandle(child.Thread);
            try
            {
                uint status=WaitForSingleObject(child.Process,120000);
                if (status==258)
                {
                    if (!TerminateProcess(child.Process,1)) throw new Win32Exception();
                    WaitForSingleObject(child.Process,10000);
                    throw new TimeoutException("Player did not exit after its scripted quit.");
                }
                if (status!=0 || !GetExitCodeProcess(child.Process,out int code)) throw new Win32Exception();
                return code;
            }
            finally { CloseHandle(child.Process); }
        }
        finally { CloseDesktop(desktop); }
    }
}
