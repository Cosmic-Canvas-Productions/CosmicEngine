using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Text;

namespace Cosmic.Tools;

internal sealed record CharacterImport(string Source,int Size,uint? Scene,uint? Node,bool Approximate,
                                       GameAnimation Limits,bool Scenery=false,float? Density=null)
{
    internal static CharacterImport Parse(string file,ReadOnlySpan<string> arguments)
    {
        int size=512;
        float? density=null;
        uint? scene=null,node=null;
        bool approximate=false,scenery=false;
        var limits=GameAnimation.Default;
        var seen=new HashSet<string>(StringComparer.Ordinal);
        for (int i=0;i<arguments.Length;++i)
        {
            string key=arguments[i];
            if (!seen.Add(key)) throw new ArgumentException("Repeated character option "+key);
            if (key=="--approximate") { approximate=true; continue; }
            if (key=="--scenery") { scenery=true; continue; }
            if (key=="--density")
            {
                if (++i==arguments.Length ||
                    !float.TryParse(arguments[i],NumberStyles.Float,CultureInfo.InvariantCulture,out float rate) ||
                    !float.IsFinite(rate) || rate!=0 && rate is <.125f or >256)
                    throw new ArgumentException("Use 0 or a chart density from 0.125 to 256.");
                density=rate;
                continue;
            }
            if (++i==arguments.Length ||
                !uint.TryParse(arguments[i],NumberStyles.None,CultureInfo.InvariantCulture,out uint value))
                throw new ArgumentException("Use an unsigned integer for "+key);
            switch (key)
            {
                case "--size" when value is >=4 and <=4096: size=(int)value; break;
                case "--scene": scene=value; break;
                case "--node": node=value; break;
                case "--pose-slots" when value!=0: limits=limits with { Slots=value }; break;
                case "--motion-limit-mib" when value<=2048: limits=limits with { MotionMiB=value }; break;
                case "--solver-limit-mib": limits=limits with { SolverMiB=value }; break;
                case "--upload-limit-mib": limits=limits with { UploadMiB=value }; break;
                case "--gpu-limit-mib": limits=limits with { GpuMiB=value }; break;
                default: throw new ArgumentException("Invalid character option or value for "+key);
            }
        }
        limits.Validate(false);
        var source=new ModelSelection(file,scene);
        return new(source.Source,size,scene,node,approximate,limits,scenery,density);
    }
}

internal sealed record CharacterProject(GameWorkspace Workspace,CharacterInfo Character,string Summary,
                                        double ImportMilliseconds,uint SceneryObjects);

internal sealed partial class GameWorkspace
{
    internal static Task<CharacterProject> FromCharacter(string destination,string name,CharacterImport request,
                                                         CancellationToken cancel=default)=>Task.Run(async ()=>
    {
        cancel.ThrowIfCancellationRequested();
        Regular(request.Source);
        using var draft=new Creation(destination,name,true,request.Limits);
        var game=draft.Game;
        string assets=Path.Combine(game.Root,"Assets");
        var result=await ProjectCompiler.ImportCharacter(request,assets,cancel).ConfigureAwait(false);
        if (result.ExitCode!=0)
            throw new InvalidDataException(result.Output.Length>0 ? result.Output : "Cannot import the selected character");
        cancel.ThrowIfCancellationRequested();
        Regular(assets,true);
        File.Move(Path.Combine(assets,"Model.cpack"),game.Assets);
        File.Move(Path.Combine(assets,"Motion.crig"),game.Motion);
        string initial=Path.Combine(game.Root,"Initial.scene.json");
        if (request.Scenery) File.Move(Path.Combine(assets,"Scenery.scene.json"),initial);
        else File.WriteAllText(initial,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        uint sceneryObjects;
        CharacterInfo character;
        using (var project=Project.OpenCharacter(game.Id,initial,game.Assets,game.Motion,
                   motionLimitBytes:(ulong)request.Limits.MotionMiB<<20,poseSlots:request.Limits.Slots))
        {
            character=project.Character ?? throw new InvalidDataException("Missing character metadata");
            sceneryObjects=project.State.Count;
            // The skin transforms vertices into rig space. A translated
            // skeleton can sit completely outside the raw mesh bounds.
            var bounds=project.CharacterBounds();
            if (character.Clips.Count!=0)
            {
                var start=project.CharacterBounds(0);
                bounds=bounds with { Minimum=Vector3.Min(bounds.Minimum,start.Minimum),
                                     Maximum=Vector3.Max(bounds.Maximum,start.Maximum) };
            }
            Vector3 center=bounds.Center;
            Vector3 half=bounds.Maximum*.5f-bounds.Minimum*.5f;
            const float fov=.56f;
            float distance=Math.Max(.5f,half.Z+1.12f*Math.Max(half.X,half.Y)/MathF.Tan(fov*.5f));
            var camera=Matrix4x4.CreateTranslation(center+Vector3.UnitZ*distance);
            project.CreateBatch(project.State.Revision,[
                new NewObject("Performer",Scripts:[47001],ImportedMesh:character.Mesh),
                new NewObject("Camera",Local:camera,Camera:new(fov))]);
            project.SaveNew(project.State.Revision,game.Scene);
        }
        File.Delete(initial);
        Directory.CreateDirectory(game.Scripts);
        Install("Performance.cs",Path.Combine(game.Scripts,"Performance.cs"));
        return new CharacterProject(draft.Publish(cancel),character,result.Output,result.Milliseconds,sceneryObjects);
    },cancel);
}

internal static partial class ProjectCompiler
{
    internal static Task<CompilerReport> ImportCharacter(CharacterImport request,string assets,CancellationToken cancel)
    {
        var info=Importer();
        var options=info.ArgumentList;
        void Value(string key,uint value)
        {
            options.Add(key);
            options.Add(value.ToString(CultureInfo.InvariantCulture));
        }
        options.Add("character");
        options.Add(request.Source);
        options.Add(assets);
        Value("--size",(uint)request.Size);
        Value("--motion-mib",request.Limits.MotionMiB);
        if (request.Density is {} density)
        {
            options.Add("--density");
            options.Add(density.ToString("R",CultureInfo.InvariantCulture));
        }
        if (request.Scene is {} scene) Value("--scene",scene);
        if (request.Node is {} node) Value("--node",node);
        if (request.Scenery) options.Add("--scenery");
        if (request.Approximate) options.Add("--approximate");
        return Execute(info,"character import",Timeout.InfiniteTimeSpan,cancel);
    }
}
