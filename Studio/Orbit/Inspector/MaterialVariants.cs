using Avalonia.Automation;

namespace Cosmic.Studio;

internal sealed partial class InspectorPane
{
    // One choice affects the selected model branch only. A second instance
    // of the same model elsewhere in the scene keeps its own assignments.
    private sealed class VariantGroup(ulong id)
    {
        internal readonly ulong Id=id;
        internal readonly List<ulong> Objects=[];
        internal readonly SortedDictionary<uint,string> Names=[];
        private readonly Dictionary<uint,long> differences=[];
        private long changed;

        internal void Include(ulong target,MaterialVariantSet set,ulong[] actual)
        {
            Objects.Add(target);
            HashSet<int> counted=[];
            foreach (var option in set.Variants)
            {
                Names.TryAdd(option.Index,option.Name);
                long delta=differences.GetValueOrDefault(option.Index);
                foreach (var choice in option.Slots)
                {
                    bool edited=actual[choice.Slot]!=choice.Original;
                    if (edited && counted.Add(choice.Slot)) ++changed;
                    if (edited) --delta;
                    if (actual[choice.Slot]!=choice.Material) ++delta;
                }
                differences[option.Index]=delta;
            }
        }

        // Slots absent from a partial variant use their original bindings.
        // Count differences once instead of allocating a trial slot array
        // for every combination of object and variant.
        internal int Active()
        {
            if (changed==0) return 0;
            int row=1;
            foreach (var key in Names.Keys)
            {
                if (changed+differences[key]==0) return row;
                ++row;
            }
            return -1;
        }
    }

    private VariantGroup[] variantGroups=[];

    private VariantGroup[] ReadVariantGroups()
    {
        if (s.MaterialVariants.Count==0 || items.Length!=1 || !s.Tree.Objects.TryGetValue(Target,out var root))
            return [];
        var groups=new SortedDictionary<ulong,VariantGroup>();
        int start=s.Tree.Rank(root.Slot);
        int depth=s.Tree.Order(start).Depth;
        for (int i=start;i<s.Tree.Objects.Count;i++)
        {
            var visit=s.Tree.Order(i);
            if (i!=start && visit.Depth<=depth) break;
            var node=s.Tree.At(visit.Slot);
            if (!node.Mesh) continue;
            var mesh=(i==start ? items[0] : s.Project.Find(node.Id)).Mesh;
            if (mesh==null || !s.MaterialVariants.TryGetValue(mesh.Asset,out var set)) continue;
            if (!groups.TryGetValue(set.Group,out var group)) groups.Add(set.Group,group=new(set.Group));
            group.Include(node.Id,set,mesh.Materials);
        }
        return groups.Values.ToArray();
    }

    private void VariantSection()
    {
        if (variantGroups.Length==0) return;
        Section("Material variants","grid",body=>
        {
            for (int i=0;i<variantGroups.Length;i++) VariantChoice(body,i);
        });
    }

    private void VariantChoice(StackPanel body,int groupIndex)
    {
        var menu=new ComboBox {FontSize=13,MinHeight=27,Padding=new(6,2),
            HorizontalAlignment=HorizontalAlignment.Stretch,PlaceholderText="Custom"};
        bool changing=false;
        void Bind()
        {
            var group=variantGroups[groupIndex];
            changing=true;
            try
            {
                var seen=new HashSet<string>(StringComparer.Ordinal) {"Original"};
                var labels=new List<string> {"Original"};
                foreach (var (index,name) in group.Names)
                {
                    var label=string.IsNullOrWhiteSpace(name) ? $"Variant {index+1}" : name;
                    if (!seen.Add(label))
                    {
                        var source=label;
                        ulong suffix=index+1UL;
                        do {label=$"{source} ({suffix++})";} while (!seen.Add(label));
                    }
                    labels.Add(label);
                }
                menu.ItemsSource=labels;
                menu.SelectedIndex=group.Active();
                var hint=$"Apply to {group.Objects.Count} mesh placements under this selection. Original restores the imported material slots.";
                ToolTip.SetTip(menu,hint);
                AutomationProperties.SetHelpText(menu,hint);
            }
            finally {changing=false;}
        }
        Bind();
        current.Rebind.Add(Bind);
        var form=current;
        menu.SelectionChanged+=(_,_)=>
        {
            if (changing || menu.SelectedIndex<0 || current!=form || groupIndex>=variantGroups.Length) return;
            var group=variantGroups[groupIndex];
            int row=menu.SelectedIndex;
            if (row==group.Active()) return;
            uint? index=row==0 ? null : group.Names.Keys.ElementAt(row-1);
            s.Try(()=>s.Edit((tools,_)=>tools.ApplyMaterialVariant(stamp,group.Id,index,group.Objects.ToArray())));
            if (current==form && groupIndex<variantGroups.Length) Bind();
        };
        var title=variantGroups.Length==1 ? "Variant" :
            s.Assets.First(a=>a.Kind==AssetKind.Mesh && a.Id==variantGroups[groupIndex].Id).Name;
        AutomationProperties.SetName(menu,"Material variant · "+title);
        Line(body,title,menu);
    }
}
