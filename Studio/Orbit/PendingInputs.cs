using Avalonia.Controls.Templates;
using Avalonia.Input.Platform;

namespace Cosmic.Studio;

// Review stores a snapshot of the text and an identity-checked discard.
// Neither operation needs to look up a component or execute a tool.
internal sealed record InputReview(string Owner,string Name,string Text,Func<bool> Discard);

internal sealed class ToolDrafts
{
    private sealed record Draft(string Label,string Initial,string Text,WeakReference<TextBox> Binding);
    private readonly Dictionary<string,Draft> values=new(StringComparer.Ordinal);
    internal int Count=>values.Count;
    internal event Action? Changed;
    internal bool Pending(string key)=>values.ContainsKey(key);
    internal void Bind(string key,string label,string initial,TextBox box)
    {
        if (!values.TryGetValue(key,out var draft)) return;
        // A replaced extension or a closed panel must be collectible.
        values[key]=new(label,initial,draft.Text,new(box));
        box.Text=draft.Text;
    }
    internal void Propose(string key,string label,string initial,TextBox box)
    {
        var text=box.Text ?? "";
        if (initial==text) { Remove(key); return; }
        values[key]=new(label,initial,text,new(box));
        Changed?.Invoke();
    }
    internal void Remove(string key)
    {
        if (values.Remove(key)) Changed?.Invoke();
    }
    internal IEnumerable<InputReview> Review()
    {
        foreach (var (key,draft) in values)
            yield return new(key,draft.Label,draft.Text,()=>
            {
                if (!ReferenceEquals(values.GetValueOrDefault(key),draft)) return false;
                Remove(key);
                if (draft.Binding.TryGetTarget(out var box))
                {
                    box.IsUndoEnabled=false;
                    try {box.Text=draft.Initial;} finally {box.IsUndoEnabled=true;}
                    box.BorderBrush=Rule;
                }
                return true;
            });
    }
}

internal sealed partial class EditService
{
    internal readonly ToolDrafts Tools=new();
    internal int AllPending=>Pending+Tools.Count;
    internal event Action<DraftKey>? Discarded;

    internal InputReview[] Review()
    {
        InputReview Field(FieldEdit draft)
        {
            var key=draft.Key;
            var property=key.Property;
            string label=property.Kind switch
            {
                PropertyKind.Script=>$"Script #{property.Script}   ·   Field #{property.Field}",
                PropertyKind.Position or PropertyKind.Rotation or PropertyKind.Scale=>$"{property.Kind} {"XYZ"[property.Axis]}",
                PropertyKind.Intensity=>$"Intensity {"RGB"[property.Axis]}",
                _=>property.Kind.ToString()
            };
            return new(key.Panel+"   ·   #"+key.Objects,label,draft.Text,()=>
            {
                if (!ReferenceEquals(drafts.GetValueOrDefault(key),draft)) return false;
                Discard(draft);
                Discarded?.Invoke(key);
                return true;
            });
        }
        return Drafts.Select(Field).Concat(Tools.Review()).ToArray();
    }
}

internal sealed class PendingInputs : Window
{
    internal readonly ListBox Inputs=new(){Background=PanelBg};
    internal readonly TextBox Preview=new(){IsReadOnly=true,AcceptsReturn=true,TextWrapping=TextWrapping.Wrap};
    internal readonly Button Discard;
    internal PendingInputs(Session s)
    {
        Title="Review pending input";
        Width=640;Height=520;MinWidth=405;MinHeight=310;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        ShowInTaskbar=false;
        Background=Inset;
        var status=Label("Select a draft to copy or discard. Enter in its original field to apply it.",13,Muted);
        status.TextWrapping=TextWrapping.Wrap;
        Inputs.ItemTemplate=new FuncDataTemplate<InputReview>((row,_)=>row==null ? null :
            Column(Label(row.Name,14,Fore,true),Label(row.Owner,12,Muted).Hint(row.Owner)));
        void Reload()
        {
            int index=Inputs.SelectedIndex;
            var pending=s.Edits.Review();
            Inputs.ItemsSource=pending;
            Inputs.SelectedIndex=pending.Length==0 ? -1 : Math.Clamp(index,0,pending.Length-1);
        }
        var copy=ActionButton("Copy text",()=>_=s.TryAsync(async ()=>
        {
            if (Inputs.SelectedItem is not InputReview draft) return;
            var clipboard=Clipboard ?? throw new InvalidOperationException("The system clipboard is unavailable.");
            await clipboard.SetTextAsync(draft.Text);
            status.Text="Copied the draft text.";
        }));
        Discard=ActionButton("Discard selected",()=>s.Try(()=>
        {
            if (Inputs.SelectedItem is not InputReview draft) return;
            bool removed=draft.Discard();
            if (s.Edits.AllPending==0) {Close();return;}
            Reload();
            status.Text=removed ? "Discarded the selected draft." : "The input changed. Review the current draft.";
        }));
        Inputs.SelectionChanged+=(_,_)=>
        {
            var row=Inputs.SelectedItem as InputReview;
            Preview.Text=row?.Text ?? "";
            copy.IsEnabled=Discard.IsEnabled=row!=null;
        };
        Content=Surface(Down("Auto,*,*,Auto",status,Inputs,Preview,Row(copy,Discard,ActionButton("Close",Close))),Inset,14);
        Reload();
    }
}
