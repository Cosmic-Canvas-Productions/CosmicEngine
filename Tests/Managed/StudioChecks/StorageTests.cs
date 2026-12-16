using Cosmic.Tools;
using System.IO;
using System.Text;
using System.Security.Cryptography;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void StorageTest(string directory)
    {
        if (Directory.Exists(directory)) throw new IOException("Choose a fresh test directory");
        string folder=Directory.CreateDirectory(Path.Combine(directory,"Studio & scenes Ω")).FullName;
        string path=Path.Combine(folder,"Level 01.scene.json");
        var first=Encoding.UTF8.GetBytes("""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        var second=Encoding.UTF8.GetBytes("""{"cosmicScene":1,"lastId":"2","objects":[]}""");
        var other=Encoding.UTF8.GetBytes("Written by another program");
        void Check(string file,byte[] content) =>
            Require(File.ReadAllBytes(file).SequenceEqual(content),"Unexpected scene bytes in "+file);
        void Fail(Action operation,string phrase="")
        {
            try { operation(); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or OperationCanceledException)
            {
                if (e.Message.Contains(phrase,StringComparison.OrdinalIgnoreCase)) return;
                throw;
            }
            throw new InvalidOperationException("File conflict accepted. "+phrase);
        }
        void NoLeaks()
        {
            Require(!Directory.EnumerateFiles(folder,"*.part").Any(),"A partial save survived");
            Require(!File.Exists(path+".cosmic-lock"),"Save lock survived");
        }
        var original=SceneStorage.Create(path,s=>s.Write(first));
        Require(original.Digest==Convert.ToHexString(SHA256.HashData(first)),"Bad hash");
        Require(SceneStorage.Read(path,original.Digest).Bytes.SequenceEqual(first),"Bad readback");
        Fail(()=>SceneStorage.Read(path,"tampered"),"changed");
        Fail(()=>SceneStorage.Create(path,s=>s.Write(second)));
        Fail(()=>SceneStorage.Update(original,s=>{ s.Write(second); throw new IOException("Injected"); }),"Injected");
        Fail(()=>SceneStorage.Update(original,s=>{}),"size");
        using var cancel=new CancellationTokenSource();
        Fail(()=>SceneStorage.Update(original,s=>{ s.Write(second); cancel.Cancel(); },cancel.Token));
        using (var locked=new FileStream(path,FileMode.Open,FileAccess.ReadWrite,FileShare.None))
            Fail(()=>SceneStorage.Update(original,s=>s.Write(second)));
        using (var locked=new FileStream(path+".cosmic-lock",FileMode.CreateNew,FileAccess.ReadWrite,
            FileShare.None,1,FileOptions.DeleteOnClose))
            Fail(()=>SceneStorage.Update(original,s=>s.Write(second)));
        Check(path,first);
        NoLeaks();
        var result=SceneStorage.Update(original,s=>s.Write(second));
        Require(result.Warning==null,"Simple save failed. "+result.Warning);
        Check(path,second);
        Check(result.Scene.Backup!,first);
        Fail(()=>SceneStorage.Update(original,s=>s.Write(other)),"changed");
        Check(path,second);
        File.WriteAllBytes(result.Scene.Backup!,other);
        var next=SceneStorage.Update(result.Scene,s=>s.Write(first));
        Check(result.Scene.Backup!,other);
        Check(path,first);
        Check(next.Scene.Backup!,second);
        File.WriteAllBytes(path,other);
        Fail(()=>SceneStorage.Update(next.Scene,s=>s.Write(second)),"changed");
        Check(path,other);
        NoLeaks();

        // Both editors know the same starting image. Force their writes to
        // reach publication together. At most one may win that version.
        int a=0, b=0;
        var current=SceneStorage.Read(path).Scene;
        for (int i=0;i<64;i++)
        {
            using var finish=new Barrier(2);
            var left=BitConverter.GetBytes(i*2+1);
            var right=BitConverter.GetBytes(i*2+2);
            WrittenScene? Try(byte[] bytes)
            {
                try
                {
                    return SceneStorage.Update(current,s=>
                    {
                        s.Write(bytes);
                        if (!finish.SignalAndWait(10000)) throw new TimeoutException("Publication barrier timed out");
                    });
                }
                catch (IOException) { return null; }
                catch (UnauthorizedAccessException) { return null; }
            }
            var one=Task.Run(()=>Try(left));
            var two=Try(right);
            var done=one.GetAwaiter().GetResult();
            Require((done==null)!=(two==null),"Expected a single winner");
            var win=done ?? two!;
            Require(win.Warning==null,"Race warning. "+win.Warning);
            Require(current.Digest==SceneStorage.Read(win.Scene.Backup!).Scene.Digest,"Backup is not the previous version");
            if (current.Backup!=null) Require(!File.Exists(current.Backup),"Backup rotation failed");
            Check(path,done==null ? right : left);
            if (done==null) b++; else a++;
            current=win.Scene;
            NoLeaks();
        }
        using (var stream=File.Create(Path.Combine(folder,"too big.scene.json")))
            stream.SetLength(Project.MaximumSceneBytes+1L);
        Fail(()=>SceneStorage.Read(Path.Combine(folder,"too big.scene.json")),"size");
        Console.WriteLine($"Scene publication passed. 64 conflicts ({a}+{b}), cancellation, external writers, backup rotation and bounded reads.");
    }
}
