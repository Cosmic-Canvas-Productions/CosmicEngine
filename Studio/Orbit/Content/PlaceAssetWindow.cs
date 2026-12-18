using System.Globalization;
using System.Numerics;
using System.Text;

namespace Cosmic.Studio;
internal sealed class PlaceAssetWindow : Window
{
    internal readonly TextBox ObjectName=Entry(hint:"Object name"),Copies=Entry("1","Copies");
    internal readonly VectorEntry Origin=new("Position",Vector3.Zero),Degrees=new("Rotation °",Vector3.Zero),
        Size=new("Scale",Vector3.One),Offset=new("Step",Vector3.UnitX);
    internal readonly Button Confirm;
    internal readonly TextBlock Message=Label("",13,Muted);
    internal PlaceAssetWindow(BrowserItem item)
    {
        Title="Place at coordinates";
        Width=505;
        SizeToContent=SizeToContent.Height;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        Background=PanelBg;
        ShowInTaskbar=false;
        CanResize=false;
        ObjectName.Text=item.Name;
        var heading=Label(item.Model!=null ? "Model" : "Mesh",13,Muted,true);
        var title=Label(item.Name,15,Fore,true).Hint(item.Name);
        var caption=Label("Each copy starts at the same rotation and scale.",12,Muted);
        var stepHint=Label("Step is the world-space offset between consecutive copies.",12,Muted);
        Message.TextWrapping=TextWrapping.Wrap;
        Message.TextTrimming=TextTrimming.None;
        Message.MinHeight=31;
        Confirm=ActionButton("Place",Place);
        var buttons=Ui.Row(ActionButton("Cancel",Close),Confirm);
        buttons.HorizontalAlignment=HorizontalAlignment.Right;
        var body=Column(Across("108,*",heading,title),Across("108,*",Label("Name"),ObjectName),
            Origin.Row,Degrees.Row,Size.Row,Across("108,65,10,*",Label("Copies"),Copies,new Border(),caption),
            Offset.Row,stepHint,Message,buttons);
        body.Spacing=10;
        Content=Surface(body,PanelBg,18);
        KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) {e.Handled=true;Close();}
            else if (e.Key==Key.Enter) {e.Handled=true;Place();}
        };
        foreach (var field in Origin.Axis.Concat(Degrees.Axis).Concat(Size.Axis).Concat(Offset.Axis).Append(Copies).Append(ObjectName))
            field.PropertyChanged+=(_,change)=>{if (change.Property==TextBox.TextProperty) UpdateCount();};
        UpdateCount();
        Opened+=(_,_)=>{ObjectName.Focus();ObjectName.SelectAll();};
    }

    private void UpdateCount()
    {
        bool single=int.TryParse(Copies.Text,NumberStyles.Integer,CultureInfo.InvariantCulture,out int count) && count==1;
        Offset.Row.IsEnabled=!single;
        Message.Foreground=Muted;
        Message.Text=single ? "Places one object at the scene root." :
            "Place up to 1,024 copies in one Undo step. Names are numbered from 1.";
    }

    private void Place()
    {
        try
        {
            if (!int.TryParse(Copies.Text,NumberStyles.Integer,CultureInfo.InvariantCulture,out int count) || count is <1 or >1024)
                throw new FormatException("Enter a copy count from 1 to 1,024.");
            string name=ObjectName.Text?.Trim() ?? "";
            if (name.Length==0 || name.Contains('\0')) throw new FormatException("Enter an object name.");
            string TitleAt(int i)=>count==1 ? name : name+" "+(i+1).ToString(CultureInfo.InvariantCulture);
            if (Encoding.UTF8.GetByteCount(TitleAt(count-1))>1024) throw new FormatException("Object names are limited to 1,024 UTF-8 bytes.");
            var position=Origin.Read();
            var step=count>1 ? Offset.Read() : Vector3.Zero;
            var scale=Size.Read();
            var angles=Degrees.Read()*(MathF.PI/180);
            if (scale.X==0 || scale.Y==0 || scale.Z==0) throw new FormatException("Scale must be nonzero on each axis.");
            if (count>1 && step==Vector3.Zero) throw new FormatException("Choose a step between copies.");
            var basis=Matrix4x4.CreateScale(scale)*Matrix4x4.CreateRotationZ(angles.Z)*
                Matrix4x4.CreateRotationX(angles.X)*Matrix4x4.CreateRotationY(angles.Y);
            var placements=new PrefabPlacement[count];
            for (int i=0;i<count;i++)
            {
                var point=position+i*step;
                if (!float.IsFinite(point.X) || !float.IsFinite(point.Y) || !float.IsFinite(point.Z))
                    throw new FormatException("These copies exceed the position range.");
                var local=basis;
                local.Translation=point;
                placements[i]=new(Local:local,Name:TitleAt(i));
            }
            Close(placements);
        }
        catch (FormatException error) {Message.Text=error.Message;Message.Foreground=ErrorBrush;}
    }
}
