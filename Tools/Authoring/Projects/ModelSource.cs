using System.Globalization;

namespace Cosmic.Tools;

// Only generated output goes in this scratch directory. The regular glTF
// pipeline copies the selected files into its own unpublished transaction.
internal sealed class ModelSource : IDisposable
{
    internal string Path {get;}
    internal string Summary {get;}
    internal string[] Warnings {get;}
    internal double Milliseconds {get;}
    internal OriginalModel? Originals {get; private init;}
    private readonly DirectoryInfo? staging;

    private ModelSource(string path,DirectoryInfo? temp=null,CompilerReport? report=null,string? format=null)
    {
        Path=path;
        staging=temp;
        Summary=report==null ? "" : report.Output.TrimEnd()+Environment.NewLine;
        Milliseconds=report?.Milliseconds ?? 0;
        Warnings=report==null ? [] :
            [$"{format} converted to editable glTF.",
             ..report.Output.ReplaceLineEndings("\n").Split('\n').Where(x=>x.StartsWith("Warning: ",StringComparison.Ordinal)).Select(x=>x[9..])];
    }

    internal static bool Supports(string file)=>
        System.IO.Path.GetExtension(file).ToLowerInvariant() is ".gltf" or ".glb" or ".fbx" or ".obj";

    internal static async Task<ModelSource> Prepare(string path,int textureSize,bool approximate,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        if (!Supports(path)) throw new ArgumentException("Choose a local glTF, GLB, FBX or OBJ model.");
        var format=System.IO.Path.GetExtension(path)[1..].ToUpperInvariant();
        if (format is not ("FBX" or "OBJ")) return new(path);
        var temp=Directory.CreateTempSubdirectory("Cosmic-Source-");
        try
        {
            string target=System.IO.Path.Combine(temp.FullName,"Converted");
            var report=await ProjectCompiler.ConvertModel(format,path,target,textureSize,approximate,cancel).ConfigureAwait(false);
            if (report.ExitCode!=0)
                throw new InvalidDataException(report.Output.Length>0 ? report.Output : "Could not convert the selected "+format);
            var originals=OriginalModel.Capture(path,target);
            var converted=System.IO.Path.Combine(target,originals.Converted);
            File.Move(System.IO.Path.Combine(target,"Source.gltf"),converted);
            return new(converted,temp,report,format){Originals=originals};
        }
        catch { Remove(temp); throw; }
    }

    private static void Remove(DirectoryInfo temp)
    {
        try
        {
            temp.Refresh();
            if (temp.Exists && (temp.Attributes&FileAttributes.ReparsePoint)==0) temp.Delete(recursive:true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        { Console.Error.WriteLine("Could not remove model conversion folder. "+e.Message); }
    }

    public void Dispose()
    {
        if (staging!=null) Remove(staging);
    }
}

internal static partial class ProjectCompiler
{
    internal static Task<CompilerReport> ConvertModel(string format,string path,string target,int textureSize,bool approximate,CancellationToken cancel)
    {
        var info=Importer();
        info.ArgumentList.Add(format switch {"FBX"=>"convert-fbx","OBJ"=>"convert-obj",
            _=>throw new ArgumentException("Unknown model conversion.")});
        info.ArgumentList.Add(Path.GetFullPath(path));
        info.ArgumentList.Add(target);
        info.ArgumentList.Add("--size");
        info.ArgumentList.Add(textureSize.ToString(CultureInfo.InvariantCulture));
        if (approximate) info.ArgumentList.Add("--approximate");
        return Execute(info,format+" conversion",Timeout.InfiniteTimeSpan,cancel);
    }
}
