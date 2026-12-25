using Avalonia.Controls;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using Cosmic.Tools.Packages;
using System.Reflection;
using System.Text.Json;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static async Task<int> AudioProject(string output)
    {
        if (Path.Exists(output)) throw new IOException("Please use a new audio check folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        string project=At("Comms");
        GameWorkspace.NewStudioProject(project,"Operations",chartDensity:0);
        var scripts=Directory.CreateDirectory(Path.Combine(project,"Scripts")).FullName;
        File.WriteAllText(Path.Combine(scripts,"Announcer.cs"),"""
            using Cosmic;
            [Script(9469)]
            public sealed class Announcer : Behaviour
            {
                [Expose(7,Asset=AssetKind.Sound)] public AssetReference Docking;
            }
            """);
        const string feature="org.freight.dialogue";
        var store=new PackageStore(project,At("Profile"));
        string package=store.Embedded(feature);
        string folder=Directory.CreateDirectory(Path.Combine(package,"Assets","Audio","de-DE")).FullName;
        const string relative="Packages/"+feature+"/Assets/Audio/de-DE/Docking.wav";
        string packaged=Cosmic.TestAssets.SilentWave.Write(Path.Combine(folder,"Docking.wav"),48000);
        File.WriteAllText(Path.Combine(package,"package.json"),JsonSerializer.Serialize(new
        {
            format=1,id=feature,version="1.0.0",title="Docking",license="MIT",
            description="Docking dialogue.",dependencies=new Dictionary<string,string>(),permissions=Array.Empty<string>()
        },Json));
        var plan=await store.Add(new(feature,"1.0.0",new(SourceKind.Embedded,feature)));
        store.Apply(plan,plan.Token);
        var incoming=Directory.CreateDirectory(Path.Combine(project,"Incoming")).FullName;
        Cosmic.TestAssets.SilentWave.Write(Path.Combine(incoming,"Door.wav"),2479);
        Cosmic.TestAssets.SilentWave.Write(Path.Combine(incoming,"Replacement.wav"),2773);

        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        string[] options=[Assembly.GetExecutingAssembly().Location,"--audio-project-host",output,"--project",project,
            "--trust-project","--raster","--cache",At("Cache"),"--stdio","--allow-audio-imports","--no-user-packages",
            "--profile",At("Profile"),"--check",At("Evidence")];
        await using var a=await AgentDriver.Connect("dotnet",options,output,limit.Token);
        await Until(()=>File.Exists(At("Ready")) || File.Exists(At("Failure.txt")),"Audio UI check timed out.",200);
        if (File.Exists(At("Failure.txt"))) throw new InvalidOperationException(File.ReadAllText(At("Failure.txt")));
        string revision=await a.Revision();
        int last=(await a.State()).GetProperty("assetCount").GetInt32()-1;
        var sound=(await a.Call("scene_assets",new{offset=last})).GetProperty("assets")[0];
        Require(StringOf(sound,"kind")=="sound" && StringOf(sound,"id")=="96","Missing sound from the scene asset catalogue.");
        string id=File.ReadAllText(At("Ready"));
        var users=await a.Call("scene_asset_users",new{kind="sound",id="96"});
        Require(users.GetProperty("objects")[0].GetString()==id,"The inspector assignment was lost.");
        await a.Call("studio_assign",new{revision,id,kind="sound",target="739",script="9469",field=7},true);
        var cleared=await a.Call("studio_assign",new{revision,id,kind="sound",target="0",script="9469",field=7});
        var restored=await a.Call("studio_assign",new{revision=StringOf(cleared,"revision"),id,kind="sound",target="96",
            script="9469",field=7});
        revision=StringOf(restored,"revision");
        var first=await a.Call("studio_audio_sources",new{revision});
        var clip=first.GetProperty("clips").EnumerateArray().Single();
        Require(StringOf(clip,"file")==relative && StringOf(clip,"id")=="96" && StringOf(clip,"storage")=="mapped" &&
                first.GetProperty("voices").GetUInt32()==48 && !Directory.EnumerateFiles(Path.Combine(project,"Assets","Audio","Sources"),"*.wav").Any(),
                "The package, ID, voice count or storage choice was lost.");
        var version=first.GetProperty("revision");
        var sourceRevision=StringOf(version,"source");
        var clips=new[]{new{id="auto",name="Door",file="Door.wav",storage="resident"}};
        var replace=new[]{new{id="96",name="Docking (local)",file="Replacement.wav",storage="mapped"}};
        await a.Call("studio_review_audio",new{revision,clips,replace,sourceRevision="stale",update=true},true);
        var review=await a.Call("studio_review_audio",new{revision,clips,replace,sourceRevision,update=true});
        Require(review.GetProperty("total").GetInt32()==2 && review.GetProperty("mappedBytes").GetInt64()==2773*4 &&
                review.GetProperty("residentBytes").GetInt64()==2479*4,"Storage review disagrees with WAVE data.");
        var apply=new{revision,clips,replace,sourceRevision,update=true,fingerprint=StringOf(review,"fingerprint")};
        var changed=await a.Call("studio_import_audio",apply);
        await a.Call("studio_import_audio",apply,true);
        revision=StringOf(changed,"revision");
        var edit=new[]{new{id="96",name="Docking",storage="auto"}};
        string[] retire=["1"];
        clips=[];
        var retireReview=await a.Call("studio_review_audio",new{revision,clips,edit,retire,update=true});
        var retired=await a.Call("studio_import_audio",new{revision,clips,edit,retire,update=true,
            fingerprint=StringOf(retireReview,"fingerprint")});
        var status=await a.Call("studio_audio_sources",new{revision=StringOf(retired,"revision")});
        Require(status.GetProperty("totalClips").GetInt32()==1 && status.GetProperty("retired")[0].GetString()=="1" &&
                StringOf(status.GetProperty("revision"),"loaded")==StringOf(retired,"fileHash") &&
                StringOf(status.GetProperty("clips")[0],"name")=="Docking" && new FileInfo(packaged).Length==96044,
                "Live update, retirement or embedded source protection failed.");
        a.Save("Audio",status);
        Console.WriteLine("Studio audio passed package selection, settings, live review, source revision checks, replacement and retirement.");
        return 0;
    }

    private static async Task WithAudioManager(StudioWindow host,string output)
    {
        string At(string name)=>Path.Combine(output,name);
        try
        {
            Require(host.Session.Ready,"Game not ready. "+host.Session.CompilerOutput);
            var clips=Enumerable.Range(1,257).Select(i=>new WaveSource((ulong)i,$"Dialogue {i:D3}",
                Path.Combine(host.Session.Game!.Root,"Incoming","Door.wav")) { Storage=SoundStorage.Auto }).ToArray();
            Task work=host.ProjectPane.ImportAudio(clips,96);
            async Task<Window> Dialog(Window owner,string title)
            {
                Window? result=null;
                await Until(()=>work.IsCompleted || (result=owner.OwnedWindows.SingleOrDefault(x=>x.Title==title))!=null,
                    "No dialog for "+title,55);
                if (result==null) { await work; throw new InvalidOperationException("No dialog for "+title); }
                await Flush();
                return result;
            }
            static void Click(Window window,string text)=>
                PressButton(window.GetVisualDescendants().OfType<Button>().Single(x=>x.Content as string==text));
            var large=await Dialog(host,"Review sound bank");
            var records=large.GetVisualDescendants().OfType<ListBox>().Single(x=>x.Name=="SoundReviewList");
            Require(records.ItemCount==257,"The dialogue review was capped.");
            large.GetVisualDescendants().OfType<TextBox>().Single(x=>x.Name=="SoundReviewFilter").Text="#257";
            await Flush();
            Require(records.ItemCount==1 && records.Items[0] is SourceSound {Id:"257"},"Cannot inspect the final clip.");
            StudioWindow.Capture((Control)large.Content!,At("Dialogue.png"));
            Click(large,"Cancel");
            await work;
            Require(host.Session.Project.Sounds==null,"Cancelling a large review installed the bank.");
            work=host.ProjectPane.ImportAudio();
            var manager=await Dialog(host,"Manage game audio");
            Click(manager,"Add from package");
            await Flush();
            Click(manager,"Edit clip…");
            var editor=await Dialog(manager,"Sound clip");
            editor.GetVisualDescendants().OfType<TextBox>().Single(x=>x.Text=="1").Text="96";
            editor.GetVisualDescendants().OfType<ComboBox>().Single().SelectedIndex=1;
            Click(editor,"Apply");
            await Flush();
            manager.GetVisualDescendants().OfType<TextBox>().Single(x=>x.Text=="32").Text="48";
            await Flush();
            StudioWindow.Capture((Control)manager.Content!,At("Manager.png"));
            var problem=manager.GetVisualDescendants().OfType<TextBlock>().Single(x=>x.Name=="AudioIssue").Text;
            Require(string.IsNullOrWhiteSpace(problem),"Sound manager issue. "+problem);
            Click(manager,"Review bank…");
            var review=await Dialog(manager,"Review sound bank");
            StudioWindow.Capture((Control)review.Content!,At("Review.png"));
            Click(review,"Install audio");
            await work.WaitAsync(TimeSpan.FromSeconds(60));
            Require(host.Session.Project.Sounds?.Clips.Single().Storage==SoundStorage.Mapped,"No live mapped sound.");
            var s=host.Session;
            s.Tools.CreateBatch(s.Tools.Status().Revision,[new("Control room",Scripts:["9469"])]);
            s.Refresh();
            ulong owner=s.Project.At(s.State.Count-1).Id;
            s.Select(owner);
            host.Dock.Show("inspector");
            host.Dock.Show("project");
            var browser=host.ProjectPane;
            browser.Browse(Shelf.Sounds);
            browser.Search.Text="t:sound #96";
            await Flush();
            var tile=browser.Matches.Single();
            var slot=host.Inspector.Slots.Single(x=>x.Kind==RefKind.Sound);
            Require(tile.Asset is { Kind:AssetKind.Sound,Id:96 } && slot.Field==7 && slot.Script==9469,
                "The typed sound was missing from Project or Inspector.");
            s.Edits.Assign(slot,s.Edits.Compatible(slot).Single(item=>item.Id==96));
            await Flush();
            var detail=browser.Details(browser.Matches.Single());
            await Flush();
            Require(detail.Entries.Count==1,"The Project browser lost a sound dependency.");
            detail.Close();
            StudioWindow.Capture(host.Shell,At("Inspector.png"));
            File.WriteAllText(At("Ready"),owner.ToString());
        }
        catch (Exception e)
        {
            File.WriteAllText(At("Failure.txt"),e.ToString());
            throw;
        }
    }
}
