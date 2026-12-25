using Avalonia.Automation;
using System.Globalization;
using System.Numerics;

namespace Cosmic.Studio;

// Match the Inspector's axis order and culture for precision entry. An
// incomplete value is local to the dialog until the whole batch is valid.
internal sealed class VectorEntry
{
    internal readonly TextBox[] Axis=[Entry(),Entry(),Entry()];
    internal readonly Control Row;
    private readonly string label,axes;

    internal VectorEntry(string title,Vector3 start,string channels="XYZ")
    {
        label=title;
        axes=channels;
        Control Cell(int i)
        {
            string key=channels[i].ToString();
            Axis[i].Text=EditService.Number(start[i]);
            Axis[i].MinWidth=0;
            AutomationProperties.SetName(Axis[i],title+" "+key);
            var axis=Label(key,12,AxisColors[i],true);
            axis.HorizontalAlignment=HorizontalAlignment.Center;
            return Across("19,*",axis,Axis[i]);
        }
        Row=Across("108,*,*,*",Label(title),Cell(0),Cell(1),Cell(2));
    }

    internal Vector3 Read()
    {
        Vector3 result=default;
        for (int i=0;i<3;i++)
        {
            if (!float.TryParse(Axis[i].Text,NumberStyles.Float,CultureInfo.InvariantCulture,out float value) ||
                !float.IsFinite(value)) throw new FormatException($"Enter a finite number for {label} {axes[i]}.");
            result[i]=value;
        }
        return result;
    }
}
