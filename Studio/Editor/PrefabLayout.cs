using Cosmic.Tools;
using System.Globalization;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.Studio;

internal partial class PrefabForm
{
    private static readonly CultureInfo inv=CultureInfo.InvariantCulture;
    private static string Label(ulong id,string label)=>$"{label}   ·   #{id}";
    private static string Plural(long n,string item)=>n==1 ? $"1 {item}" : $"{n:N0} {item}s";

    private sealed record PlacementLayout(string RootName,uint Objects,bool HasBody,Matrix4x4 Local,
        IReadOnlyList<PrefabInput> Inputs);
    private PlacementLayout? layout;

    private void Describe(PrefabAsset asset,bool preserve)
    {
        AssetName.Text=asset.Name;
        AssetName.ToolTip=$"{asset.Name}.cosmicprefab\n{asset.Id:D}\nSHA-256   {asset.Digest}";
        var rows=new List<string> { Plural(asset.Objects,"object") };
        if (asset.Meshes!=0) rows.Add(asset.Meshes==1 ? "1 mesh" : $"{asset.Meshes:N0} meshes");
        if (asset.Scripts!=0) rows.Add(Plural(asset.Scripts,"script"));
        if (asset.Lights!=0) rows.Add(Plural(asset.Lights,"light"));
        if (asset.Cameras!=0) rows.Add(Plural(asset.Cameras,"camera"));
        if (asset.HasBody) rows.Add("Rigid body");
        rows.Add($"{asset.Bytes/1024.0:N1} KiB");
        AssetInfo.Text=string.Join("    ·    ",rows);
        Configure(new(asset.RootName,asset.Objects,asset.HasBody,asset.Local,asset.Inputs),preserve);
    }

    private void Configure(PlacementLayout asset,bool preserve)
    {
        layout=asset;

        if (!preserve)
        {
            RootLabel.Text=asset.RootName;
            PosX.Text=asset.Local.M41.ToString("R",inv);
            PosY.Text=asset.Local.M42.ToString("R",inv);
            PosZ.Text=asset.Local.M43.ToString("R",inv);
            StepX.Text="1";
            StepY.Text=StepZ.Text="0";
            Copies.Text=Factor.Text="1";
            PlacePage.ScrollToTop();
        }
        Factor.IsEnabled=PickParent.IsEnabled=!asset.HasBody;
        SetupTargets(asset,preserve);
        UpdatePlan();
    }

    private bool ReadCount(out int n)=>int.TryParse(Copies.Text,NumberStyles.None,inv,out n) && n is >=1 and <=1024;

    private void UpdatePlan()
    {
        if (layout is not { } asset) return;
        bool valid=ReadCount(out int n);
        StepX.IsEnabled=StepY.IsEnabled=StepZ.IsEnabled=valid && n>1;
        StepLabel.Opacity=StepX.IsEnabled ? 1 : .55;
        long total=(long)asset.Objects*n;
        string guidance=asset.HasBody ? "Rigid bodies require scene root and unit scale." :
            "Position and spacing use the parent’s local axes.";
        Plan.Text=!valid ? "Use 1–1,024 copies." :
            total+scene.Count>262144 ? "The selection would exceed the 262,144 object limit." :
            $"{Plural(total,"object")} in one undo step. {guidance}";
        Buttons();
    }

    private static float Read(TextBox box,string field)
    {
        if (float.TryParse(box.Text,NumberStyles.Float,inv,out float number) && float.IsFinite(number)) return number;
        box.Focus();
        box.SelectAll();
        throw new ArgumentException($"Enter a finite number for {field}. Use a period for decimals.");
    }

    private PrefabPlacement[] Placements(PlacementLayout asset)
    {
        if (!ReadCount(out int n)) throw new ArgumentException("Choose 1–1,024 copies");
        if ((long)n*asset.Objects+scene.Count>262144) throw new ArgumentException("Too many objects for this scene");
        if ((long)n*targets.Length>262144) throw new ArgumentException("Reduce the number of copies to fit 262,144 references");
        if (remaining!=0) throw new ArgumentException("Choose a scene target for every reference");
        var start=new Vector3(Read(PosX,"X"),Read(PosY,"Y"),Read(PosZ,"Z"));
        var step=n>1 ? new Vector3(Read(StepX,"X spacing"),Read(StepY,"Y spacing"),Read(StepZ,"Z spacing")) : default;
        float scale=Read(Factor,"scale");
        if (!(scale>0)) throw new ArgumentException("Scale must be greater than zero");
        if (asset.HasBody && (parent!=0 || scale!=1))
            throw new ArgumentException("Rigid bodies must be scene roots at unit scale");
        string label=RootLabel.Text.Trim();
        if (label.Length==0 || RootLabel.Text==asset.RootName) label="";
        var places=new PrefabPlacement[n];
        // Preserve the full authored linear part, including reflections or
        // shear. Spacing is in parent space, independent of the scale.
        var local=asset.Local;
        if (scale!=1) local=Matrix4x4.CreateScale(scale)*local;
        var previous=start;
        for (int i=0;i<n;++i)
        {
            local.Translation=i==0 ? start : start+i*step;
            if (!float.IsFinite(local.M41) || !float.IsFinite(local.M42) || !float.IsFinite(local.M43))
                throw new ArgumentException("The final position is outside the scene's numeric range");
            if (i!=0 && step!=Vector3.Zero && previous==local.Translation)
                throw new ArgumentException("Spacing is too small to distinguish copies at this position");
            previous=local.Translation;
            string? name=label.Length==0 ? null : n==1 ? label : label+" "+(i+1).ToString(inv);
            places[i]=new(parent,local,name,targets);
        }
        return places;
    }
}
