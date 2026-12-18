using Avalonia.Controls.Templates;
using Avalonia.Interactivity;

namespace Cosmic.Studio;

internal static class References
{
    // Do not accept OS clipboard text, file names or IDs from another process.
    private sealed record Payload(Session Session,Reference Reference,string Revision);
    private static readonly DataFormat<Payload> Format=DataFormat.CreateInProcessFormat<Payload>("cosmic.reference");

    internal static Reference? Read(DragEventArgs e,Session session)
    {
        var data=e.DataTransfer.TryGetValue(Format);
        return data?.Session==session && data.Revision==session.Tools.Status().Revision ? data.Reference : null;
    }

    internal static DataTransfer Transfer(Session session,Reference reference)
    {
        var transfer=new DataTransfer();
        transfer.Add(DataTransferItem.Create(Format,new Payload(session,reference,session.Tools.Status().Revision)));
        return transfer;
    }

    internal static void Source(Control item,Session session,Reference reference,Action click,Action activate)=>
        Source(item,session,()=>reference,(_,_)=>click(),activate);

    // Capture the reference at press time. A recycled row can change its
    // data context or move to a new section before the pointer is released.
    internal static void Source(Control item,Session session,Func<Reference?> current,
        Action<Reference,KeyModifiers>? click,Action? activate=null)
    {
        PointerPressedEventArgs? press=null;
        string? revision=null;
        Reference? reference=null;
        // Avalonia can recognize a double tap as soon as the second
        // press arrives, even after an OLE drag consumed the release.
        // Only two completed clicks can activate a draggable asset.
        Reference? lastClick=null;
        string? clickRevision=null;
        bool second=false;
        Point anchor=default;
        item.AddHandler(InputElement.PointerPressedEvent,(_,e)=>
        {
            if (!e.GetCurrentPoint(item).Properties.IsLeftButtonPressed || current() is not { } target) return;
            reference=target;
            revision=session.Tools.Status().Revision;
            second=activate!=null && e.ClickCount%2==0 && lastClick==target && clickRevision==revision;
            lastClick=null;
            press=e;
            anchor=e.GetPosition(item);
            if (click!=null)
            {
                e.Pointer.Capture(item);
                e.Handled=true;
            }
        },RoutingStrategies.Tunnel);
        item.PointerReleased+=(_,e)=>
        {
            if (press!=null && reference is { } source && click!=null)
            {
                var modifiers=press.KeyModifiers;
                press=null;
                e.Pointer.Capture(null);
                if (current()==source && new Rect(item.Bounds.Size).Contains(e.GetPosition(item)))
                {
                    if (activate!=null && !second) {lastClick=source;clickRevision=revision;}
                    click(source,modifiers);
                    if (second && session.Tools.Status().Revision==revision) activate!();
                }
                e.Handled=true;
            }
            press=null;
        };
        item.PointerCaptureLost+=(_,_)=>press=null;
        item.AddHandler(InputElement.PointerMovedEvent,async (_,e)=>
        {
            if (press==null || reference is not { } source || current()!=source ||
                !e.GetCurrentPoint(item).Properties.IsLeftButtonPressed ||
                ((Vector)(e.GetPosition(item)-anchor)).Length<5) return;
            var start=press;
            press=null;
            if (session.Tools.Status().Revision!=revision) {e.Pointer.Capture(null);return;}
            using var transfer=Transfer(session,source);
            try { await DragDrop.DoDragDropAsync(start,transfer,DragDropEffects.Link); }
            catch (Exception error) { session.Error(error); }
        },RoutingStrategies.Tunnel);
    }

    internal static void Target(Border field,Session session,Slot initial)
    {
        field.Tag=initial;
        DragDrop.SetAllowDrop(field,true);
        void Reset() {field.BorderBrush=Rule;field.Background=Inset;}
        void Inspect(DragEventArgs e,bool drop)
        {
            var data=e.DataTransfer.TryGetValue(Format);
            var slot=(Slot)field.Tag!;
            bool valid=data?.Session==session && data.Revision==slot.Revision &&
                data.Reference.Kind==slot.Kind && session.Tools.Status().Revision==slot.Revision &&
                session.Edits.Compatible(slot,data.Reference);
            e.DragEffects=valid ? DragDropEffects.Link : DragDropEffects.None;
            e.Handled=true;
            field.BorderBrush=valid ? Fore : ErrorBrush;
            field.Background=valid ? Active : Inset;
            if (drop)
            {
                Reset();
                if (valid) session.Edits.Assign(slot,data!.Reference);
                else session.Report("Incompatible or stale reference. The previous value was kept.",true);
            }
        }
        DragDrop.AddDragOverHandler(field,(_,e)=>session.Try(()=>Inspect(e,false)));
        DragDrop.AddDragLeaveHandler(field,(_,_)=>Reset());
        DragDrop.AddDropHandler(field,(_,e)=>session.Try(()=>Inspect(e,true)));
    }
}

internal sealed record Choice<T>(string Name,string Detail,T Value,string Icon="cube",int Row=-1) : IRow;

internal sealed class Picker<T> : Window
{
    internal readonly TextBox Search=Entry(hint:"Search…");
    internal readonly ListBox Results=new(){Background=PanelBg};
    private readonly Func<IEnumerable<Choice<T>>> items;
    private readonly Action<T> select;
    private readonly Func<string,CancellationToken,Task<System.Collections.IList>>? search;
    private CancellationTokenSource? active;
    private readonly TextBlock notice=Label("",12,Muted);
    private bool done;
    internal Picker(string title,Func<IEnumerable<Choice<T>>> items,Action<T> select,
        Func<string,CancellationToken,Task<System.Collections.IList>>? search=null)
    {
        this.items=items;
        this.select=select;
        this.search=search;
        Title=title;
        Width=402;
        Height=434;
        MinWidth=300;
        MinHeight=220;
        Background=PanelBg;
        ShowInTaskbar=false;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        Results.ItemTemplate=new FuncDataTemplate<Choice<T>>((item,_)=>
        {
            if (item==null) return null;
            var row=Across("26,*,Auto",Icon(item.Icon,16),Label(item.Name),Label(item.Detail,12,Muted));
            row.Height=29;
            return row;
        });
        Results.DoubleTapped+=(_,_)=>Accept();
        Search.TextChanged+=(_,_)=>Filter();
        Search.KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Down && Results.ItemCount>0) { Results.Focus();e.Handled=true; }
        };
        KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) {e.Handled=true;Close();}
            if (e.Key==Key.Return) {e.Handled=true;Accept();}
        };
        var buttons=Row(ActionButton("Cancel",Close),ActionButton("Choose",Accept));
        buttons.HorizontalAlignment=HorizontalAlignment.Right;
        Content=Surface(Down("36,*,36",Search,Results,Across("*,Auto",notice,buttons)),PanelBg,10);
        Closed+=(_,_)=>{done=true;active?.Cancel();};
        Opened+=(_,_)=>Search.Focus();
        Filter();
    }
    internal void Stale(string reason)
    {
        done=true;
        active?.Cancel();
        Results.ItemsSource=null;
        Search.IsEnabled=false;
        notice.Foreground=Warn;
        notice.Text=reason;
        notice.Hint(reason);
    }
    private async void Filter()
    {
        if (done) return;
        active?.Cancel();
        using var request=new CancellationTokenSource();
        active=request;
        string query=Search.Text?.Trim() ?? "";
        try
        {
            Results.ItemsSource=null;
            notice.Text="Searching…";
            var matches=search!=null ? await search(query,request.Token) :
                items().Where(x=>x.Name.Contains(query,StringComparison.OrdinalIgnoreCase) ||
                    x.Detail.Contains(query,StringComparison.OrdinalIgnoreCase)).ToArray();
            if (request!=active || request.IsCancellationRequested || done) return;
            Results.ItemsSource=matches;
            Results.SelectedIndex=Results.ItemCount>0 ? 0 : -1;
            notice.Text=Results.ItemCount switch {0=>"No matches",1=>"1 match",_=>$"{Results.ItemCount:N0} matches"};
        }
        catch (OperationCanceledException) when (request.IsCancellationRequested) { }
        catch (Exception e) {if (request==active && !done) Stale(e.Message);}
        finally {if (request==active) active=null;}
    }
    internal void Accept()
    {
        if (done || Results.SelectedItem is not Choice<T> item) return;
        done=true;
        Close();
        select(item.Value);
    }
}
