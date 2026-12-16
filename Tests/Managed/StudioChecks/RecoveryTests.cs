using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Text;
using System.Diagnostics;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static Options RecoveryOptions(string folder)=>new(Path.Combine(folder,"Start.scene.json"),
        Path.Combine(folder,"Catalog.json"),null,null,false,null,folder,null,null,false,false,false);

    private static void RecoveryChild(string folder)
    {
        // Exit without disposing the store. Only the OS can release the
        // live marker. This child never loads any GPU or game code.
        var store=new RecoveryStore(RecoveryOptions(folder));
        for (int i=1;i<=5;i++)
            store.Write(s=>s.Write(Encoding.UTF8.GetBytes($"Recovered version {i}")),default);
        using var incomplete=File.Create(Path.Combine(store.Folder,"unfinished.part"));
        incomplete.Write("prefix"u8);
        GC.KeepAlive(store);
        Environment.Exit(91);
    }

    // A real recovery name adds over 170 characters to the user's save folder.
    // Test the native file boundary under the actual Studio checks app host.
    private static void DeepRecovery(string folder)
    {
        using var recovery=new RecoveryStore(RecoveryOptions(Path.Combine(folder,new string('d',96))));
        var item=recovery.Write(s=>s.Write("""{"cosmicScene":1,"lastId":"0","objects":[]}"""u8),default);
        Require(item.FileName.Length>260,"Recovery path must exceed the legacy Windows limit");
        using var project=new Project(item.FileName);
        Require(project.State.Count==0,"Bad recovery contents");
        string copy=item.FileName+".copy.json";
        project.SaveNew(project.State.Revision,copy);
        using var reopened=new Project(copy);
        Require(reopened.State.Count==0,"Deep native save did not round trip");
        project.Create(project.State.Revision,"Keep original");
        try { project.SaveNew(project.State.Revision,copy); throw new Exception("Deep save overwrote a scene"); }
        catch (InvalidOperationException) { }
        using var original=new Project(copy);
        Require(original.State.Count==0 && !Directory.EnumerateFiles(recovery.Folder,"*.saving-*").Any(),
            "Failed deep save changed the original or leaked staging files");
        recovery.Clear();
        Console.WriteLine($"Recovery read, save and collision passed at {item.FileName.Length} characters.");
    }

    private static void RecoveryTest(string bin,string directory)
    {
        if (Directory.Exists(directory)) throw new IOException("Use a fresh recovery test directory");
        string folder=Directory.CreateDirectory(Path.Combine(directory,"Check & recover Ω")).FullName;
        DeepRecovery(folder);
        var options=RecoveryOptions(folder);
        var schedule=new RecoverySchedule();
        bool Dirty(int i,long time)=>schedule.Update(((ulong)i,2),time);
        Require(!Dirty(1,0) && !Dirty(1,1799) && Dirty(1,1800),"Initial recovery debounce");
        schedule.Captured((1,2));
        for (int i=0;i<100000;i++) Require(!Dirty(1,1801+i),"Unchanged edit recaptured");
        schedule.Reset();
        for (int i=0;i<200;i++) Require(!Dirty(i,100*i),"Edits were not coalesced");
        Require(Dirty(200,20000),"Continuous edits starved recovery");
        schedule.Retry(20000,5000);
        Require(!Dirty(200,24999) && Dirty(200,25000),"Unexpected retry timing");

        using var observer=new RecoveryStore(options);
        Require(observer.Latest(default)==null && !Directory.Exists(observer.Folder),"Idle startup created files");
        using var alive=new RecoveryStore(options);
        alive.Write(s=>s.Write("Unsaved work"u8),default);
        Require(observer.Latest(default)==null,"Another live window exposed its recovery data");
        using var process=Process.Start(new ProcessStartInfo(Path.Combine(bin,"Cosmic.StudioChecks",Cosmic.Tools.GameWorkspace.HostConfiguration,
            "Cosmic.StudioChecks.exe"))
        {
            UseShellExecute=false, CreateNoWindow=true, ArgumentList={"--recovery-child",folder}
        }) ?? throw new InvalidOperationException("Failed to start recovery child");
        Require(process.WaitForExit(30000) && process.ExitCode==91,"Recovery child did not exit as expected");
        Require(Directory.GetFiles(observer.Folder,"*.scene.json").Length==3,"Checkpoints not rotated");
        string Read(DiskScene item)=>Encoding.UTF8.GetString(SceneStorage.Read(item.FileName,item.Digest).Bytes);
        var last=observer.Latest(default) ?? throw new InvalidOperationException("Missing interrupted session");
        Require(Read(last)=="Recovered version 5","Latest checkpoint lost");
        File.WriteAllText(last.FileName,"Truncated");
        var fallback=observer.Latest(default) ?? throw new InvalidOperationException("Missing earlier checkpoint");
        Require(Read(fallback)=="Recovered version 4","Corrupt newest checkpoint did not fall back");
        using var other=new RecoveryStore(options with { Scene=Path.Combine(directory,"Other.scene.json") });
        Require(other.Latest(default)==null,"Different scenes shared recovery");
        using var cancel=new CancellationTokenSource();
        cancel.Cancel();
        try { alive.Write(s=>s.Write("never"u8),cancel.Token); throw new InvalidOperationException("Ignored cancellation"); }
        catch (OperationCanceledException) { }
        alive.Clear();
        Require(Directory.GetFiles(observer.Folder,"*.scene.json").Length==2 &&
                File.Exists(last.FileName) && File.Exists(fallback.FileName),"Clean close erased another window's snapshots");
        Console.WriteLine("Recovery passed. Interrupted process, two checkpoints, corrupt newest file, separate live window, cancellation, project identity, debounce and sustained edits.");
    }
}
