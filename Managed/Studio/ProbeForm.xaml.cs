using System.Globalization;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Automation;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

internal enum ProbeAction { Above, Center, Velocity, Run, Step, Inspect }

internal readonly record struct ProbeRequest(Vector3 Origin,Vector3 Travel,Collider? Shape,Quaternion Rotation,
                                              ulong Ignore,uint Mask,bool Sensors,PathPlan? Path=null);

// Output coordinates are world space. Keep the unrounded numbers for selection and the overlay.
internal readonly record struct ProbeHit(ulong Id,Vector3 Point,Vector3 Normal,float Fraction,float Depth,bool Sensor);

internal readonly record struct ProbeMark(ProbeRequest Request,ProbeHit? Hit,FrozenPath? Path,int Step);

internal partial class ProbeForm : UserControl
{
    private static readonly CultureInfo Inv=CultureInfo.InvariantCulture;
    private static readonly Brush Warning=new SolidColorBrush(Color.FromRgb(255,185,158));
    private readonly Action<ProbeAction> send;
    private readonly Action redraw;
    private readonly ToggleButton[] types;
    private ToggleButton selected;
    private Revision revision;
    private bool ready;
    private bool updating;
    private int mode=-1;
    private ProbeRequest? last;

    private sealed class Row(ProbeHit hit,string name,float length)
    {
        internal readonly ProbeHit Hit=hit;
        public string Label => "#"+Hit.Id.ToString(Inv)+"    "+name;
        public string Hint => Label+"   ·   "+(Hit.Sensor ? "Sensor" : "Solid");
        public string Type => Hit.Sensor ? "Sensor" : "";
        public string Fraction => Hit.Fraction.ToString("0.0000",Inv);
        public string Distance => (length==0 ? Hit.Depth : Hit.Fraction*length).ToString("0.####",Inv)+" m";
    }

    internal ProbeForm(Action<ProbeAction> send,Action redraw)
    {
        this.send=send;
        this.redraw=redraw;
        InitializeComponent();
        types=[Ray,Sphere,Box,Capsule,PathMode];
        selected=Sphere;
        SetShape(selected);
        foreach (var b in types) b.Click+=(_,_)=>SetShape(b);
        foreach (var f in new[]{StartX,StartY,StartZ,MoveX,MoveY,MoveZ,TurnX,TurnY,TurnZ,SizeX,SizeY,SizeZ,Ignore,Mask,
            SpeedX,SpeedY,SpeedZ,Slope,Climb,DropLimit,Gravity,PathLength})
        {
            f.TextChanged+=(_,_)=>Edited();
            f.GotKeyboardFocus+=(_,_)=>f.SelectAll();
            if (f.ToolTip==null)
            {
                f.ToolTip=f.Text;
                f.ToolTipOpening+=(_,_)=>f.ToolTip=f.Text;
            }
        }
        for (int i=0;i<8;i++)
        {
            int bit=1<<i;
            var caption="Layer "+i.ToString(Inv);
            var layer=new ToggleButton
            {
                Content=i.ToString(Inv),ToolTip=caption,Margin=new Thickness(2,0,2,0),
                Style=(Style)FindResource("Option"),IsChecked=true
            };
            AutomationProperties.SetName(layer,caption);
            layer.Click+=(_,_)=>
            {
                byte.TryParse(Mask.Text,NumberStyles.None,Inv,out byte mask);
                Mask.Text=(layer.IsChecked==true ? mask|bit : mask&~bit).ToString(Inv);
            };
            Layers.Children.Add(layer);
        }
        AllLayers.Click+=(_,_)=>Mask.Text="255";
        Mask.TextChanged+=(_,_)=>
        {
            bool valid=byte.TryParse(Mask.Text,NumberStyles.None,Inv,out byte value);
            for (int i=0;i<8;++i)
                ((ToggleButton)Layers.Children[i]).IsChecked=valid && (value&(1<<i))!=0;
        };
        Sensors.Checked+=(_,_)=>Edited();
        Sensors.Unchecked+=(_,_)=>Edited();
        Overlap.Click+=(_,_)=>
        {
            if (FollowingPath) UseVelocity(Vector3.Zero);
            else Set(MoveX,MoveY,MoveZ,Vector3.Zero);
        };
        UseSpeed.Click+=(_,_)=>Command(ProbeAction.Velocity);
        Above.Click+=(_,_)=>Command(ProbeAction.Above);
        Center.Click+=(_,_)=>Command(ProbeAction.Center);
        Next.Click+=(_,_)=>Command(ProbeAction.Step);
        Submit.Click+=(_,_)=>Command(ProbeAction.Run);
        Inspect.Click+=(_,_)=>Command(ProbeAction.Inspect);
        Hits.SelectionChanged+=(_,_)=>Detail();
        GoPeak.Click+=(_,_)=>SelectPathStep(path?.Trace.PeakStep ?? 0);
        GoLanding.Click+=(_,_)=>SelectPathStep(path?.Trace.LandingStep ?? 0);
        PreviewKeyDown+=(_,e)=>
        {
            if (e.Key!=Key.Enter || !ready || e.OriginalSource is ButtonBase) return;
            e.Handled=true;
            if (!e.IsRepeat) Command(ProbeAction.Run);
        };
    }

    private void SetShape(ToggleButton button)
    {
        bool change=selected!=button;
        selected=button;
        foreach (var b in types) b.IsChecked=b==button;
        bool ray=selected==Ray, box=selected==Box, capsule=selected==Capsule;
        PathModeChanged();
        Dimensions.Text=box ? "Half extents" : capsule || FollowingPath ? "Radius  /  half Y" : "Radius";
        Dimensions.IsEnabled=SizeX.IsEnabled=Overlap.IsEnabled=!ray;
        SizeY.IsEnabled=capsule || box || FollowingPath;
        SizeZ.IsEnabled=box;
        Angles.IsEnabled=TurnX.IsEnabled=TurnY.IsEnabled=TurnZ.IsEnabled=box || capsule;
        SizeX.Visibility=ray ? Visibility.Hidden : Visibility.Visible;
        SizeY.Visibility=box || capsule || FollowingPath ? Visibility.Visible : Visibility.Hidden;
        SizeZ.Visibility=box ? Visibility.Visible : Visibility.Hidden;
        TurnX.Visibility=TurnY.Visibility=TurnZ.Visibility=Angles.IsEnabled ? Visibility.Visible : Visibility.Hidden;
        Dimensions.Visibility=SizeX.Visibility;
        Angles.Visibility=TurnX.Visibility;
        SizeRow.Height=new GridLength(ray ? 0 : 34);
        TurnRow.Height=new GridLength(Angles.IsEnabled ? 34 : 0);
        // Keep contact details in reach when the list is long. Scroll the
        // entire form only after the remaining list space falls below two rows.
        Sheet.MinHeight=606+SizeRow.Height.Value+TurnRow.Height.Value+(FollowingPath ? 56 : 0);
        if (change) Edited();
    }

    internal void Update(SceneState state,bool running,bool hasObject,bool hasView)
    {
        int now=!state.Playing ? 0 : running ? 1 : 2;
        bool paused=now==2;
        if (paused!=ready || mode!=now || paused && revision!=state.Revision)
        {
            mode=now;
            ready=paused;
            revision=state.Revision;
            Clock.Text=now switch { 0=>"Edit", 1=>"Playing", _=>"Paused   /   "+revision.Tick.ToString("N0",Inv) };
            Submit.IsEnabled=paused;
            Reset(now switch
            {
                0=>"Start the game with F5 in Studio, then pause with F7 to inspect the live physics world.",
                1=>"Pause playback in Studio with F7 to run a query.",
                _=>"Set a start point and travel, then run the probe."
            });
        }
        if (Above.IsEnabled!=(paused && hasObject)) Above.IsEnabled=paused && hasObject;
        if (UseSpeed.IsEnabled!=(paused && hasObject)) UseSpeed.IsEnabled=paused && hasObject;
        if (Center.IsEnabled!=(paused && hasView)) Center.IsEnabled=paused && hasView;
    }

    private void Command(ProbeAction action)
    {
        if (!ready) return;
        try { send(action); }
        catch (Exception e) { Reset(e.Message,true); }
    }

    internal Revision Revision=>revision;
    internal ProbeHit? Highlight=>Hits.SelectedItem switch
    {
        Row row=>row.Hit,
        PathRow { Sample.SurfaceId:>0 } row=>new(row.Sample.SurfaceId,row.Sample.Point,row.Sample.Normal,0,0,false),
        _=>null
    };
    internal ProbeMark? Mark=>last is { } placed ? new ProbeMark(placed,Highlight,path,
        (Hits.SelectedItem as PathRow)?.Step ?? 0) : null;

    private void Edited()
    {
        if (ready && !updating) Reset("Run the probe to check the new settings.");
    }

    private void Reset(string text,bool error=false)
    {
        last=null;
        path=null;
        Next.IsEnabled=GoPeak.IsEnabled=GoLanding.IsEnabled=false;
        Moments.Visibility=Visibility.Collapsed;
        Summary.Visibility=Visibility.Visible;
        Hits.Items.Clear();
        ValueLabel.Text=FollowingPath ? "HEIGHT" : "TRAVEL";
        Summary.Text=error ? "Check settings" : ready ? "Ready" : "Waiting for pause";
        Notice.Foreground=error ? Warning : (Brush)FindResource("Soft");
        Notice.Text=text;
        Notice.ToolTip=text;
        Detail();
    }

    private static void Put(TextBox x,TextBox y,TextBox z,Vector3 vector)
    {
        static string Number(float f)=>f==0 ? "0" : f.ToString("R",Inv);
        x.Text=Number(vector.X);
        y.Text=Number(vector.Y);
        z.Text=Number(vector.Z);
    }

    private void Set(TextBox x,TextBox y,TextBox z,Vector3 v)
    {
        updating=true;
        try { Put(x,y,z,v); }
        finally { updating=false; }
        Edited();
    }

    internal void Place(Vector3 origin,Vector3 travel)
    {
        updating=true;
        try { Put(StartX,StartY,StartZ,origin); }
        finally { updating=false; }
        Set(MoveX,MoveY,MoveZ,travel);
    }

    private static float Read(TextBox field,string label,float low,float high)
    {
        if (float.TryParse(field.Text,NumberStyles.Float,Inv,out var value) && value>=low && value<=high) return value;
        throw new FormatException(label+" must be between "+low.ToString(Inv)+" and "+high.ToString(Inv)+".");
    }

    internal ProbeRequest ReadRequest()
    {
        static Vector3 Vector(TextBox x,TextBox y,TextBox z,string label,float limit) =>
            new(Read(x,label+" X",-limit,limit),Read(y,label+" Y",-limit,limit),Read(z,label+" Z",-limit,limit));
        var origin=Vector(StartX,StartY,StartZ,"Origin",100000);
        var travel=FollowingPath ? default : Vector(MoveX,MoveY,MoveZ,"Travel",200000);
        if (travel==default && selected==Ray)
            throw new FormatException("Set a nonzero travel vector for a ray. Use a shape to test for overlap.");
        if (travel!=default && travel.LengthSquared()<1e-12f)
            throw new FormatException("Travel must be zero or at least one micrometre.");
        static float Extent(TextBox field,string kind)=>Read(field,kind,.01f,10000);
        Collider? shape=null;
        if (selected==Sphere) shape=Collider.Sphere(Extent(SizeX,"Radius"));
        if (selected==Box) shape=Collider.Box(new(Extent(SizeX,"Half X"),Extent(SizeY,"Half Y"),Extent(SizeZ,"Half Z")));
        if (FollowingPath) shape=Collider.Capsule(Read(SizeX,"Radius",.02f,100),Read(SizeY,"Half cylinder length",.01f,100));
        if (selected==Capsule) shape=Collider.Capsule(Extent(SizeX,"Radius"),Extent(SizeY,"Half cylinder length"));
        Quaternion turn=Quaternion.Identity;
        if (selected==Box || selected==Capsule)
        {
            var a=Vector(TurnX,TurnY,TurnZ,"Angle",360000)*(MathF.PI/180);
            turn=Quaternion.Normalize(Quaternion.CreateFromYawPitchRoll(a.Y,a.X,a.Z));
        }
        if (!ulong.TryParse(Ignore.Text,NumberStyles.None,Inv,out ulong ignore))
            throw new FormatException("Enter a decimal object ID or 0 to include every object.");
        if (!byte.TryParse(Mask.Text,NumberStyles.None,Inv,out byte mask))
            throw new FormatException("Set the layer mask to a decimal number from 0 to 255.");
        return new(origin,travel,shape,turn,ignore,mask,!FollowingPath && Sensors.IsChecked==true,FollowingPath ? Plan() : null);
    }

    internal void ShowResult(ProbeRequest request,ReadOnlySpan<ProbeHit> hits,int total,NodeMap names)
    {
        path=null;
        float length=request.Travel.Length();
        last=null;
        Hits.Items.Clear();
        ValueLabel.Text=length==0 ? "DEPTH" : "TRAVEL";
        foreach (var hit in hits)
            Hits.Items.Add(new Row(hit,names.TryGetValue(hit.Id,out var n) ? n.Name : "Object",length));
        last=request;
        Summary.Text=request.Shape==null && total!=0 ? "Closest hit" :
            total>hits.Length ? FormattableString.Invariant($"First {hits.Length} of {total:N0} hits") :
            total==1 ? "1 hit" : total.ToString("N0",Inv)+" hits";
        Notice.Foreground=(Brush)FindResource("Soft");
        Notice.Text=total==0 ? "No matching body. Check travel, layers and sensors." : "";
        Notice.ToolTip=null;
        if (hits.Length>0)
        {
            Hits.SelectedIndex=0;
            Hits.ScrollIntoView(Hits.Items[0]);
        }
        else Detail();
        Next.IsEnabled=true;
    }

    private void Detail()
    {
        var hit=Highlight;
        static void SetVector(TextBlock x,TextBlock y,TextBlock z,Vector3? value)
        {
            static void Field(TextBlock text,float? number)
            {
                text.Text=number is { } n ? (Math.Abs(n)<.000005f ? 0f : n).ToString("0.00000",Inv) : "—";
                text.ToolTip=number?.ToString("R",Inv);
            }
            Field(x,value?.X);
            Field(y,value?.Y);
            Field(z,value?.Z);
        }
        Inspect.IsEnabled=hit.HasValue;
        Contact.Text=hit is { } item ? (item.Sensor ? "Sensor" : "Body")+"  #"+item.Id.ToString(Inv) : "Contact";
        SetVector(PointX,PointY,PointZ,hit?.Point);
        SetVector(NormalX,NormalY,NormalZ,hit?.Normal);
        Depth.Text=hit is { } h && last?.Shape!=null ? "Depth   "+h.Depth.ToString("0.#####",Inv)+" m" : "";
        if (Hits.SelectedItem is PathRow row)
        {
            Contact.Text="Step "+row.Step.ToString(Inv)+"   /   "+row.Label;
            SetVector(PointX,PointY,PointZ,row.Sample.Position);
            Depth.Text=row.Type.Length!=0 ? row.Type : row.Step.ToString(Inv)+" / "+Hits.Items.Count.ToString(Inv);
        }
        redraw();
    }
}
