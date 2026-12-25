using Avalonia.Controls.Templates;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class ProjectPane
{
    // Keep the entire review available for large dialogue banks. The list
    // creates controls only for visible rows and filtering uses the records
    // already read from the exact candidate bank.
    private static Task<bool> ReviewSoundBank(Window owner,WaveReview review,bool update)
    {
        bool blocked=review.Missing.Length!=0;
        var missing=review.Missing.ToHashSet(StringComparer.Ordinal);
        int incompatible=review.Checkpoints.Count(x=>!x.Compatible);
        var window=new Window { Title="Review sound bank",Width=800,Height=575,MinWidth=650,MinHeight=450,
            Background=PanelBg,Foreground=Fore,ShowInTaskbar=false,WindowStartupLocation=WindowStartupLocation.CenterOwner };
        string noun=review.Total==1 ? "clip" : "clips";
        var overview=Label($"{review.Total:N0} {noun}    ·    {review.Voices} voices    ·    48 kHz",16,Fore,true);
        var budget=Label($"{review.ResidentBytes:N0} resident bytes    ·    {review.MappedBytes:N0} mapped bytes",13,Fore);
        var digest=Entry(review.FileHash);
        digest.IsReadOnly=true;
        var identity=Label("Proposed SHA-256",12,Muted);
        identity.Margin=new(0,0,10,0);
        string warning=blocked ? $"Resolve {review.Missing.Length:N0} missing sound IDs before publishing." :
            incompatible>0 ? $"{incompatible:N0} saved mixers need attention. Publishing keeps the saves and may require a mixer reset on restore." :
            review.Retired.Length>0 ? $"{review.Retired.Length:N0} retired IDs will remain reserved." :
            "Review the sound bank before using it in Play.";
        var notice=Label(warning,13,blocked || incompatible>0 ? Warn : Muted);
        notice.TextWrapping=TextWrapping.Wrap;
        var section=new ComboBox { ItemsSource=new[] { $"Clips ({review.Total:N0})",
            $"Declared uses ({review.TotalReferences:N0})",$"Saved mixers ({review.TotalCheckpoints:N0})",
            $"Retired IDs ({review.Retired.Length:N0})" },SelectedIndex=blocked ? 1 : incompatible>0 ? 2 : 0 };
        section.Width=225;
        section.Margin=new(0,0,10,0);
        var filter=Entry(null,"Filter by name, ID, profile or source");
        filter.Name="SoundReviewFilter";
        var list=new ListBox { Name="SoundReviewList",Background=Inset,BorderThickness=new(0) };
        var results=Label("",12,Muted);
        var publish=ActionButton(update ? "Publish changes" : "Install audio",()=>window.Close(true));
        publish.IsEnabled=!blocked;
        publish.Margin=new(8,0,0,0);

        static Control Line(string key,string name,string detail,bool warn=false)
        {
            var title=Label(name,13,warn ? Warn : Fore,true);
            var info=Label(detail,12,Muted);
            return Across("172,*",Label(key,12,warn ? Warn : Fore),Column(title,info)).Hint(name+"\n"+detail);
        }
        list.ItemTemplate=new FuncDataTemplate<object>((item,_)=>item switch
        {
            SourceSound c=>Line("#"+c.Id,c.Name,
                $"{c.Seconds:N3} s   ·   {c.Channels} ch   ·   {c.Storage}   ·   {(ulong)c.Channels*c.Frames*4:N0} bytes"),
            WaveUse u=>Line("#"+u.Id+(missing.Contains(u.Id) ? "   Missing" : ""),u.Source,
                u.Script=="0" ? "Game assembly" : $"Object {u.Object}   ·   script {u.Script}"+
                    (u.Field==0 ? "" : $"   ·   field {u.Field}"),missing.Contains(u.Id)),
            WaveSave s=>Line("Slot "+s.Slot,(s.Profile=="" ? "Default" : s.Profile)+"   ·   tick "+(s.Tick ?? "?"),
                s.Compatible ? "Compatible" : s.Problem ?? "Check before restoring",!s.Compatible),
            string id=>Line("#"+id,"Retired","This ID stays reserved for earlier game versions."),
            _=>null
        });
        void Show()
        {
            string query=filter.Text?.Trim() ?? "";
            bool Match(string? text)=>text?.Contains(query,StringComparison.OrdinalIgnoreCase)==true;
            bool Id(string id)=>query.StartsWith('#') ? id==query[1..] : Match(id);
            object[] items=section.SelectedIndex switch
            {
                1=>review.References.Where(x=>Id(x.Id)||Match(x.Source)||Match(x.Object)||Match(x.Script)).ToArray(),
                2=>review.Checkpoints.Where(x=>Match(x.Profile)||Id(x.Slot)||Match(x.Problem)).ToArray(),
                3=>review.Retired.Where(Id).ToArray(),
                _=>review.Clips.Where(x=>Id(x.Id)||Match(x.Name)||Match(x.Storage)).ToArray()
            };
            list.ItemsSource=items;
            if (list.Scroll!=null) list.Scroll.Offset=default;
            results.Text=items.Length==0 ? "No matching entries" : $"{items.Length:N0} shown";
        }
        filter.TextChanged+=(_,_)=>Show();
        section.SelectionChanged+=(_,_)=>{ filter.Text=""; Show(); };
        var top=Column(overview,budget,Across("Auto,*",identity,digest),notice,Across("Auto,*",section,filter));
        top.Spacing=8;
        top.Margin=new(0,0,0,10);
        var help=Label("Declared uses include typed overrides and script requirements. Declare computed or default IDs in code.",12,Muted);
        help.TextWrapping=TextWrapping.Wrap;
        var files=Label(update ?
            "The previous bank and changed inputs stay backed up in Assets/Audio. The reviewed bank takes effect immediately." :
            "Local files are copied to Assets/Audio/Sources. Verified package files stay in their packages.",12,Muted);
        files.TextWrapping=TextWrapping.Wrap;
        var bottom=Column(help,files,Across("*,Auto,Auto",results,ActionButton(blocked ? "Back" : "Cancel",window.Close),publish));
        bottom.Spacing=6;
        bottom.Margin=new(0,9,0,0);
        window.Content=Surface(Down("Auto,*,Auto",top,list,bottom),PanelBg,18);
        Show();
        return window.ShowDialog<bool>(owner);
    }
}
