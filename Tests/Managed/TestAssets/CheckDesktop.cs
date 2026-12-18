using System.ComponentModel;
using System.Runtime.InteropServices;

namespace Cosmic.TestAssets;

// Opt-in, test executables only. Give a GUI verification thread its own
// empty Windows desktop so desktop shortcuts, taskbar minimization and
// real user input cannot affect the test or be intercepted by its windows.
// No desktop switch, input injection, credentials or extra station rights.
internal static partial class CheckDesktop
{
    [LibraryImport("user32.dll",StringMarshalling=StringMarshalling.Utf16,SetLastError=true)]
    private static partial nint CreateDesktopW(string name,nint device,nint settings,uint flags,uint access,nint security);
    [LibraryImport("user32.dll",SetLastError=true)]
    private static partial int SetThreadDesktop(nint desktop);
    [LibraryImport("user32.dll",SetLastError=true)]
    private static partial int CloseDesktop(nint desktop);

    internal static int Run(Func<int> check,bool separateByDefault=false)
    {
        string? desktop=Environment.GetEnvironmentVariable("COSMIC_CHECK_DESKTOP");
        if (desktop!="separate" && !(separateByDefault && string.IsNullOrEmpty(desktop))) return check();
        const uint read=1,window=2,menu=4,enumerate=64,write=128;
        var desk=CreateDesktopW("CosmicTest"+Guid.NewGuid().ToString("N"),0,0,0,read|window|menu|enumerate|write,0);
        if (desk==0) throw new Win32Exception(Marshal.GetLastPInvokeError(),"Could not create the Windows test desktop.");
        try
        {
            int code=1;
            Exception? failure=null;
            var thread=new Thread(()=>
            {
                try
                {
                    if (SetThreadDesktop(desk)==0)
                        throw new Win32Exception(Marshal.GetLastPInvokeError(),"Could not attach the Studio test thread.");
                    Console.Error.WriteLine("Running UI checks on a separate Windows desktop.");
                    code=check();
                }
                catch (Exception e) {failure=e;}
            });
            thread.SetApartmentState(ApartmentState.STA);
            thread.Start();
            thread.Join();
            if (failure!=null) throw new InvalidOperationException("Windows desktop check failed.",failure);
            return code;
        }
        finally
        {
            if (CloseDesktop(desk)==0) Console.Error.WriteLine(new Win32Exception(Marshal.GetLastPInvokeError()));
        }
    }
}
