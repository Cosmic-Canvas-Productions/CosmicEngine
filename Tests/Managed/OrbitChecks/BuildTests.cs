using Cosmic.Tools;
using Cosmic.Studio;
using System.Reflection;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task<int> ProfileTests(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new profiles fixture.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=GameWorkspace.NewStudioProject(At("Profile game"),"Shore");
        var file=At("Profile game/ProjectSettings/Windows.json");
        var valid=File.ReadAllBytes(file);
        File.WriteAllText(file,"""{"format":2,"profiles":null,"default":"future"}""");
        var health=ProjectHealth.Read(game.Root);
        Require(health.Ready && !health.Operations.Single(o=>o.Operation=="export").CanOpen &&
            health.Operations.Single(o=>o.Operation=="edit").CanOpen,"Unsupported settings should block export only.");
        File.WriteAllBytes(file,valid);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        string[] options=[Assembly.GetExecutingAssembly().Location,"--profiles-host",output,"--project",game.Root,
            "--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),"--validation",
            "--stdio","--allow-source-read","--allow-project-settings","--allow-project-export","--no-user-packages",
            "--profile",At("Private"),"--check",At("Evidence")];
        await using var a=await AgentDriver.Connect("dotnet",options,output,limit.Token);
        async Task Wait(string name)
        {
            await Until(()=>File.Exists(At(name)) || File.Exists(At("Failure.txt")),"Waiting for "+name,80);
            if (File.Exists(At("Failure.txt"))) throw new InvalidOperationException(File.ReadAllText(At("Failure.txt")));
        }
        await Wait("Draft.ready");
        var current=await a.Call("studio_build_profiles");
        var settings=GameWorkspace.ReadProfiles(game.Root);
        var next=new WindowsSettings(1,"Release",[..settings.Settings.Profiles,new("CI",true,false,0,96,null)]);
        var change=new{digest=StringOf(current,"digest"),revision=await a.Revision(),settings=next};
        await a.Call("studio_write_profiles",change,true);
        Require(settings.Digest==GameWorkspace.ReadProfiles(game.Root).Digest,"Agent overwrote a profile draft.");
        File.WriteAllText(At("Guard.ready"),"OK");
        await Wait("Apply.ready");
        var old=await a.Call("studio_export_info",new{profile="Release"});
        string revision=await a.Revision();
        Require(StringOf(old,"settingsDigest")==settings.Digest,"Wrong settings read.");
        await a.Call("studio_write_profiles",new{revision,digest="stale",settings=next},true);
        var saved=await a.Call("studio_write_profiles",new{revision,digest=settings.Digest,settings=next});
        await a.Call("studio_write_profiles",new{revision,digest=settings.Digest,settings=next},true);
        var plan=await a.Call("studio_export_info",new{profile="CI"});
        Require(StringOf(old,"sources")!=StringOf(plan,"sources"),"Build identity ignored the profile change.");
        await a.Call("studio_export_game",new{revision,profile="CI",sources=StringOf(old,"sources")},true);
        Require(Directory.GetDirectories(At("Profile game/Builds")).Length==1,"Published a stale preview.");
        var result=await a.Call("studio_export_game",new{revision,profile="CI",sources=StringOf(plan,"sources")});
        Require(StringOf(result,"profile")=="CI" && StringOf(result,"settings")==StringOf(saved,"digest") &&
            File.Exists(Path.Combine(game.Root,StringOf(result,"directory"),"Play.exe")),"Named export absent.");
        a.Save("Builds",new{current,saved,old,plan,result});
        Console.WriteLine("Passed Windows profiles, invalid settings, staged size rejection, stale plan, local and MCP export.");
        return 0;
    }
    private static async Task WithBuildProfiles(StudioWindow host,string output)
    {
        string At(string name)=>Path.Combine(output,name);
        try
        {
            var s=host.Session;
            var panel=host.Builds;
            var game=s.Game!;
            host.Invoke("profiles");
            await Until(()=>panel.File!=null && !panel.Busy,"Settings did not load.");
            await Flush();
            Require(!panel.Dirty && panel.File!.Settings.Default=="Windows","Unexpected settings state.");
            await panel.Review();
            Require(panel.Plan?.Problem?.Contains("camera")==true,"Camera preflight missing.");
            host.Scene.SetCamera(new(new(3,2,6),new(0,.2f,0),System.Numerics.Vector3.UnitY,.84f));
            host.Invoke("scene.camera");
            host.Invoke("scene.light");
            s.Tools.CreateBatch(s.Tools.Status().Revision,[new("Shore",Components:new(new("1",["4"]),null,null))]);
            s.Refresh();
            panel.Clone();
            panel.Name.Text="QA";
            panel.Saved.IsChecked=true;
            panel.Active.IsChecked=true;
            panel.Maximum.Text="1";
            await panel.Apply();
            await panel.Review();
            Require(panel.Plan?.Problem?.StartsWith("Save")==true,"Unsaved scene skipped.");
            await s.Save();
            await panel.Review();
            Require(panel.Plan is {Problem:null,Profile.Name:"QA"},"Profile selection failed. "+panel.Plan?.Problem);
            try {await panel.Export();throw new Exception("Staged output exceeded the limit.");}
            catch(InvalidDataException e) when (e.Message.Contains("allows 1 MiB")) {File.WriteAllText(At("Size.txt"),e.Message);}
            string home=Path.Combine(game.Root,"Builds");
            Require(!Directory.Exists(home) || !Directory.EnumerateFileSystemEntries(home).Any(),"Rejected output left a publishable build.");
            panel.Maximum.Text="96";
            panel.Audio.IsChecked=true;
            await panel.Apply();await panel.Review();
            Require(panel.Plan?.Problem?.Contains("sound bank")==true,"Missing audio accepted.");
            panel.Audio.IsChecked=false;
            panel.Stream.IsChecked=true;
            await panel.Apply();await panel.Review();
            Require(panel.Plan?.Problem?.Contains("Indexed")==true,"Invalid streaming accepted.");
            panel.Stream.IsChecked=false;
            panel.VerifyStartup.IsChecked=true;
            await panel.Apply();await panel.Review();
            Require(panel.Plan is {Problem:null,Profile.VerifyStartup:true} && panel.VerifyStartup.IsChecked==true,
                "Startup verification was lost when the profile was saved.");
            await Flush();
            StudioWindow.Capture(host.Shell,At("Settings.png"));
            await panel.Export();
            Require(Directory.EnumerateDirectories(home).Count()==1,"Named Windows export missing.");
            panel.Minimum.Text="2";
            Require(panel.Dirty,"Draft missing.");
            File.WriteAllText(At("Draft.ready"),"OK");
            await Until(()=>File.Exists(At("Guard.ready")),"No draft response.");
            panel.Minimum.Text="0";
            await panel.Apply();
            File.WriteAllText(At("Apply.ready"),"OK");
        }
        catch(Exception e)
        {
            File.WriteAllText(At("Failure.txt"),e.ToString());
            throw;
        }
    }
}
