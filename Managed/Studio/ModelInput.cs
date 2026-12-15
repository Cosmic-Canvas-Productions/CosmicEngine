using Cosmic.Tools;
using Microsoft.Win32;
using System.Globalization;
using System.IO;
using System.Windows;

namespace Cosmic.Studio;

internal static class ModelInput
{
    internal static string? Browse(Window? window)
    {
        var pick=new OpenFileDialog { Filter="glTF models|*.glb;*.gltf",Title="Import a model" };
        return pick.ShowDialog(window)==true ? pick.FileName : null;
    }

    internal static ModelSelection Read(string source,string index,string meshes)
    {
        string file=source.Trim();
        if (!Path.IsPathFullyQualified(file)) throw new ArgumentException("Choose a model file using its full path");
        uint? scene=null;
        if (!string.IsNullOrWhiteSpace(index))
        {
            if (!uint.TryParse(index.Trim(),NumberStyles.None,CultureInfo.InvariantCulture,out uint id))
                throw new ArgumentException("Use a nonnegative scene index or leave it blank");
            scene=id;
        }
        // Mesh labels are exact. A leading or trailing space can identify
        // a different mesh. Ignore only empty lines.
        return new ModelSelection(file,scene,meshes.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries));
    }
}
