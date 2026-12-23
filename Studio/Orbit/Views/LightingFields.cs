using System.Globalization;
using System.Numerics;
using Avalonia.Automation;
using Avalonia.Interactivity;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class LightingPane
{
    private static readonly CultureInfo Numeric=CultureInfo.InvariantCulture;

    // Dropping focus accepts a complete numeric edit. Escape or an
    // intervening project revision restores the latest document value.
    private TextBox Field(string name,Func<SceneLighting,string> format,Func<SceneLighting,string,SceneLighting> parse)
    {
        var editor=Entry();
        editor.HorizontalContentAlignment=HorizontalAlignment.Right;
        editor.TextAlignment=TextAlignment.Right;
        AutomationProperties.SetName(editor,name);
        string? origin=null;
        void Write(SceneLighting value)
        {
            string text=format(value);
            if (editor.Text!=text) editor.Text=text;
            if (editor.IsFocused) origin=revision;
        }
        void Accept()
        {
            if (syncing || gesture!=null || origin==null || origin!=revision) {Write(saved);return;}
            var input=editor.Text?.Trim() ?? "";
            if (input==format(saved)) return;
            try {Set(parse(saved,input));}
            catch (Exception ex) {s.Error(ex);Write(saved);}
        }
        editor.GotFocus+=(_,_)=>{origin=revision;editor.SelectAll();};
        editor.LostFocus+=(_,_)=>{Accept();origin=null;};
        editor.KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) Write(saved);
            else if (e.Key==Key.Enter) Accept();
            else return;
            editor.SelectAll();
            e.Handled=true;
        };
        bind.Add(Write);
        return editor;
    }

    private Control Number(string name,float minimum,float maximum,float step,Func<SceneLighting,float> read,
        Func<SceneLighting,float,SceneLighting> write,bool log=false)
    {
        // A logarithmic track keeps low lux and subtle glare adjustments
        // accessible. The adjacent input always shows the physical value.
        double Scale(float v)=>log ? Math.CopySign(Math.Log(1+Math.Abs(v)/(double)step),v) : v;
        float Unscale(double v)=>(float)(log ? Math.CopySign((Math.Exp(Math.Abs(v))-1)*step,v) : v);
        var slider=new Slider{Minimum=Scale(minimum),Maximum=Scale(maximum),MinWidth=16,Height=40,
            SmallChange=log ? .05 : step,LargeChange=log ? .5 : (maximum-minimum)/10,Margin=new(0,-5,6,-5)};
        slider.Hint(name+" · drag to preview, release to apply, Esc to cancel");
        AutomationProperties.SetName(slider,name+" slider");
        var display=step<.01f || log ? "0.####" : "0.##";
        var box=Field(name,x=>read(x).ToString(display,Numeric),(x,text)=>
        {
            if (!float.TryParse(text,NumberStyles.Float,Numeric,out float n) || !(n>=minimum && n<=maximum))
                throw new ArgumentException($"Enter {name} between {minimum} and {maximum}.");
            return write(x,n);
        });
        bind.Add(x=>{if (gesture!=slider) slider.Value=Math.Clamp(Scale(read(x)),slider.Minimum,slider.Maximum);});
        slider.ValueChanged+=(_,_)=>
        {
            if (syncing || gesture!=slider) return;
            float value=Unscale(slider.Value);
            float snapped=MathF.Round(value/step)*step;
            Preview(slider,write(saved,Math.Clamp(snapped,minimum,maximum)));
        };
        slider.AddHandler(InputElement.PointerPressedEvent,(_,e)=>
        {
            if (e.GetCurrentPoint(slider).Properties.IsLeftButtonPressed) Begin(slider);
        },RoutingStrategies.Tunnel,true);
        slider.AddHandler(InputElement.PointerReleasedEvent,(_,_)=>Finish(slider,false),RoutingStrategies.Tunnel,true);
        slider.AddHandler(InputElement.KeyDownEvent,(_,e)=>
        {
            if (e.Key==Key.Escape && gesture==slider) {Finish(slider,true);e.Handled=true;}
            else if (e.Key is Key.Left or Key.Right or Key.Up or Key.Down or Key.Home or Key.End or Key.PageUp or Key.PageDown)
                Begin(slider);
        },RoutingStrategies.Tunnel,true);
        slider.AddHandler(InputElement.KeyUpEvent,(_,_)=>Finish(slider,false),RoutingStrategies.Bubble,true);
        slider.LostFocus+=(_,_)=>Finish(slider,true);
        slider.PointerCaptureLost+=(_,_)=>Finish(slider,true);
        return Across("92,*,74",Label(name,12,Muted),slider,box);
    }

    private Control Position(string name,Func<SceneLighting,Vector3> read,Func<SceneLighting,Vector3,SceneLighting> write)
    {
        TextBox Axis(int index)
        {
            string label=name+" "+"XYZ"[index];
            var field=Field(label,x=>read(x)[index].ToString("0.###",Numeric),(x,input)=>
            {
                if (!float.TryParse(input,NumberStyles.Float,Numeric,out float n) || !(MathF.Abs(n)<=100000))
                    throw new ArgumentException($"Enter {label} between −100000 and 100000 meters.");
                var next=read(x);
                next[index]=n;
                return write(x,next);
            });
            ToolTip.SetTip(field,label+" in world meters");
            field.Foreground=AxisColors[index];
            return field;
        }
        var values=Across("*,*,*",Axis(0),Axis(1),Axis(2));
        values.ColumnSpacing=4;
        return Across("92,*",Label(name,12,Muted),values);
    }

    private static Color Swatch(Vector3 v)=>LightTint.Swatch(v);
    private Control ColorField(string name,Func<SceneLighting,Vector3> read,Func<SceneLighting,Vector3,SceneLighting> write,
        bool tint=true)
    {
        var chip=Surface(new Panel(),Inset,0,4);
        bind.Add(x=>chip.Background=new SolidColorBrush(LightTint.Swatch(read(x),tint)));
        var box=Field(name,x=>LightTint.Hex(read(x),tint),(x,text)=>write(x,LightTint.Parse(text,tint)));
        Control preview=chip;
        if (tint)
        {
            preview=LightTint.Picker(name,chip,()=>
            {
                var expected=revision;
                return text=>
                {
                    if (revision!=expected) {s.Report("The scene changed. Reopen the color menu.");return;}
                    Set(write(saved,LightTint.Parse(text)));
                };
            });
            preview.HorizontalAlignment=HorizontalAlignment.Stretch;
        }
        else chip.Height=21;
        preview.Margin=new(0,0,8,0);
        ToolTip.SetTip(box,tint ? "sRGB tint or kelvin · brightness is set in lux" : "Fog scattering albedo in sRGB");
        return Across("92,*,88",Label(name,12,Muted),preview,box);
    }
}
