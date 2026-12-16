using Cosmic.Tools;
using System.ComponentModel;
using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.Studio;

internal partial class GameProgressForm : UserControl
{
    internal const int PageSize=32;
    private readonly Project project;
    private readonly SceneTools tools;
    private int first;
    private long checkedAt;
    private bool requested=true;
    private Reading? sample,pin,pending;
    private Line[] lines=[];
    private sealed record Reading(SceneState Scene,IReadOnlyList<GameStateType> Layout,string? Level,
        int First,GameReadings? Page,string? Issue);
    internal int Changed { get; private set; }
    internal ulong? VisibleTick=>sample?.Page!=null ? sample.Scene.GameTick : null;
    internal ulong? PinTick=>pin?.Scene.GameTick;
    internal GameReadings? VisiblePage=>sample?.Page;

    private sealed class Line(GameReading field) : INotifyPropertyChanged
    {
        public string Name { get; }=field.Name;
        public string Kind { get; }=field.Kind;
        public string Group { get; }=field.StateName[(Math.Max(field.StateName.LastIndexOf('.'),field.StateName.LastIndexOf('+'))+1)..];
        public string Identity { get; }=$"{field.StateName}  ·  State {field.StateId}  ·  Field {field.FieldId}";
        public string Value { get; private set; }=field.Value;
        public string Baseline { get; private set; }="—";
        public bool Changed { get; private set; }
        public event PropertyChangedEventHandler? PropertyChanged;
        private static readonly PropertyChangedEventArgs Live=new(nameof(Value)),Prior=new(nameof(Baseline)),Change=new(nameof(Changed));
        internal void Apply(string value,string? baseline)
        {
            bool changed=baseline!=null && value!=baseline;
            baseline??="—";
            if (value!=Value) { Value=value; PropertyChanged?.Invoke(this,Live); }
            if (baseline!=Baseline) { Baseline=baseline; PropertyChanged?.Invoke(this,Prior); }
            if (changed!=Changed) { Changed=changed; PropertyChanged?.Invoke(this,Change); }
        }
    }

    internal GameProgressForm(Project source,SceneTools commands)
    {
        InitializeComponent();
        project=source;
        tools=commands;
        VisitList.SelectionChanged+=(_,_)=>DescribeVisit();
        Refresh.Click+=(_,_)=>ReadNow();
        Pin.Click+=(_,_)=>TogglePin();
        Previous.Click+=(_,_)=>Move(-PageSize);
        Next.Click+=(_,_)=>Move(PageSize);
        Follow.Checked+=(_,_)=>ReadNow();
        Follow.Unchecked+=(_,_)=>ShowStatus();
        Pin.IsEnabled=Previous.IsEnabled=Next.IsEnabled=false;
        ReadNow();
    }

    private void Move(int delta)
    {
        if (sample?.Page is not { } page) return;
        int target=sample.First+delta;
        if (target<0 || target>=page.Total) return;
        first=target;
        pin=null;
        ReadNow();
    }

    private void TogglePin()
    {
        if (pin!=null) pin=null;
        else if (sample?.Page!=null) pin=sample;
        Present();
    }

    internal void ReadNow()
    {
        requested=true;
        if (!Monitor.TryEnter(tools.Commands))
        {
            Status.Text="Waiting for the current edit";
            return;
        }
        try { Collect(); }
        finally { Monitor.Exit(tools.Commands); }
        Display();
    }

    // Only the visible page is copied while holding the command gate.
    // The WPF bindings are updated after the simulation can resume.
    internal void Collect()
    {
        var scene=project.State;
        var layout=project.GameStates;
        bool same=sample?.Layout==layout;
        if (!requested && same && sample!.Scene.Playing==scene.Playing)
        {
            if (Follow.IsChecked!=true || sample.Scene==scene ||
                Stopwatch.GetElapsedTime(checkedAt).TotalMilliseconds<250) return;
        }
        checkedAt=Stopwatch.GetTimestamp();
        requested=false;
        if (!same) first=0;
        string? level=null;
        if (scene.LevelId is uint id)
        {
            level=id==0 ? "Start" : null;
            if (id!=0)
            {
                var levels=project.GameLevels;
                for (int i=0;i<levels.Count;++i)
                    if (levels[i].Id==id) { level=levels[i].Name; break; }
            }
        }
        else if (scene.InLevel) level="Scene copy";
        string? problem=null;
        GameReadings? result=null;
        if (scene.Playing && project.GameObservationCount!=0)
        {
            if (first>=project.GameObservationCount) first=0;
            try { result=project.ObserveGameState(scene.Revision,first,PageSize); }
            catch (InvalidOperationException failure) { problem=failure.Message; }
        }
        collected=project.ReadRecentLevelVisits(incoming);
        pending=new(scene,layout,level,first,result,problem);
    }

    internal void Display()
    {
        if (pending==null) return;
        var next=pending;
        pending=null;
        if (pin!=null && (pin.Layout!=next.Layout || pin.First!=next.First)) pin=null;
        if (sample?.Layout!=next.Layout || sample.First!=next.First || sample.Page?.Fields.Length!=next.Page?.Fields.Length)
        {
            lines=next.Page is { } page ? Array.ConvertAll(page.Fields,static item=>new Line(item)) : [];
            Fields.ItemsSource=lines;
            Scroll.ScrollToTop();
        }
        sample=next;
        DisplayVisits();
        Present();
    }

    private void Present()
    {
        if (sample==null) return;
        var page=sample.Page;
        bool visible=page!=null;
        var state=sample.Scene;
        Pin.IsEnabled=visible || pin!=null;
        Pin.Content=pin!=null ? "Clear _pin" : "_Pin values";
        PinnedTitle.Text=pin==null ? "Pinned" : $"Tick {pin.Scene.GameTick:N0}";
        PinnedTitle.ToolTip=pin==null ? "Pin the current values to compare them with a later tick" :
            (pin.Level==null ? "" : pin.Level+"  ·  ")+$"Game tick {pin.Scene.GameTick:N0}";
        LiveTitle.Text=!visible ? "Current" : $"Tick {state.GameTick:N0}";
        string location=sample.Level==null ? "" : sample.Level+"  ·  ";
        Context.Text=visible ? location+$"Game tick {state.GameTick:N0}  ·  Local tick {state.Revision.Tick:N0}"+
            (state.EnteringLevel.HasValue ? "  ·  Loading level" : state.RestoredTick.HasValue ? "  ·  Restored" : "") :
            (state.Playing ? "In play" : "Edit mode")+"  ·  Read-only inspection";
        Scroll.Visibility=visible ? Visibility.Visible : Visibility.Collapsed;
        Help.Visibility=visible ? Visibility.Collapsed : Visibility.Visible;
        if (!visible)
        {
            bool unknown=sample.Layout.Count==0;
            Prompt.Text=sample.Issue!=null ? "Cannot show this sample" : unknown ? "No game data declared" :
                !state.Playing ? "Start play to see game progress" : "No visible game values";
            Hint.Text=sample.Issue ?? (unknown ?
                "Add [GameState] to a public value type that implements ISaveState. Mark fields with [Observe] to show them here." :
                !state.Playing ? "Press F5 in the editor or restore a checkpoint. Only fields marked with [Observe] appear here." :
                "Add [Observe] to a supported public field in a game value, then rebuild your game.");
        }
        Range.Text=page==null ? "" : page.Total<=PageSize ? page.Total==1 ? "1 field" : $"{page.Total} fields" :
            $"{sample.First+1}–{sample.First+lines.Length} of {page.Total}";
        Previous.IsEnabled=visible && sample.First>0;
        Next.IsEnabled=page?.Next>0;
        Previous.Visibility=Next.Visibility=page?.Total>PageSize ? Visibility.Visible : Visibility.Collapsed;
        Changed=0;
        if (page!=null)
        {
            for (int i=0;i<lines.Length;++i)
            {
                lines[i].Apply(page.Fields[i].Value,pin?.Page?.Fields[i].Value);
                if (lines[i].Changed) ++Changed;
            }
        }
        ShowStatus();
    }

    private void ShowStatus()
    {
        string prefix=Follow.IsChecked==true ? "" : "Held  ·  ";
        Status.Text=sample?.Page==null ? pin==null ? "Read only" : $"Pinned tick {pin.Scene.GameTick:N0}" :
            prefix+(pin==null ? "Read only" : Changed==0 ? "Matches pin" : $"{Changed} changed");
    }
}
