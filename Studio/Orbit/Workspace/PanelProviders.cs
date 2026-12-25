using Cosmic.Editor.UI;
using Sdk=Cosmic.Editor.UI;

namespace Cosmic.Studio;

internal sealed record InspectorDefaults(string? Panel,Dictionary<ulong,string> Components);
internal sealed partial class ExtensionService
{
    private InspectorDefaults personal=new(null,new()),shared=new(null,new());
    private string InspectorFile=>Path.Combine(s.Profile.Workspace,"Inspectors.json");
    internal string? InspectorDefault=>personal.Panel ?? shared.Panel;
    internal string? ComponentDefault(ulong script)=>personal.Components.GetValueOrDefault(script) ??
        shared.Components.GetValueOrDefault(script);

    internal static ulong ScriptId(Registration entry)
    {
        try {return entry.Provider is ICustomInspector tool ? tool.Script : 0;}
        catch (Exception) {return 0;}
    }
    internal void ReadInspectorDefaults()
    {
        InspectorDefaults Read(string path,bool project)
        {
            try
            {
                var defaults=StudioProfile.Read<InspectorDefaults>(path);
                if (defaults==null) return new(null,new());
                if (defaults.Components is not {Count:<=128}) throw new InvalidDataException("Too many component defaults.");
                foreach (var choice in defaults.Components.Values.Append(defaults.Panel))
                    if (choice?.Length>320 || project && choice!=null && choice!="builtin" &&
                        !choice.StartsWith("Project/",StringComparison.Ordinal) && !choice.StartsWith("Engine/",StringComparison.Ordinal))
                        throw new InvalidDataException("A shared Inspector preference must name a project or engine tool.");
                return defaults;
            }
            catch (Exception e) {s.Report("Using built-in Inspector defaults · "+e.Message,true);return new(null,new());}
        }
        personal=Read(InspectorFile,false);
        if (s.Game!=null) shared=Read(Path.Combine(s.Game.Root,"Settings","Inspectors.json"),true);
    }
    internal void DefaultInspector(string? choice,ulong script=0)
    {
        var next=StudioProfile.Copy(personal);
        if (script==0) next=next with {Panel=choice};
        else if (choice==null) next.Components.Remove(script);
        else next.Components[script]=choice;
        StudioProfile.Store(InspectorFile,next);
        personal=next;
        foreach (var inspector in host.Dock.Panels.Select(p=>p.Owner).OfType<InspectorPane>()) inspector.Refresh(true);
    }

    internal Registration? ResolveInspector(string? provider)=>tools.Values.FirstOrDefault(e=>e.Key==provider &&
        e.Provider is IInspectorPanel or ICustomInspector);
    internal void LoadWindow(string id)
    {
        if (!id.StartsWith("extension.",StringComparison.Ordinal) ||
            !tools.TryGetValue(id[10..],out var entry) || !IsPanel(entry)) return;
        var slot=slots[entry.Id];
        if (slot.Child!=null) return;
        try
        {
            slot.Child=Content(entry,modules[entry.Origin],out var context);
            context.Published=true;
        }
        catch (Exception e) {s.Report(entry.Title+" · "+e.Message,true);}
    }
}

internal sealed partial class InspectorPane
{
    internal event Action? SettingsChanged;
    internal string? Provider {get;private set;}
    internal string? Requested=>Provider ?? s.Extensions?.InspectorDefault;
    internal string Actual=>s.Extensions?.ResolveInspector(Requested)?.Key ?? "builtin";
    internal string Reason=>Requested!=null && Requested!=Actual ? "Unavailable · using built-in controls" :
        Provider!=null ? "Panel choice" : Requested!=null ? "Default" : "Built in";
    internal PanelState Snapshot()=>new(Provider,locked?.ToArray(),LockScope:locked==null ? null : s.InspectorScope);

    internal void Restore(PanelState state)
    {
        var targets=state.Targets(s);
        if (Provider==state.Provider && (locked ?? []).SequenceEqual(targets ?? [])) return;
        Provider=state.Provider;
        locked=targets?.ToArray();
        pin.Content=Icon(locked==null ? "unlock" : "lock");
        pin.Background=locked==null ? Brushes.Transparent : Active;
        Refresh(true);
    }
    internal void ChooseProvider(string? choice)
    {
        Restore(Snapshot() with {Provider=choice});
        SettingsChanged?.Invoke();
    }
    private string? ScriptChoice(ulong script)
    {
        if (Requested=="builtin" || Requested!=null && Actual=="builtin") return "builtin";
        if (s.Extensions?.ResolveInspector(Requested) is { } entry && ExtensionService.ScriptId(entry)==script) return entry.Key;
        return s.Extensions?.ComponentDefault(script);
    }

    private void ArrangeCards()
    {
        if (Requested!=null && Actual=="builtin" && Requested!="builtin")
        {
            sections.Children.Insert(0,Label("Provider unavailable · using built-in Inspector",12,Warn));
            return;
        }
        if (s.Extensions?.ResolveInspector(Requested)?.Provider is not IInspectorPanel provider) return;
        try
        {
            var cards=current.Cards.ToDictionary(c=>c.Key);
            var layout=provider.Arrange(current.Cards.Select(c=>new InspectorSection(c.Key,c.Title)).ToArray());
            if (layout.Order.Count!=cards.Count || !layout.Order.Order().SequenceEqual(cards.Keys.Order()) ||
                layout.Heading?.Length>128 || layout.Summary?.Length>1024)
                throw new InvalidDataException("An Inspector layout must arrange every component exactly once.");
            var next=new List<Control>();
            if (!string.IsNullOrWhiteSpace(layout.Heading)) next.Add(Label(layout.Heading,14,Fore,true));
            if (!string.IsNullOrWhiteSpace(layout.Summary))
            {
                var text=Label(layout.Summary,13,Muted);
                text.TextWrapping=TextWrapping.Wrap;
                next.Add(text);
            }
            next.AddRange(layout.Order.Select(key=>cards[key].Card));
            sections.Children.Clear();
            sections.Children.AddRange(next);
        }
        catch (Exception e) {s.Report("Using standard component order · "+e.Message,true);}
    }
}
