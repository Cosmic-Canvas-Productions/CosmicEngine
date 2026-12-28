namespace Cosmic.Studio;

// Values fit the two source-selection bits in CosmicViewRequest.flags.
// This is a temporary inspection state. It never enters the layout or scene.
internal enum LightGroup { All, Sun, Sky, Local }

internal sealed partial class WorldView
{
    internal LightGroup LightingGroup {get;private set;}
    internal Button RestoreLights {get;private set;}=null!;
    private readonly Dictionary<LightGroup,Button> groupButtons=[];
    private Border groupPanel=null!;
    private bool CanIsolateLights=>Loaded && !Failed && !session.State.Playing && Settings.Shading==Shading.Lit;

    private static string GroupName(LightGroup group)=>group switch
    {
        LightGroup.Sun=>"Sun",
        LightGroup.Sky=>"Sky",
        LightGroup.Local=>"Lamps and emitters",
        _=>"All lights"
    };

    private void LightGroupMenu(ItemsControl parent)
    {
        var menu=Option(parent,"Isolate lighting",active:LightingGroup!=LightGroup.All,
            enabled:CanIsolateLights || LightingGroup!=LightGroup.All);
        foreach (var group in Enum.GetValues<LightGroup>())
            Option(menu,GroupName(group),()=>SelectLightGroup(group),LightingGroup==group,
                CanIsolateLights || group==LightGroup.All);
        ToolTip.SetTip(menu,"Inspect one source group in this view, including its bounce light and reflections.");
    }

    private void LightGroupControls()
    {
        var row=Row(Label("Solo",12,Warn,true));
        row.Spacing=3;
        foreach (var group in new[]{LightGroup.Sun,LightGroup.Sky,LightGroup.Local,LightGroup.All})
        {
            var name=GroupName(group);
            var button=ActionButton(group==LightGroup.Local ? "Local" : name,()=>SelectLightGroup(group),
                group==LightGroup.All ? "Restore all lights" : "Show only "+name.ToLowerInvariant(),true);
            groupButtons.Add(group,button);
            row.Children.Add(button);
        }
        RestoreLights=groupButtons[LightGroup.All];
        groupPanel=Surface(row,Brush("#ed161619"),8,5);
        groupPanel.HorizontalAlignment=HorizontalAlignment.Right;
        groupPanel.VerticalAlignment=VerticalAlignment.Top;
        groupPanel.Margin=new(12);
        groupPanel.IsVisible=false;
        groupPanel.PointerPressed+=(_,e)=>e.Handled=true;
        Area.Children.Add(groupPanel);
    }

    private void ClearLightGroup()
    {
        LightingGroup=LightGroup.All;
        groupPanel.IsVisible=false;
        ForgetComparison();
    }

    internal void SelectLightGroup(LightGroup group)
    {
        if (group==LightingGroup) return;
        if (!Enum.IsDefined(group) || (group!=LightGroup.All && !CanIsolateLights))
            throw new InvalidOperationException("Choose a lit view in Edit mode.");
        ClearLightGroup();
        LightingGroup=group;
        groupPanel.IsVisible=group!=LightGroup.All;
        foreach (var (key,button) in groupButtons) button.Background=key==group ? Active : Brushes.Transparent;
        if (PathGoal!=0)
        {
            PathSamples=previousBatch=0;
            ShowPaths();
        }
        epoch=++CameraVersion;
        cut=dirty=finishLighting=true;
        ClearFailure();
        ResetPicks();
        Schedule();
    }
}
