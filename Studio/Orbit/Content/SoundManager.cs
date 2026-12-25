using Avalonia.Controls.Templates;
using Avalonia.Platform.Storage;
using Cosmic.Tools;
using System.Globalization;

namespace Cosmic.Studio;

internal sealed partial class ProjectPane
{
    private sealed record AudioDraft(ulong Id,string Name,SoundStorage Storage,WaveDetails? Original,
        string? Selected=null,bool Retired=false)
    {
        internal string File=>Selected ?? Original!.File;
        internal string Change=>Retired ? "Retire" : Original==null ? "New" : Selected!=null ? "Replace" :
            Original.Name!=Name || GameWorkspace.ReadStorage(Original.Storage,2)!=Storage ? "Edit" : "";
    }

    private static async Task<string[]> PickWaveFiles(Window owner,bool multiple)
    {
        var items=await owner.StorageProvider.OpenFilePickerAsync(new() {
            Title=multiple ? "Add WAVE clips" : "Choose a replacement WAVE",AllowMultiple=multiple,
            FileTypeFilter=[new FilePickerFileType("WAVE audio"){Patterns=["*.wav"]}]
        });
        return items.Select(item=>item.TryGetLocalPath() ?? throw new InvalidDataException("Choose a local WAVE file."))
            .Order(StringComparer.Ordinal).ToArray();
    }

    private static async Task<AudioDraft?> EditClip(Window owner,AudioDraft item,ISet<ulong> ids)
    {
        var window=new Window { Title="Sound clip",Width=450,SizeToContent=SizeToContent.Height,Background=PanelBg,
            ShowInTaskbar=false,WindowStartupLocation=WindowStartupLocation.CenterOwner };
        var id=Entry(item.Id.ToString(CultureInfo.InvariantCulture));
        id.IsReadOnly=item.Original!=null;
        var name=Entry(item.Name);
        var storage=new ComboBox { ItemsSource=new[]{"Resident","Mapped","Auto"},SelectedIndex=(int)item.Storage };
        var issue=Label("",12,Warn);
        issue.TextWrapping=TextWrapping.Wrap;
        var actions=Row(ActionButton("Cancel",window.Close),ActionButton("Apply",()=>
        {
            if (!ulong.TryParse(id.Text,NumberStyles.None,CultureInfo.InvariantCulture,out ulong number) || number==0 ||
                number!=item.Id && ids.Contains(number))
            {
                issue.Text="Choose an unused positive ID. Retired IDs stay reserved.";
                return;
            }
            if (string.IsNullOrWhiteSpace(name.Text))
            {
                issue.Text="Choose a name for the clip.";
                return;
            }
            window.Close(item with { Id=number,Name=name.Text.Trim(),Storage=(SoundStorage)storage.SelectedIndex });
        }));
        actions.HorizontalAlignment=HorizontalAlignment.Right;
        var form=Column(Label("Sound ID"),id,Label("Name"),name,Label("Storage"),storage,
            Label("Auto maps long clips and uses remaining RAM for short ones.",12,Muted),issue,actions);
        form.Spacing=7;
        window.Content=Surface(form,PanelBg,18);
        return await window.ShowDialog<AudioDraft?>(owner);
    }

    private async Task ManageAudio(string revision,WaveInventory inventory)
    {
        bool update=inventory.Revision.Installed!=null;
        var rows=inventory.Clips.Select(x=>new AudioDraft(ulong.Parse(x.Id,CultureInfo.InvariantCulture),
            x.Name,GameWorkspace.ReadStorage(x.Storage,2),x)).ToList();
        var retired=inventory.Retired.Select(x=>ulong.Parse(x,CultureInfo.InvariantCulture)).ToHashSet();
        var reserved=rows.Select(x=>x.Id).Concat(retired).ToHashSet();
        var window=new Window { Title="Manage game audio",Width=865,Height=645,MinWidth=720,MinHeight=475,
            Background=PanelBg,Foreground=Fore,ShowInTaskbar=false,WindowStartupLocation=WindowStartupLocation.CenterOwner };
        var voices=Entry(inventory.Voices.ToString(CultureInfo.InvariantCulture));
        voices.Width=85;
        var search=Entry(null,"Filter clips by name or ID");
        var status=Label("",13,Muted);
        var issue=Label(inventory.Revision.Problem ?? (inventory.Revision.State=="bank-only" ?
            "The installed bank has no editable recipe. Restore Assets/Audio/Sources/Bank.json to make changes." : ""),12,Warn);
        issue.Name="AudioIssue";
        issue.TextWrapping=TextWrapping.Wrap;
        var current=inventory.Revision;
        var exported=inventory.LastExport;
        var versions=Label($"Sources  {current.State}    ·    Installed  {current.Installed?[..12] ?? "none"}    ·    "+
            $"Cooked from  {current.CookedFrom?[..12] ?? "none"}    ·    Exported  {exported?.FileHash[..12] ?? "none"}",13,Fore,true);
        versions.Hint($"Current sources  {current.Source}\nCooked from  {current.CookedFrom}\n"+
            $"Installed SHA-256  {current.Installed}\nLoaded SHA-256  {current.Loaded}"+
            (exported==null ? "" : $"\nExported to {exported.Build}  ·  {exported.Bytes:N0} bytes\n{exported.FileHash}"));
        if (current.Changed.Length!=0)
            issue.Text+="  "+string.Join(", ",current.Changed.Take(6))+(current.Changed.Length>6 ? " …" : "");
        string? revisionIssue=issue.Text;
        var clips=new ListBox { Background=Inset,BorderThickness=new(0) };
        clips.ItemTemplate=new FuncDataTemplate<AudioDraft>((clip,_)=>clip==null ? null : Across("165,*,88,80",
            Label("#"+clip.Id,12,Muted),Label(clip.Name,13,Fore,true).Hint(clip.File),
            Label(clip.Storage.ToString(),12,Muted),Label(clip.Change,12,clip.Retired ? Warn : Fore)));
        bool busy=false;
        Control? controls=null;
        CancellationTokenSource? pending=null;
        bool published=false;
        async Task Run(Func<Task> work)
        {
            if (busy) return;
            busy=true;
            issue.Text=revisionIssue;
            using var request=CancellationTokenSource.CreateLinkedTokenSource(s.Token);
            pending=request;
            controls!.IsEnabled=false;
            try { await work(); }
            catch (Exception error) { issue.Text=error.Message; }
            finally { pending=null; busy=false; controls.IsEnabled=true; }
        }
        void Show(AudioDraft? selected=null)
        {
            string query=search.Text?.Trim() ?? "";
            var page=rows.Where(x=>query.Length==0 || x.Name.Contains(query,StringComparison.OrdinalIgnoreCase) ||
                x.Id.ToString(CultureInfo.InvariantCulture).Contains(query.TrimStart('#'),StringComparison.Ordinal)).ToArray();
            clips.ItemsSource=page;
            clips.SelectedItem=selected!=null && page.Contains(selected) ? selected : page.FirstOrDefault();
            int changes=rows.Count(x=>x.Change!="");
            status.Text=$"{rows.Count(x=>!x.Retired):N0} active    ·    {changes:N0} {(changes==1 ? "change" : "changes")}";
        }
        void Add(IEnumerable<string> files)
        {
            ulong id=1;
            AudioDraft? added=null;
            foreach (var file in files)
            {
                while (!reserved.Add(id)) ++id;
                added=new(id,Path.GetFileNameWithoutExtension(file),SoundStorage.Auto,null,file);
                rows.Add(added);
            }
            if (added!=null) { search.Text=""; Show(added); }
        }
        AudioDraft Selected()=>clips.SelectedItem as AudioDraft ?? throw new InvalidOperationException("Select a sound first.");
        void Change(AudioDraft original,AudioDraft next)
        {
            rows[rows.IndexOf(original)]=next;
            if (original.Id!=next.Id) { reserved.Remove(original.Id); reserved.Add(next.Id); }
            Show(next);
        }
        async Task Settings()
        {
            var item=Selected();
            if (await EditClip(window,item,reserved) is { } edited) Change(item,edited);
        }
        async Task Replace()
        {
            var item=Selected();
            var files=await PickWaveFiles(window,false);
            if (files.Length!=0) Change(item,item with { Selected=files[0],Retired=false });
        }
        void Retire()
        {
            if (clips.SelectedItem is not AudioDraft item) return;
            if (item.Original==null)
            {
                rows.Remove(item);
                reserved.Remove(item.Id);
                Show();
            }
            else Change(item,item with { Retired=!item.Retired });
        }
        async Task Review()
        {
            if (!uint.TryParse(voices.Text,NumberStyles.None,CultureInfo.InvariantCulture,out uint count) ||
                count is 0 or >SoundCatalog.MaxVoices) throw new InvalidOperationException("Choose 1 to 1,024 voices.");
            static WaveSource Wave(AudioDraft x)=>new(x.Id,x.Name,x.File) { Storage=x.Storage };
            var edit=new BankEdit(update,
                rows.Where(x=>x.Original==null).Select(Wave).ToArray(),
                rows.Where(x=>x.Original!=null && x.Selected!=null && !x.Retired).Select(Wave).ToArray(),
                rows.Where(x=>x.Retired).Select(x=>x.Id).ToArray(),
                rows.Where(x=>x.Change=="Edit").Select(x=>new WaveSettings(x.Id,x.Name,x.Storage)).ToArray(),
                count) { ExpectedSources=current.Source };
            if (await ConfirmAudio(window,revision,edit,pending!.Token)!=null)
            {
                published=true;
                window.Close();
            }
        }
        search.TextChanged+=(_,_)=>Show();
        clips.DoubleTapped+=(_,_)=>{ _=Run(Settings); };
        var actions=Row(ActionButton("Add WAVE…",()=>_=Run(async ()=>Add(await PickWaveFiles(window,true)))),
            ActionButton("Replace…",()=>_=Run(Replace)),ActionButton("Edit clip…",()=>_=Run(Settings)),
            ActionButton("Retire / keep",Retire));
        var packages=new ComboBox { ItemsSource=inventory.Packages,SelectedIndex=inventory.Packages.Length==0 ? -1 : 0,
            HorizontalAlignment=HorizontalAlignment.Stretch,Margin=new(0,0,8,0) };
        var add=ActionButton("Add from package",()=>
        {
            if (packages.SelectedItem is string path) Add([path]);
        });
        var replace=ActionButton("Replace from package",()=>
        {
            if (packages.SelectedItem is string path && clips.SelectedItem is AudioDraft item)
                Change(item,item with { Selected=path,Retired=false });
            else issue.Text="Select a sound and a package source.";
        });
        replace.Margin=new(8,0,0,0);
        var embedded=Across("*,Auto,Auto",packages,add,replace);
        embedded.IsVisible=inventory.Packages.Length!=0;
        var publish=ActionButton(update ? "Review and recook…" : "Review bank…",()=>_=Run(Review));
        publish.Margin=new(8,0,0,0);
        publish.IsEnabled=!update || inventory.Clips.Length!=0;
        var footer=Across("*,Auto,Auto",status,ActionButton("Cancel",window.Close),publish);
        var voiceLabel=Label("Voices");
        voiceLabel.Margin=new(9,0,9,0);
        var head=Column(versions,issue,Across("*,Auto,Auto",search,voiceLabel,voices),actions,embedded);
        head.Spacing=9;
        head.Margin=new(0,0,0,9);
        footer.Margin=new(0,10,0,0);
        var layout=Down("Auto,*,Auto",head,clips,footer);
        controls=layout;
        window.Closing+=(_,args)=>
        {
            if (pending==null || published) return;
            pending.Cancel();
            args.Cancel=true;
        };
        window.Content=Surface(layout,PanelBg,18);
        Show();
        await window.ShowDialog(Owner);
    }
}
