using System.Globalization;
using System.Numerics;
using Avalonia.Automation;

namespace Cosmic.Studio;

// A display swatch conveys chromaticity only. Keep the photometric
// value separate so a color change never rescales the light's output.
internal static class LightTint
{
    internal static float Candela(Vector3 rgb)=>(float)(.2126*rgb.X+.7152*rgb.Y+.0722*rgb.Z);

    internal static Vector3 AtCandela(Vector3 tint,float cd)
    {
        if (cd<0 || !float.IsFinite(cd)) throw new ArgumentException("Enter a nonnegative peak intensity in candela.");
        if (cd==0) return Vector3.Zero;
        var y=Candela(tint);
        if (y==0) return new(cd); // A light saved at zero has no remaining hue.
        var rgb=tint/y*cd;
        if (!float.IsFinite(rgb.X) || !float.IsFinite(rgb.Y) || !float.IsFinite(rgb.Z))
            throw new ArgumentException("Reduce the intensity for this color.");
        return rgb;
    }

    internal static Color Swatch(Vector3 v,bool tint=true)
    {
        var peak=MathF.Max(v.X,MathF.Max(v.Y,v.Z));
        if (tint && peak>0) v/=peak;
        return Color.FromRgb(GraphMap.Srgb(v.X),GraphMap.Srgb(v.Y),GraphMap.Srgb(v.Z));
    }

    internal static string Hex(Vector3 v,bool tint=true)
    {
        var c=Swatch(v,tint);
        return $"#{c.R:X2}{c.G:X2}{c.B:X2}";
    }

    internal static Vector3 Parse(string text,bool tint=true)
    {
        text=text.Trim();
        if (tint && text.EndsWith("K",StringComparison.OrdinalIgnoreCase))
        {
            if (!float.TryParse(text[..^1],NumberStyles.Float,CultureInfo.InvariantCulture,out float kelvin) ||
                !(kelvin>=1667 && kelvin<=25000))
                throw new ArgumentException("Enter a temperature from 1667 K to 25000 K.");
            Native.Check(Host.cosmic_view_blackbody(kelvin,out var color));
            return color;
        }
        if (text.StartsWith('#')) text=text[1..];
        if (text.Length!=6 || !uint.TryParse(text,NumberStyles.AllowHexSpecifier,CultureInfo.InvariantCulture,out var rgb) ||
            (tint && rgb==0))
            throw new ArgumentException(tint ? "Enter a color such as #FFD098 or 3200 K. Use intensity to turn off a light." :
                "Enter a six-digit sRGB color, such as #BED8FF.");
        return new(GraphMap.Linear((byte)(rgb>>16)),GraphMap.Linear((byte)(rgb>>8)),GraphMap.Linear((byte)rgb));
    }

    internal static Button Picker(string name,Border chip,Func<Action<string>> onOpen)
    {
        chip.Width=38;
        chip.Height=17;
        var menu=new ContextMenu();
        var button=ActionButton(Row(chip,Icon("down",11)),()=>{},"Choose a light color. Type a custom temperature such as 4200 K in the color field.");
        button.Padding=new(4,2);
        AutomationProperties.SetName(button,name+" presets");
        button.ContextMenu=menu;
        // ContextMenu.Open bypasses the routed Opening event that
        // normally prepares a right-click menu.
        button.Click+=(_,_)=>{Populate();menu.Open(button);};
        menu.Opening+=(_,_)=>Populate();
        void Populate()
        {
            var select=onOpen();
            menu.Items.Clear();
            foreach (var (title,value) in new[]{
                ("Candle · 1850 K","1850 K"),("Warm · 2700 K","2700 K"),("Tungsten · 3200 K","3200 K"),
                ("Neutral · 4000 K","4000 K"),("Daylight · 5600 K","5600 K"),("Cool · 7500 K","7500 K"),
                ("Blue · 10000 K","10000 K"),("White · #FFFFFF","#FFFFFF")})
            {
                var preview=Surface(new Panel(),new SolidColorBrush(Swatch(Parse(value))),0,3);
                preview.Width=24;
                preview.Height=15;
                var entry=new MenuItem{Header=Row(preview,Label(title,13))};
                AutomationProperties.SetName(entry,title);
                entry.Click+=(_,_)=>select(value);
                menu.Items.Add(entry);
            }
        }
        return button;
    }
}
