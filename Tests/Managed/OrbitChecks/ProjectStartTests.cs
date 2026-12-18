using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Cosmic.Studio;
using System.Text.Json;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static void PressButton(Button button)
    {
        Require(button.IsEffectivelyEnabled && button.IsEffectivelyVisible,"Unavailable control "+button.Content);
        button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
    }
    private static async Task StartGame(ProjectStart start,string parent,string name,bool approximate,string shots,int resolution=512)
    {
        start.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyDownEvent,Source=start,Key=Key.N,KeyModifiers=KeyModifiers.Control});
        start.ProjectName.Text=name;
        start.Destination.Text=parent;
        start.Approximation.IsChecked=approximate;
        start.Textures.SelectedItem=resolution;
        await Flush();
        StudioWindow.Capture(start.Shell,Path.Combine(shots,"Create.png"));
        PressButton(start.Create);
        await Until(()=>!start.Busy,"New project did not complete.");
        Require(start.Report is {Ready:true} && start.Report.Name==name,start.Error ?? "New project inspection failed.");
        await Flush();
        StudioWindow.Capture(start.Shell,Path.Combine(shots,"Ready.png"));
        start.View!.Show("Assets");
        await Until(()=>start.View.Rows.ItemCount>=9,"No editable primitives.");
        start.View.Filter.Text="Porcelain";
        await Until(()=>start.View.Rows.ItemCount==1,"Asset filter failed.");
        await Flush();
        StudioWindow.Capture(start.Shell,Path.Combine(shots,"Filter.png"));
        start.View.Show("Overview");
        PressButton(start.OpenButton);
        await Until(()=>!start.Busy,"No open response.");
        if (start.Error!=null) throw new InvalidOperationException(start.Error);
    }

    private static int NewProjectUI(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new startup folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        InspectUntrusted(At("Metadata"));
        string unfamiliar=At("Metadata/ReadOnly");
        string fingerprint=ProjectProof(unfamiliar);
        int result=Program.Start(["--inspect",unfamiliar,"--profile",At("Profile"),"--raster","--validation"],async start=>
        {
            await Flush();
            Require(start.Report is {Ready:false} && !start.OpenButton.IsEnabled && !start.UpgradeButton.IsVisible,
                "Invalid opening controls.");
            StudioWindow.Capture(start.Shell,At("Incompatible.png"));
            start.View!.Show("Issues");
            await Until(()=>start.View.Rows.ItemCount>0,"No incompatibility diagnostics.");
            StudioWindow.Capture(start.Shell,At("Issues.png"));
            await StartGame(start,output,"Aster",true,output);
        },async host=>
        {
            var s=host.Session;
            Require(s.Ready && s.Project.State.Count==0 && s.Assets.Count==9 && s.Game?.Name=="Aster" && s.Game.Last?.Succeeded==true,
                "Incorrect trusted game, assets or compilation.");
            Require(ProjectProof(unfamiliar)==fingerprint,"Opening a second game changed the inspected input.");
            File.WriteAllText(At("Open.json"),JsonSerializer.Serialize(new{fingerprint,s.Title,s.ActiveCode,s.Ready,
                objects=s.Project.State.Count,assets=s.Assets.Count},Json));
            await Flush();
        },At("Evidence"));
        Require(result==0 && File.Exists(At("Open.json")),"Startup or session transition failed.");
        Console.WriteLine("Passed read-only desktop, project creation, inventory and opening.");
        return 0;
    }
}
