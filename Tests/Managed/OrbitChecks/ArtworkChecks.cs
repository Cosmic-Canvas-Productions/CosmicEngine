using Cosmic.Studio;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Use the generated Night Crossing project and its live audio bank.
    private static int ArtworkChecks(string project,string replacement,string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh artwork check folder.");
        Directory.CreateDirectory(output);
        string file=Path.Combine(project,"Assets","Source","Sail.gltf");
        var original=File.ReadAllBytes(file);
        return Program.Launch(["--project",project,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--check",Path.Combine(output,"Checks")],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var operations=host.ProjectPane.Operations;
            string Stamp()=>s.Tools.Status().Revision;
            void Step(int ticks)
            {
                s.Tools.Step(Stamp(),ticks);
                s.Refresh();
            }
            async Task<long> Color(string name)
            {
                await Until(()=>host.Game.Failed || host.Game.Shown.Stamp==p.State.Revision,"Missing artwork frame.");
                Require(!host.Game.Failed,"Artwork preview failed.");
                string path=Path.Combine(output,name+".png");
                using (var stream=File.Create(path)) host.Game.SaveImage(stream);
                using var image=SKBitmap.Decode(path);
                long energy=0;
                foreach (var color in image.Pixels) energy+=color.Red-color.Blue;
                return energy;
            }
            host.Dock.Show("game");
            Require(s.Ready && s.Tools.AudioStatus(Stamp()).Total==1,"Missing game or sound bank.");
            var accepted=p.Library.Digest;
            try
            {
                s.Debugger.Begin(continuous:false,reference:true);
                Step(4);
                long start=await Color("Original");
                Step(8);
                Require(p.State.LevelId==27,"Game did not cross to the second level.");
                long island=await Color("Island");
                var former=p.CaptureState(p.State.Revision).ExportArchive();
                var digest=p.WorldDigest(p.State.Revision);
                File.Copy(replacement,file,true);
                await operations.Reload(s.Token);
                Require(p.Library.Digest==accepted && p.WorldDigest(p.State.Revision)==digest &&
                    former.SequenceEqual(p.CaptureState(p.State.Revision).ExportArchive()),
                    "A preview affected the accepted library, world or checkpoint.");
                Step(1);
                long changed=await Color("Changed");
                Require(changed<island-10000,"The preview did not change the material.");
                File.WriteAllText(file,"{}");
                Exception? rejected=null;
                try { await s.Tools.ReloadAssets(Stamp(),s.Token); }
                catch (Exception problem) { rejected=problem; }
                Require(rejected!=null && p.State.Playing,"An invalid library bypassed validation or stopped the game.");
                Step(1);
                Require(await Color("After rejection")<island-10000,"Failure discarded the previous preview.");
                s.PlayStop();
                File.WriteAllBytes(file,original);
                s.Debugger.Begin(continuous:false,reference:true);
                Step(4);
                long restarted=await Color("Restarted");
                Require(Math.Abs(restarted-start)<Math.Abs(island-changed)/2,
                    "An ephemeral play preview survived Stop.");
                s.PlayStop();
                Console.WriteLine("Studio live artwork, level entry, retained mixer, checkpoint, rejection and Stop passed.");
            }
            finally { File.WriteAllBytes(file,original); }
        });
    }
}
