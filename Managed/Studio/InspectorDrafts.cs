using Cosmic.Tools;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Threading;

namespace Cosmic.Studio;

public partial class Shell
{
    // One inspector can hold several independent edits to the same
    // object. Commands, playback and selection continue in the live
    // scene. No command lock or borrowed native pointer survives input.
    private sealed record Proposal(Func<string,Snapshot> Write,string? Conflict=null,bool CreatesRoot=false);
    private sealed class InspectorSection(string name,Panel panel,Func<bool> changed,
        Func<SceneObject,Proposal> prepare)
    {
        internal readonly string Name=name;
        internal readonly Panel Panel=panel;
        internal readonly Func<bool> Changed=changed;
        internal readonly Func<SceneObject,Proposal> Prepare=prepare;
        internal bool Applied;
        internal bool Dirty=>!Applied && Changed();
    }

    private readonly List<InspectorSection> sections=[];
    private readonly List<Button> removeControls=[];
    private Panel? componentMenu;
    private ulong inspectorId;
    private Revision inspectorRevision;
    private bool bindingInspector,draftReview,detached,discardQueued;
    private int dirtySections;
    private ulong inputVersion;
    internal bool InspectorPending=>dirtySections!=0;
    internal Func<string,bool>? ConfirmReplacement { get; set; }
    internal string? DraftTarget=>InspectorPending ? Number(inspectorId) : null;

    private void TrackInspector()
    {
        Properties.AddHandler(TextBoxBase.TextChangedEvent,new TextChangedEventHandler(Edited),true);
        Properties.AddHandler(Selector.SelectionChangedEvent,new SelectionChangedEventHandler(Edited),true);
        Properties.AddHandler(ToggleButton.CheckedEvent,new RoutedEventHandler(Edited),true);
        Properties.AddHandler(ToggleButton.UncheckedEvent,new RoutedEventHandler(Edited),true);
        DiscardFields.Click+=(_,_)=>DiscardInspector();
    }

    private void Edited(object? sender,RoutedEventArgs e)
    {
        if (bindingInspector || switching || closed || inspectorId==0) return;
        ++inputVersion;
        UpdateDraft();
        if (bodyEditor!=null) PreviewBody();
    }

    private void Register(InspectorSection section)
    {
        section.Applied=false;
        section.Panel.IsEnabled=true;
        sections.Add(section);
    }

    private Button RemoveControl(string label,Action action)
    {
        var control=ButtonFor(label,action);
        removeControls.Add(control);
        return control;
    }

    private void UpdateDraft(bool refresh=false)
    {
        int count=0;
        string? title=null;
        foreach (var form in sections)
        {
            if (!form.Dirty) continue;
            title=Brief(form.Name);
            ++count;
        }
        if (!refresh && count==dirtySections) return;
        dirtySections=count;
        if (!bindingInspector) ButtonStates();
        if (count==0)
        {
            DraftBar.Visibility=Visibility.Collapsed;
            if (detached && !discardQueued)
            {
                // A revert can come from TextChanged or SelectionChanged.
                // Finish that routed event before replacing the controls.
                discardQueued=true;
                Dispatcher.InvokeAsync(()=>
                {
                    discardQueued=false;
                    if (!closed && detached && !InspectorPending) DiscardInspector();
                },DispatcherPriority.DataBind);
            }
        }
        else
        {
            DraftBar.Visibility=Visibility.Visible;
            DraftLabel.Text=(count==1 ? title : count+" sections")+"   ·   #"+Number(inspectorId);
            DraftHint.Text=state.Playing ? "Stop play to finish this draft." :
                !objects.ContainsKey(inspectorId) ? "This object was removed. Undo the deletion or copy your edits before discarding." :
                detached ? "Pinned while the scene changes. Apply checks the latest values." :
                "Apply in each section or discard the draft.";
        }
        if (componentMenu!=null) componentMenu.IsEnabled=count==0;
        foreach (var control in removeControls) control.IsEnabled=count==0;
        if (detached)
            foreach (var form in sections) form.Panel.IsEnabled=!state.Playing && form.Dirty;
    }

    private void BuildInspector()
    {
        bindingInspector=true;
        try
        {
            observed.Clear();
            liveTransform=null;
            inspected=objects.ContainsKey(selected) ? project.Find(selected) : null;
            if (InspectorPending || draftReview)
            {
                detached|=inspectorRevision!=state.Revision || selected!=inspectorId;
                general?.RefreshParent();
                UpdateDraft(true);
                return;
            }
            detached=false;
            inspectorId=inspected?.Id ?? 0;
            inspectorRevision=state.Revision;
            sections.Clear();
            removeControls.Clear();
            if (componentMenu!=null) componentMenu.IsEnabled=true;
            ShowInspector();
        }
        finally { bindingInspector=false; PreviewBody(); }
    }

    internal void DiscardInspector()
    {
        if (draftReview) return;
        lock (tools.Commands)
        {
            if (project.State!=state) RefreshScene(false);
            dirtySections=0;
            DraftBar.Visibility=Visibility.Collapsed;
            BuildInspector();
            ButtonStates();
        }
    }

    private bool WarnDraft()
    {
        if (!InspectorPending && !draftReview) return false;
        Note("Inspector","Apply or discard the draft on #"+Number(inspectorId)+" first.",true);
        return true;
    }

    private static bool SameField(Setting? a,Setting? b)
    {
        if (a==null || b==null) return a==b;
        return a.Field==b.Field && a.Boolean==b.Boolean && a.Integer==b.Integer && a.Number==b.Number &&
            a.Text==b.Text && a.Target==b.Target && a.Vector.AsSpan().SequenceEqual(b.Vector);
    }

    private sealed class ReviewFields
    {
        private List<string>? conflicts;
        private int count;
        internal T Changed<T>(string name,T before,T current,T next) where T:IEquatable<T>
        {
            if (!current.Equals(before) && !current.Equals(next))
                Add(name,Convert.ToString(current,Inv)!,Convert.ToString(next,Inv)!);
            return next;
        }
        internal void Add(string name,string current,string next)
        {
            if (++count<=5)
                (conflicts??=[]).Add(Brief(name)+"    Current   "+Brief(current)+"    Draft   "+Brief(next));
        }
        internal string? Summary=>conflicts==null ? null : string.Join("\n",conflicts)+
            (count>5 ? $"\nPlus {count-5} other conflicts." : "");
    }

    private static string Brief(string text)
    {
        string clean=text.ReplaceLineEndings(" ");
        return clean.Length>110 ? clean[..(char.IsHighSurrogate(clean[108]) ? 108 : 109)]+"…" : clean;
    }
    private bool Review(string message)=>ConfirmReplacement?.Invoke(message) ??
        MessageBox.Show(Window.GetWindow(this),message,"Review concurrent edit",
            MessageBoxButton.YesNo,MessageBoxImage.Warning,MessageBoxResult.No)==MessageBoxResult.Yes;

    private void ApplySection(InspectorSection form)
    {
        if (bindingInspector || draftReview || !sections.Contains(form) || !form.Dirty) return;
        Act(()=>
        {
            var version=inputVersion;
            var target=inspectorId;
            Snapshot current;
            Proposal proposal;
            Snapshot applied;
            string label;
            lock (tools.Commands)
            {
                current=tools.Status();
                if (current.Playing) throw new InvalidOperationException("Stop play before applying the draft");
                if (state!=project.State) RefreshScene(false);
                if (!objects.ContainsKey(target))
                    throw new InvalidOperationException("This object was removed. Undo the deletion or copy your edits before discarding.");
                var latest=project.Find(target);
                label=Brief(latest.Name);
                proposal=form.Prepare(latest);
            }
            if (proposal.Conflict is { } conflict)
            {
                bool accepted;
                draftReview=true;
                try
                {
                    accepted=Review($"{form.Name} on {label} (#{target}) changed while you were editing.\n\n"+
                        conflict+"\n\nReplace the current value with your draft?");
                }
                finally { draftReview=false; }
                if (!accepted) return;
            }

            // Do not keep the gate while the dialog is up. The exact
            // reviewed revision is checked again by the scene service.
            lock (tools.Commands)
            {
                if (closed || inputVersion!=version || target!=inspectorId || !sections.Contains(form))
                    throw new InvalidOperationException("Inspector changed. Review the draft again.");
                applied=proposal.Write(current.Revision);
                form.Applied=true;
                UpdateDraft(true);
                if (project.State!=state) RefreshScene(false);
                else BuildInspector();
            }
            Note("Edit",proposal.CreatesRoot ? "Created physics root #"+applied.Selection+" for #"+Number(target)
                                               : "Applied "+form.Name+"   ·   #"+Number(target));
        });
    }
}
