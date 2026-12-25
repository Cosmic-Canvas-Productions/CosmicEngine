using System.Globalization;
using System.Text.Json;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed partial class AssetCopy
{
    private ulong[] Materials(ulong key,ulong[] old,string relative,string id)
    {
        ulong Remap(ulong value)=>change.Retire is {} variant && value==variant.Material ? variant.ReplaceWith : value;
        ulong[] next;
        if (slots.TryGetValue(key,out var layout))
        {
            Require(layout.Previous.Length==old.Length,$"Unexpected slot count for mesh {key} in {relative}, object {id}.");
            foreach (var (group,addsSlot) in layout.Repeated)
            {
                ulong material=layout.Previous[group[0]];
                ulong first=Remap(old[group[0]]);
                if ((addsSlot && first!=Remap(material)) || group.Any(i=>Remap(old[i])!=first))
                    conflicts.Add($"{relative}, object {id}. Mesh {key} has ambiguous overrides for repeated material {material}. "+
                        "Supply an explicit model.slots mapping for this mesh.");
            }
            next=layout.Current.ToArray();
            for (int i=0;i<next.Length;i++)
                if (layout.From[i]>=0) next[i]=old[layout.From[i]];
        }
        else next=old.ToArray();
        if (change.Retire!=null)
            for (int i=0;i<next.Length;i++) next[i]=Remap(next[i]);
        return next;
    }

    private bool MaterialField(string relative,string id,ulong script,uint fieldId)
    {
        if (fields.TryGetValue((script,fieldId),out bool material)) return material;
        conflicts.Add($"{relative}, object {id}. Declare whether script {script} field {fieldId} is a material.");
        return false;
    }

    // Migrate only the digest-bound baseline for the exact saved scene.
    // Older versions and unrelated project settings remain byte-identical.
    private void Placements(string scene)
    {
        string key=scene.ToUpperInvariant();
        string location=PlacementData.Hash(key);
        string previous=byPath[scene].Sha256!.ToUpperInvariant();
        string Folder(string suffix)=>"Settings/Placement/"+suffix+".json";
        string current=Folder(location+"/"+previous);
        string file=current;
        bool legacy=!byPath.ContainsKey(current);
        if (legacy)
        {
            file=Folder(PlacementData.Hash(key+"\n"+previous));
            if (!byPath.ContainsKey(file)) return;
        }
        var doc=PlacementData.ReadSealed(game.Id,Path.Combine(game.Root,file),location,previous,legacy);
        var digest=writes.GetValueOrDefault(scene,previous);
        bool changed=digest!=previous;
        foreach (var record in doc.Records)
        {
            cancel.ThrowIfCancellationRequested();
            foreach (var member in record.Members)
            {
                string id=Key(member.Id);
                if (member.Components.Mesh is {} mesh)
                {
                    ulong[] old=mesh.Materials.Select(v=>ulong.Parse(v,CultureInfo.InvariantCulture)).ToArray();
                    var next=Materials(ulong.Parse(mesh.Asset,CultureInfo.InvariantCulture),old,file,id);
                    if (!next.SequenceEqual(old))
                    {
                        references.Add(new(file,id,member.Name,"baseline mesh "+mesh.Asset,
                            string.Join(",",old),string.Join(",",next)));
                        changed=true;
                        var revised=mesh with { Materials=next.Select(Key).ToArray() };
                        record.Members[checked((int)(member.Id-record.Root))]=member with
                            {Components=member.Components with {Mesh=revised}};
                    }
                }
                if (change.Retire is not {} remap) continue;
                foreach (var (script,values) in member.Scripts)
                    for (int i=0;i<values.Length;i++)
                    {
                        var field=values[i];
                        if (field.Text!=Key(remap.Material) || !MaterialField(file,id,script,field.Field)) continue;
                        values[i]=field with {Text=Key(remap.ReplaceWith)};
                        references.Add(new(file,id,member.Name,$"baseline script {script} field {field.Field}",
                            field.Text,Key(remap.ReplaceWith)));
                        changed=true;
                    }
            }
        }
        if (!changed) return;
        var updated=doc with {Scene=digest};
        if (!legacy) updated=updated with {Proof=PlacementData.Proof(updated)};
        string destination=Folder(legacy ? PlacementData.Hash(key+"\n"+digest) : location+"/"+digest);
        var data=JsonSerializer.SerializeToUtf8Bytes(updated,PlacementData.Options);
        Require(data.Length<=Project.MaximumSceneBytes,"Placement index exceeds the scene budget. "+scene);
        if (!Paths.Equals(file,destination) && byPath.ContainsKey(destination))
        {
            Require(HashFile(Path.Combine(game.Root,destination))==Hash(data),
                "A different placement index exists for the revised copy. "+destination);
            return;
        }
        Write(destination,data,!Paths.Equals(file,destination));
    }
}
