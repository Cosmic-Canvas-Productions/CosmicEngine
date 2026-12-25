using System.Globalization;

namespace Cosmic.Studio;
internal sealed partial class WorldView
{
    internal async Task EditCamera()
    {
        if (Game || Settings.Parallel || Camera() is not Pose initial || TopLevel.GetTopLevel(Area) is not Window parent)
            throw new InvalidOperationException("Choose a ready perspective Scene view first.");
        var version=CameraVersion;
        var generation=session.Project.State.Revision.Generation;
        var input=new SetViewWindow(initial);
        if (await input.ShowDialog<Pose?>(parent) is not Pose value) return;
        if (disposed || version!=CameraVersion || generation!=session.Project.State.Revision.Generation)
            throw new InvalidOperationException("This viewpoint has changed. Check the Scene and try again.");
        SetCamera(value);
    }
}

internal sealed class SetViewWindow : Window
{
    internal readonly VectorEntry Eye,Aim,Up;
    internal readonly TextBox Fov;
    internal readonly TextBlock Message=Label("",13,Muted);
    internal readonly Button Confirm;
    private readonly Pose original;
    private readonly string degrees;
    internal SetViewWindow(Pose pose)
    {
        original=pose;
        Title="Set Scene view";
        Width=505;
        SizeToContent=SizeToContent.Height;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        Background=PanelBg;
        ShowInTaskbar=false;
        CanResize=false;
        Eye=new("Eye",pose.Eye);
        Aim=new("Look at",pose.Target);
        Up=new("Up",pose.Up);
        degrees=EditService.Number(pose.Fov*(180/MathF.PI));
        Fov=Entry(degrees,"Vertical field of view");
        const string hint="Changes this Scene view only. Use Camera from Scene view to add a game camera.";
        Message.Text=hint;
        foreach (var field in Eye.Axis.Concat(Aim.Axis).Concat(Up.Axis).Append(Fov))
            field.PropertyChanged+=(_,change)=>
            {
                if (change.Property!=TextBox.TextProperty) return;
                Message.Text=hint;
                Message.Foreground=Muted;
            };
        Message.TextWrapping=TextWrapping.Wrap;
        Message.TextTrimming=TextTrimming.None;
        Message.MinHeight=36;
        Confirm=ActionButton("Set view",Accept);
        var buttons=Ui.Row(ActionButton("Cancel",Close),Confirm);
        buttons.HorizontalAlignment=HorizontalAlignment.Right;
        var body=Column(Label("Perspective",15,Fore,true),Eye.Row,Aim.Row,Up.Row,
            Across("108,130,12,*",Label("Vertical FOV"),Fov,new Border(),Label("Degrees or radians (rad)",12,Muted)),
            Message,buttons);
        body.Spacing=10;
        Content=Surface(body,PanelBg,18);
        KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) {e.Handled=true;Close();}
            else if (e.Key==Key.Enter) {e.Handled=true;Accept();}
        };
        Opened+=(_,_)=>Eye.Axis[0].Focus();
    }
    private void Accept()
    {
        try
        {
            string text=Fov.Text?.Trim() ?? "";
            bool radians=text.EndsWith("rad",StringComparison.OrdinalIgnoreCase);
            if (!float.TryParse(radians ? text[..^3] : text,NumberStyles.Float,CultureInfo.InvariantCulture,out float value))
                throw new FormatException("Enter a vertical angle such as 60 or 1.05 rad.");
            float angle=text==degrees ? original.Fov : radians ? value : value*(MathF.PI/180);
            if (!(angle>=.01f && angle<MathF.PI)) throw new FormatException("Enter at least 0.01 rad and less than 180 degrees.");
            var eye=Eye.Read();
            var aim=Aim.Read();
            var up=Up.Read();
            if ((eye-aim).LengthSquared()<1e-8f || up.LengthSquared()<1e-8f ||
                System.Numerics.Vector3.Cross(aim-eye,up).LengthSquared()<1e-10f)
                throw new FormatException("Choose different eye and target points and an independent up direction.");
            var pose=original with {Eye=eye,Target=aim,Up=up,Fov=angle};
            _=new ViewState(ViewState.Pack(pose)).Unpack();
            Close(pose);
        }
        catch (Exception error) when (error is FormatException or InvalidDataException)
        {
            Message.Text=error is FormatException ? error.Message : "Each camera coordinate must be between −100,000,000 and 100,000,000.";
            Message.Foreground=ErrorBrush;
        }
    }
}
