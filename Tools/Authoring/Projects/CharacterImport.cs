using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Text;

namespace Cosmic.Tools;

internal sealed record CharacterImport(string Source,int Size,uint? Scene,uint? Node,bool Approximate,
                                       GameAnimation Limits,bool Scenery=false,float? Density=null,ulong FirstMesh=1)
{
    internal static CharacterImport Parse(string file,ReadOnlySpan<string> arguments)
    {
        int size=512;
        float? density=null;
        uint? scene=null,node=null;
        ulong firstMesh=1;
        bool approximate=false,scenery=false;
        var limits=GameAnimation.Default;
        var seen=new HashSet<string>(StringComparer.Ordinal);
        for (int i=0;i<arguments.Length;++i)
        {
            string key=arguments[i];
            if (!seen.Add(key)) throw new ArgumentException("Repeated character option "+key);
            if (key=="--approximate") { approximate=true; continue; }
            if (key=="--scenery") { scenery=true; continue; }
            if (key=="--mesh-id")
            {
                if (++i==arguments.Length ||
                    !ulong.TryParse(arguments[i],NumberStyles.None,CultureInfo.InvariantCulture,out firstMesh) || firstMesh==0)
                    throw new ArgumentException("Use a nonzero starting mesh ID");
                continue;
            }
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
                case "--size" when value is >=4 and <=ModelImport.MaximumTextureSize: size=(int)value; break;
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
        return new(source.Source,size,scene,node,approximate,limits,scenery,density,firstMesh);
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
        using var normalized=await ModelSource.Prepare(request.Source,request.Size,request.Approximate,cancel).ConfigureAwait(false);
        var result=await ProjectCompiler.ImportCharacter(request with {Source=normalized.Path},assets,cancel).ConfigureAwait(false);
        if (result.ExitCode!=0)
            throw new InvalidDataException(result.Output.Length>0 ? result.Output : "Cannot import the selected character");
        cancel.ThrowIfCancellationRequested();
        Regular(assets,true);
        Regular(game.Assets);
        string initial=Path.Combine(game.Root,"Initial.scene.json");
        var actors=Path.Combine(assets,"Actors.scene.json");
        bool placed=File.Exists(actors);
        if (placed) File.Move(actors,initial);
        else if (request.Scenery) File.Move(Path.Combine(assets,"Scenery.scene.json"),initial);
        else File.WriteAllText(initial,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        uint sceneryObjects;
        CharacterInfo character;
        using (var project=Project.OpenCharacter(game.Id,initial,game.Assets,game.Motion,
                   motionLimitBytes:(ulong)request.Limits.MotionMiB<<20,poseSlots:request.Limits.Slots))
        {
            character=project.Character ?? throw new InvalidDataException("Missing character metadata");
            sceneryObjects=project.State.Count;
            if (placed)
            {
                // Use the importer's per-instance transform and attributes.
                // All copies belonging to a root share a playback controller.
                var animated=character.Parts.Select(p=>p.Mesh).ToHashSet();
                var remaining=character.Parts.Where(p=>p.ParentMesh==0).Select(p=>p.Mesh).ToHashSet();
                remaining.UnionWith(character.TransformTracks.Select(t=>t.Id));
                uint count=project.State.Count;
                for (uint i=0;i<count;++i)
                {
                    var item=project.At(i);
                    if (item.Camera!=null) --sceneryObjects;
                    ulong target=project.AnimationTarget(item.Id);
                    if (!animated.Contains(target) && !remaining.Contains(target)) continue;
                    --sceneryObjects;
                    if (item.Parent==0 && remaining.Remove(target))
                        project.SetScripts(project.State.Revision,item.Id,[47001]);
                }
                if (remaining.Count!=0) throw new InvalidDataException("Missing actor placement");
            }
            else
            {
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
                var objects=new NewObject[character.Parts.Count+1];
                var roots=new Dictionary<ulong,int>(character.Parts.Count);
                for (int i=0;i<character.Parts.Count;++i)
                {
                    var part=character.Parts[i];
                    var nodeName=character.Bones[(int)part.RigNode].Name;
                    string label=character.Parts.Count==1 ? "Performer" :
                        string.IsNullOrWhiteSpace(nodeName) ? $"Mesh {part.Mesh}" : nodeName;
                    if (part.ParentMesh==0)
                        objects[i]=new(label,Scripts:[47001],ImportedMesh:part.Mesh);
                    else objects[i]=new(label,ParentIndex:roots[part.ParentMesh],ImportedMesh:part.Mesh);
                    roots.Add(part.Mesh,i);
                }
                objects[^1]=new("Camera",Local:camera,Camera:new(fov));
                project.CreateBatch(project.State.Revision,objects);
            }
            var capacity=project.EstimateCharacter(project.State.Revision,request.Limits.Slots,[47001]);
            if (capacity.SolverBytes>((ulong)request.Limits.SolverMiB<<20) ||
                request.Limits.UploadMiB is {} upload && capacity.UploadBytes>((ulong)upload<<20))
                throw new InvalidDataException($"The character needs {capacity.Slots} poses, "+
                    $"{capacity.SolverBytes} solver bytes and {capacity.UploadBytes} upload bytes.");
            project.SaveNew(project.State.Revision,game.Scene);
        }
        File.Delete(initial);
        Directory.CreateDirectory(game.Scripts);
        Install("Performance.cs",Path.Combine(game.Scripts,"Performance.cs"));
        normalized.Originals?.Stage(game.Root,cancel);
        return new CharacterProject(draft.Publish(cancel),character,normalized.Summary+result.Output,
            normalized.Milliseconds+result.Milliseconds,sceneryObjects);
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
        options.Add("--editable");
        Value("--size",(uint)request.Size);
        Value("--motion-mib",request.Limits.MotionMiB);
        if (request.Density is {} density)
        {
            options.Add("--density");
            options.Add(density.ToString("R",CultureInfo.InvariantCulture));
        }
        if (request.Scene is {} scene) Value("--scene",scene);
        if (request.Node is {} node) Value("--node",node);
        if (request.FirstMesh!=1)
        {
            options.Add("--mesh-id");
            options.Add(request.FirstMesh.ToString(CultureInfo.InvariantCulture));
        }
        if (request.Scenery) options.Add("--scenery");
        if (request.Approximate) options.Add("--approximate");
        return Execute(info,"character import",Timeout.InfiniteTimeSpan,cancel);
    }
}
