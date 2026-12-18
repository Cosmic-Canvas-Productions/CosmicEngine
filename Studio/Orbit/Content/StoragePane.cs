using System.ComponentModel;
using System.Text.Json;
using Avalonia.Controls.Templates;
using Avalonia.Platform.Storage;
using Cosmic.Tools.Packages;
using ModelContextProtocol.Server;

namespace Cosmic.Studio;

internal sealed record StorageOverview(long Occupied,long Pinned,long Active,long Reclaimable,long Protected,
    bool Automatic,long Limit,long KeepFree,long Free,int Entries,bool PreviewAvailable,PackageStorage Packages)
{
    internal static StorageOverview From(PreviewReport? r,PackageStorage packages)=>r==null
        ? new(0,0,0,0,0,false,0,0,0,0,false,packages)
        : new(r.Occupied,r.Pinned,r.Active,r.Reclaimable,r.Other,r.Automatic,r.Limit,r.Reserve,r.Free,r.Entries.Length,true,packages);
    internal static int Run(string profile)
    {
        try
        {
            // Without a loaded project the CLI claims no regeneration inputs.
            profile=Path.GetFullPath(profile);
            if (!Directory.Exists(profile)) throw new DirectoryNotFoundException("Choose an existing Studio profile.");
            var store=File.Exists(Path.Combine(profile,"PreviewPolicy.json"))
                ? new PreviewStore(profile,new(),_=>false,false) : null;
            Console.WriteLine(JsonSerializer.Serialize(From(store?.Scan(),PackageStorage.Scan(profile,null,default)),StudioProfile.Json));
            return 0;
        }
        catch (Exception e) {Console.Error.WriteLine(e.Message);return 1;}
    }
}

internal sealed partial class OrbitAgent
{
    [McpServerTool(Name="studio_storage",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect preview storage, recovery reserve and protected shared package bytes. No paths, source changes, cache removal or opt-in.")]
    public async Task<StorageOverview> Storage(CancellationToken cancellationToken)
    {
        var store=host.ProjectPane.Pictures.Cache;
        var session=host.Session;
        return await Task.Run(()=>StorageOverview.From(store?.Scan(cancellationToken),
            PackageStorage.Scan(session.Profile.Root,session.Game?.Packages,cancellationToken)),cancellationToken);
    }
}

internal sealed class StoragePane
{
    private const string Columns="3.2*,1.2*,1.85*,1.48*,1*";
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly PreviewStore? store;
    private readonly TextBlock heading=Label("Preview storage",15,Fore,true);
    private readonly TextBlock usage=Label("",13,Muted);
    private readonly TextBlock packages=Label("",13,Muted);
    private readonly TextBlock path=Label("",12,Dim);
    private readonly TextBlock message=Label("Only verified, replaceable thumbnails can be removed.",12,Muted);
    private readonly CheckBox automatic=new(){Content="Trim this cache automatically",FontSize=13};
    private readonly TextBox limit=Entry(hint:"Cache MiB"),reserve=Entry(hint:"Reserve MiB");
    private readonly ListBox entries=new(){Background=Inset};
    private readonly Button pin,clean;
    private readonly StackPanel controls;
    internal readonly Control Root;
    internal PreviewReport? Report {get;private set;}
    internal PackageStorage? PackageUsage {get;private set;}
    private bool scanning;
    private Window Owner=>TopLevel.GetTopLevel(Root) as Window ?? host;
    private static string Bytes(long bytes)=>bytes>=1L<<30 ? $"{bytes/1073741824d:N2} GiB" :
        bytes>=1L<<20 ? $"{bytes/1048576d:N2} MiB" : $"{bytes:N0} B";

    internal StoragePane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        store=host.ProjectPane.Pictures.Cache;
        limit.Width=reserve.Width=88;
        usage.TextWrapping=message.TextWrapping=packages.TextWrapping=TextWrapping.Wrap;
        entries.ItemTemplate=new FuncDataTemplate<PreviewEntry>((r,_)=>r==null ? null : EntryRow(r));
        void Run(Func<Task> action)=>_=s.TryAsync(action);
        var buttons=new WrapPanel();
        pin=ActionButton("Pin entry",()=>Run(Pin));
        clean=ActionButton("Remove eligible…",()=>Run(Clean));
        pin.IsEnabled=clean.IsEnabled=false;
        buttons.Children.AddRange([ActionButton("Scan",()=>Run(Refresh)),pin,clean,
            ActionButton("New location…",()=>Run(Relocate))]);
        entries.SelectionChanged+=(_,_)=>Select();
        var options=new WrapPanel();
        options.Children.AddRange([Row(Label("Cache MiB  "),limit,Label("   Reserve MiB  "),reserve),automatic,
            ActionButton("Apply policy",()=>Run(Configure))]);
        controls=Column(options,buttons,message);
        var top=Column(heading,path,usage,packages,Across(Columns,Label("Preview",12,Dim),
            Label("Kind",12,Dim),Label("Written",12,Dim),Label("Status",12,Dim),Label("Size",12,Dim)));
        Root=Surface(Down("Auto,*,Auto",top,entries,controls),PanelBg,12);
        Root.AttachedToVisualTree+=(_,_)=>Run(Refresh);
    }
    private Control EntryRow(PreviewEntry row)
    {
        var asset=row.Identity==null ? null : host.ProjectPane.Pictures.Describe(row.Key);
        string name=asset?.Name ?? (row.Key.Length>16 ? row.Key[..12]+"…" : row.Key);
        string kind=asset?.Kind.ToString() ?? (row.Identity!=null ? "Preview" : "Unknown");
        string written=new DateTime(row.Date,DateTimeKind.Utc).ToLocalTime().ToString("yyyy-MM-dd HH:mm");
        return Across(Columns,Label(name,13,asset==null ? Muted : Fore).Hint(name+" · "+row.Key),
            Label(kind,12,Dim),Label(written,12,Muted).Hint(written),Label(row.Status,12,row.Status=="Available" ? Fore : Dim).Hint(row.Status),
            Label(Bytes(row.Bytes),12,Muted));
    }
    private void Select()
    {
        var entry=entries.SelectedItem as PreviewEntry;
        pin.IsEnabled=entry?.Identity!=null;
        pin.Content=entry?.Status=="Pinned" ? "Unpin entry" : "Pin entry";
    }
    internal async Task Refresh()
    {
        if (scanning) return;
        scanning=true;
        controls.IsEnabled=false;
        try
        {
            var (totals,next)=await Task.Run(()=>(PackageStorage.Scan(s.Profile.Root,s.Game?.Packages,s.Token),store?.Scan(s.Token)),s.Token);
            PackageUsage=totals;
            packages.Text=$"Shared packages    ·    {Bytes(totals.SharedBytes)} protected    ·    {totals.Entries:N0} entries"+
                (totals.HasLock ? $"    ·    {Bytes(totals.LockedBytes)} pinned by this project" : "")+
                (totals.MissingEntries>0 ? $"    ·    {totals.MissingEntries} missing" : "")+
                (totals.Skipped>0 ? $"    ·    {totals.Skipped} skipped" : "")+
                (totals.Complete ? "" : "    ·    Partial scan");
            packages.Hint("All package downloads stay protected for offline use. The project total is part of the shared total.");
            if (next==null || store==null) {usage.Text="Preview caching is disabled. See Console.";return;}
            Report=next;
            entries.ItemsSource=next.Entries;
            heading.Text="Preview storage   ·   "+(next.Automatic ? "Automatic" : "Preview first");
            path.Text=store.Location;
            path.Hint(store.Location);
            automatic.IsChecked=next.Automatic;
            limit.Text=(next.Limit>>20).ToString();
            reserve.Text=(next.Reserve>>20).ToString();
            clean.IsEnabled=next.Reclaimable>0;
            usage.Text=$"{Bytes(next.Occupied)} occupied    ·    {Bytes(next.Reclaimable)} available    ·    "+
                $"{Bytes(next.Active)} in use    ·    {Bytes(next.Pinned)} pinned    ·    {Bytes(next.Other)} protected\n"+
                $"{Bytes(next.Free)} free on drive    ·    {Bytes(s.Activity.Budget.Pending(path.Text))} reserved by active jobs";
            Select();
        }
        finally {controls.IsEnabled=store!=null;scanning=false;}
    }
    private async Task Configure()
    {
        if (Report==null || store==null) return;
        if (!int.TryParse(limit.Text,out int max) || max is <1 or >1048576 ||
            !int.TryParse(reserve.Text,out int minimum) || minimum<0)
            throw new ArgumentException("Enter a positive cache size and a nonnegative recovery reserve in MiB.");
        var preview=Report;
        bool enable=automatic.IsChecked==true;
        if (enable && !preview.Automatic && await Ask(Owner,"Enable automatic cleanup?",
            "At this location Studio may remove verified, unused thumbnails to stay below the limit, up to 32 MiB at a time. "+
            "Pinned entries, project files and recovery stay protected.","Cancel","Enable")!=2) {automatic.IsChecked=false;return;}
        store.Configure(preview.Store,enable,(long)max<<20,(long)minimum<<20);
        message.Text=enable ? "Automatic cleanup enabled for this location." : "Automatic cleanup disabled.";
        await Refresh();
    }
    private async Task Relocate()
    {
        var selected=await Owner.StorageProvider.OpenFolderPickerAsync(new(){Title="New preview storage · choose a parent folder"});
        if (store==null || selected.FirstOrDefault()?.TryGetLocalPath() is not { } folder) return;
        store.Relocate(folder,s.Game?.Root);
        message.Text="Previous storage retained. The new location starts in preview mode.";
        await Refresh();
    }
    private async Task Clean()
    {
        var data=Report;
        if (store==null || data==null || data.Reclaimable==0) return;
        if (await Ask(Owner,"Remove preview images?",$"Recheck and remove up to {Bytes(data.Reclaimable)} of generated thumbnails? "+
            "Entries in use or changed since this scan will be skipped.","Cancel","Remove eligible")!=2) return;
        var result=await s.Activity.Run("Trim preview cache",job=>Task.Run(()=>
            store.Clean(data,data.Reclaimable,false,job.Token)),s.Token,target:store.Location,
            summary:x=>$"Reclaimed {Bytes(x.Reclaimed)} · {x.Skipped} skipped");
        message.Text=$"Reclaimed {Bytes(result.Reclaimed)} · {Bytes(result.Shortfall)} skipped.";
        await Refresh();
    }
    private async Task Pin()
    {
        if (Report==null || store==null || entries.SelectedItem is not PreviewEntry {Identity:not null} row) return;
        store.Pin(Report.Store,row.Key,row.Status!="Pinned");
        await Refresh();
    }
}
