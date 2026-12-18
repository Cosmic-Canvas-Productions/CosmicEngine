using System.Diagnostics;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task<object> TestActions(StudioWindow host,string game,string folder)
    {
        var profiles=host.Actions;
        var s=host.Session;
        var tools=host.Extensions;
        const string id="extension.workshop.recenter";
        var command=host.Commands[id];
        var key=command.Key;
        var play=host.Play.TranslatePoint(default,host);
        profiles.Duplicate("Authoring");
        profiles.Assign(command,"Ctrl+Alt+L","Ctrl+Alt+F9");
        try {profiles.Assign(command,"F5");throw new Exception("Stolen Play key.");}
        catch (InvalidOperationException e) when (e.Message.Contains("conflict")) {}
        Require(profiles.Lookup(Key.F5,KeyModifiers.None,"Scene")?.Id=="play","Play key changed.");
        var file=Path.Combine(folder,"Shortcuts.keys.json");
        profiles.Export(file);
        profiles.Use("Studio");
        Require(profiles.Lookup(Key.L,KeyModifiers.Control|KeyModifiers.Alt,"Global")==null,"Shortcut leaked between profiles.");
        profiles.Import(file,"Local copy");
        profiles.Customize(p=>p.Menus.Add("Level tools",[new(key),new("Studio|undo",Section:"History")]));
        profiles.Pin(command,null,false);
        profiles.Pin(host.Commands["scene.home"],"scene",true);
        s.Select(13);
        var source=Path.Combine(game,"Editor","Composition.cs");
        var old=File.ReadAllText(source);
        var first=new Invocation(command,host.Origin("hierarchy"));
        File.WriteAllText(source,old.Replace("Center on parent","Raise selected")
            .Replace("selection.Objects[^1].Id,Vector3.Zero","selection.Objects[^1].Id,selection.Objects[^1].Position+new Vector3(0,.5f,0)"));
        await Until(()=>!tools.Busy && host.Commands[id].Title=="Raise selected","Missing updated action.");
        try {host.Run(first);throw new Exception("Ran a stale provider.");}
        catch (InvalidOperationException e) when (e.Message.Contains("command changed")) {}
        var replacement=new Invocation(host.Commands[id],host.Origin("hierarchy"));
        s.Select(11);
        try {host.Run(replacement);throw new Exception("Redirected a stale command.");}
        catch (InvalidOperationException e) when (e.Message.Contains("target changed")) {}
        s.Select(13);
        var y=s.Project.Find(13).Local.M42;
        void Verify(string origin)
        {
            Require(s.Project.Find(13).Local.M42==y+.5f,"Wrong "+origin+" target.");
            host.Invoke("undo");
            Require(s.Project.Find(13).Local.M42==y,"Wrong undo after "+origin);
        }
        host.Tree.List.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyDownEvent,Source=host.Tree.List,
            Key=Key.L,KeyModifiers=KeyModifiers.Control|KeyModifiers.Alt});
        Verify("shortcut");
        var menu=host.SelectionMenu("hierarchy",true);
        menu.Items.OfType<MenuItem>().Single(x=>x.Header as string=="Raise selected")
            .RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
        Verify("context menu");
        var palette=new CommandPalette(host,host.Origin("hierarchy"));
        palette.Show(host);
        palette.Search.Text="rsslctd";
        await Flush();
        Require((palette.Results.SelectedItem as Command)?.Key==key,"Fuzzy command lookup.");
        StudioWindow.Capture((Control)palette.Content!,Path.Combine(folder,"Palette.png"));
        palette.Accept();
        Verify("palette");
        var personal=host.Shell.GetVisualDescendants().OfType<Menu>().Single().Items.OfType<MenuItem>()
            .Single(item=>item.Header as string=="Level tools");
        personal.Items.OfType<MenuItem>().Single(item=>item.Header as string=="Raise selected")
            .RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
        Verify("personal menu");
        await tools.SetPermissions(false,false);
        Require(profiles.Resolve(key)==null && profiles.Items.Menus["Level tools"][0].Key==key &&
            profiles.Lookup(Key.L,KeyModifiers.Control|KeyModifiers.Alt,"Hierarchy")==null,"Stale binding still active.");
        await tools.SetPermissions(true,false);
        Require(profiles.Lookup(Key.L,KeyModifiers.Control|KeyModifiers.Alt,"Hierarchy")?.Key==key,"Did not rebind.");
        var normal=host.Width;
        var candidates=host.Commands.Values.Where(c=>!c.Protected && !c.IsView).Take(20).Select(c=>new CommandLink(c.Key)).ToArray();
        profiles.Customize(p=>{p.Left.AddRange(candidates);p.Right.AddRange(candidates);});
        host.Width=965;
        await Flush();
        var compact=host.Play.TranslatePoint(default,host);
        Require(compact.HasValue && Math.Abs(compact.Value.X+69-host.ClientSize.Width/2)<2,"Narrow toolbar moved Play.");
        StudioWindow.Capture(host.Shell,Path.Combine(folder,"Compact.png"));
        host.Width=normal;
        await Flush();
        Require(host.Play.TranslatePoint(default,host)==play,"Play position drift.");
        profiles.Customize(p=>{p.Left.RemoveAll(x=>candidates.Contains(x));p.Right.RemoveAll(x=>candidates.Contains(x));});
        host.Customize(host.Commands[id],"scene");
        await Flush();
        StudioWindow.Capture(host.Shell,Path.Combine(folder,"Preferences.png"));
        host.Dock.Close("preferences");
        host.Dock.Show("scene");
        var additions=new List<string>();
        for (int i=0;i<3000;i++)
        {
            string item="library.reveal"+i;
            additions.Add(item);
            host.Commands.Add(item,new(item,"Tools","Frame selection "+i,host.Scene.FrameSelected,Owner:"load-test"));
        }
        long start=Stopwatch.GetTimestamp();
        profiles.Reindex();
        double indexing=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        var search=new List<double>();
        var lookups=new List<double>();
        for (int i=-10;i<150;i++)
        {
            start=Stopwatch.GetTimestamp();
            var found=profiles.Search(i%2==0 ? "frm s 99" : "raise","hierarchy");
            if (i>=0) search.Add(Stopwatch.GetElapsedTime(start).TotalMilliseconds);
            Require(found.Length!=0,"Empty command index.");
            start=Stopwatch.GetTimestamp();
            for (int j=0;j<1000;j++)
                if (profiles.Lookup(Key.L,KeyModifiers.Control|KeyModifiers.Alt,"Hierarchy")==null)
                    throw new Exception("Lost binding.");
            if (i>=0) lookups.Add(Stopwatch.GetElapsedTime(start).TotalMilliseconds);
        }
        search.Sort();lookups.Sort();
        foreach (var item in additions) host.Commands.Remove(item);
        profiles.Reindex();
        return new{key,playX=play!.Value.X,compactX=compact!.Value.X,indexing,additionalCommands=additions.Count,
            n=search.Count,searchMs=new[]{search[75],search[148],search[^1]},lookupUs=new[]{lookups[75],lookups[148],lookups[^1]}};
    }

    private static async Task TestActivity(StudioWindow host,InspectorPane secondary,string folder)
    {
        var s=host.Session;
        var monitor=s.Activity;
        host.Dock.Show("activity","console");
        host.Dock.Maximize("activity");
        await Flush();
        var axis=new Property(PropertyKind.Position,0);
        var path=Path.Combine(folder,"CancelledPlayer");
        var beforeEdit=s.Tools.Status().Revision;
        var pending=(TextBox)secondary.Fields[axis];
        Require(secondary.Target==13 && pending.Text==".767" && s.Edits.Pending==1,"Lost workspace draft.");
        try {await host.ExportTo(path,s.Token);throw new Exception("Export ignored a pending draft.");}
        catch (InvalidOperationException e) when (e.Message.Contains("pending edits",StringComparison.Ordinal)) {}
        Require(!Path.Exists(path) && pending.Text==".767" && s.Edits.Pending==1,"Rejected export changed the draft.");
        KeyPress(pending,Key.Escape);
        Require(s.Edits.Pending==0 && s.Tools.Status().Revision==beforeEdit,"Discard wrote an edit.");
        var input=(TextBox)host.Inspector.Fields[axis];
        input.Focus();
        object? before=host.FocusManager?.GetFocusedElement();
        int count=monitor.Publications;
        var export=host.ExportTo(path,s.Token);
        ((TextBox)secondary.Fields[axis]).Text=".767";
        await Until(()=>monitor.Entries().Any(x=>x.Title=="Export Windows player" && x.Live && x.Completed>=2) ||
            export.IsCompleted,"No export progress.");
        var work=monitor.Entries().First(e=>e.Title=="Export Windows player");
        await Until(()=>monitor.Publications>count && host.Activity.Root.GetVisualDescendants().OfType<TextBlock>()
            .Any(x=>x.Text=="Export Windows player"),"Progress did not appear.");
        await Flush();
        StudioWindow.Capture(host.Activity.Root,Path.Combine(folder,"Activity.png"));
        Require(before==host.FocusManager?.GetFocusedElement() && before==input,"Progress stole focus.");
        monitor.Cancel(work.Id);
        try {await export;throw new Exception("Early export cancellation failed.");}
        catch (OperationCanceledException) {}
        Require(!Path.Exists(path) && monitor.Entries().Single(x=>x.Id==work.Id).State==ActivityState.Cancelled,"Partial publication.");
        Require(s.Edits.Pending==1 && ((TextBox)secondary.Fields[axis]).Text==".767" && s.Tools.Status().Revision==beforeEdit,
            "Activity cancellation consumed the new draft.");
        string fingerprint=await monitor.Run("Inspect assets",async job=>
        {
            return await Task.Run(()=>
            {
                var files=Directory.EnumerateFiles(Path.Combine(s.Game!.Root,"Assets"),"*",SearchOption.AllDirectories).ToArray();
                using var hash=System.Security.Cryptography.IncrementalHash.CreateHash(System.Security.Cryptography.HashAlgorithmName.SHA256);
                int i=0;
                foreach (var file in files)
                {
                    job.Token.ThrowIfCancellationRequested();
                    job.Update(Path.GetFileName(file),++i,files.Length);
                    hash.AppendData(File.ReadAllBytes(file));
                }
                job.Committing("Publishing hash");
                monitor.Cancel(job.Id);
                job.Token.ThrowIfCancellationRequested();
                return Convert.ToHexString(hash.GetHashAndReset());
            });
        },s.Token);
        var summary=monitor.Review();
        Require(summary.Entries.Count(x=>x.Title=="Inspect assets")==1 && summary.Pending==0,"Activity grouping.");
        monitor.MarkReviewed();
        host.Dock.Maximize("activity");
        Require(monitor.Review().Entries.All(x=>x.Issue) && monitor.Review().Issues==summary.Issues,"Review hid an issue or retained a completed item.");
        var local=monitor.Record("Studio","Open scene","Visible");
        var blocked=monitor.Record("MCP test","scene_undo","No owned edit",ActivityState.Denied);
        var beforeMarker=monitor.Review().Since;
        monitor.MarkReviewed(true);
        Require(monitor.Review().Since==beforeMarker && monitor.Review().Entries.Any(x=>x.Id==local) &&
            monitor.Review(true).Entries.Any(x=>x.Id==blocked && x.Issue),"Agent review moved the main marker or cleared an issue.");
        for (int i=0;i<345;i++) monitor.Record("Studio","Inspect","Step "+i);
        var retained=monitor.Review();
        Require(retained.LastEvictedAt!=null && retained.Entries.Length<=320 && monitor.Review(true).Entries.Any(x=>x.Id==blocked),
            "History retention dropped unresolved work or concealed expiration.");
        monitor.Resolve(blocked);
        monitor.MarkReviewed();
        Require(monitor.Review().Entries.All(x=>x.Issue && x.Id!=blocked),"Resolved issue survived review.");
        File.WriteAllText(Path.Combine(folder,"Activity.json"),JsonSerializer.Serialize(new{summary,fingerprint,
            publications=monitor.Publications-count,cancelledStage=work.Completed},Json));
    }
}
