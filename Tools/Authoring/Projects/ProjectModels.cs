using ModelContextProtocol;
using System.Diagnostics;
using System.Numerics;
using System.Text;

namespace Cosmic.Tools;

internal sealed record ModelPage(Snapshot State,LibraryInfo Library,uint Offset,ModelAsset[] Items,uint Next);
internal sealed record ModelReview(string Revision,Guid Id,string Name,string File,uint? Scene,string Digest,
    uint Index,uint Objects,uint Instances,uint Lights,uint Meshes,uint Materials,uint Files,ulong FirstMesh,ulong FirstMaterial,
    uint TextureSize,float Density,bool Approximate,ModelBudget Budget,IReadOnlyList<string> Warnings,double Milliseconds)
{
    public ulong ImageLight {get;init;}
}
internal sealed record ModelPublished(Snapshot State,ModelReview Model,string Backup,string? Warning);

internal sealed partial class SceneTools
{
    private SceneState ModelState(GameWorkspace game,string revision,bool edit)
    {
        if (!game.EditableLibrary || !project.HasLibrary || project.GameId!=game.Id ||
            !string.Equals(project.LibraryPath,game.Assets,OperatingSystem.IsWindows() ?
                StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
            throw new McpException("Open the matching imported project before using its models");
        var state=Expected(revision);
        if (edit && state.Playing) throw new McpException("Stop play before editing models");
        return state;
    }

    internal ModelPage Models(GameWorkspace game,string revision,uint offset=0,int limit=64)=>Access(()=>
    {
        var state=ModelState(game,revision,false);
        var library=project.Library;
        if (offset>library.Models || limit is <1 or >128) throw new ArgumentOutOfRangeException(nameof(limit));
        var items=new ModelAsset[Math.Min(library.Models-offset,(uint)limit)];
        for (uint i=0;i<items.Length;++i)
        {
            var item=project.ModelAt(offset+i);
            if (item.GameId!=game.Id) throw new McpException("This model belongs to another project");
            items[i]=item;
        }
        uint end=offset+(uint)items.Length;
        return new ModelPage(Describe(state),library,offset,items,end<library.Models ? end : 0);
    });

    internal (LibraryInfo Library,Project.Reload Request) BeginModel(GameWorkspace game,string revision)=>Access(()=>
    {
        var state=ModelState(game,revision,true);
        var current=project.Library;
        if (current.Packed) throw new McpException("Open a project with an editable asset library");
        return (current,project.BeginReload(state.Revision));
    });

    internal void CheckReview(GameWorkspace game,string revision)=>
        Access(()=>ModelState(game,revision,true));

    internal Snapshot PublishModel(GameWorkspace game,string revision,Project.Reload request,
                                   Action publish,CancellationToken cancel)=>Mutate(()=>
    {
        _=ModelState(game,revision,true);
        request.CommitModel(publish,cancel);
        game.UpdateLibraryMotion(project.Character!=null);
        return Describe(project.State);
    });

    internal async Task<PrefabEdit> PlaceModel(GameWorkspace game,string revision,uint index,Guid id,
                                               PrefabPlacement[] placements,CancellationToken cancel,
                                               Vector3? placeOn=null)
    {
        cancel.ThrowIfCancellationRequested();
        using var asset=await Access(()=>
        {
            var state=ModelState(game,revision,true);
            var expected=project.ModelAt(index);
            if (expected.Id!=id || expected.GameId!=game.Id)
                throw new McpException("Model selection changed. Inspect the library again");
            return project.ReadModelAsync(state.Revision,index,cancel);
        }).ConfigureAwait(false);
        if (asset.Id!=id || asset.GameId!=game.Id) throw new InvalidDataException("Model identity changed");
        if (placeOn is {} point)
        {
            if (placements.Length!=0) throw new ArgumentException("Supply either a drop point or explicit placements.");
            var bounds=Access(()=>project.ModelBounds(ModelState(game,revision,true).Revision,asset));
            // A camera or light assembly has no lower face. Drop its root
            // at the requested point, preserving all authored offsets.
            placements=[new(Local:Matrix4x4.CreateTranslation(bounds.HasGeometry ? point-bounds.BaseCenter : point))];
        }
        return AddInstances(revision,asset,placements,cancel);
    }
}

internal sealed partial class GameWorkspace
{
    private void CheckModelProject()
    {
        if (!EditableLibrary) throw new InvalidOperationException("Models require an imported project");
        var current=Open(Manifest);
        if (current.Id!=Id || !current.EditableLibrary || current.Name!=Name)
            throw new IOException("The project changed. Reopen it before adding a model");
    }

    private string ReviewFolder()
    {
        Regular(Root,true);
        Directory.CreateDirectory(Cache);
        Regular(Cache,true);
        string parent=Path.Combine(Cache,".model-"+Guid.NewGuid().ToString("N"));
        if (Directory.Exists(parent)) throw new IOException("Model staging directory already exists");
        Directory.CreateDirectory(parent);
        Regular(parent,true);
        return parent;
    }

    private void ReleaseReview(string parent)
    {
        try
        {
            if (!Directory.Exists(parent)) return;
            Regular(Root,true);
            Regular(Cache,true);
            Regular(parent,true);
            if (Path.GetDirectoryName(parent)!=Cache ||
                !Path.GetFileName(parent).StartsWith(".model-",StringComparison.Ordinal))
                throw new IOException("Unexpected model staging folder");
            Directory.Delete(parent,recursive:true);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        { Console.Error.WriteLine("Could not remove model staging files. "+error.Message); }
    }

    internal Task<ModelDraft> PrepareModel(SceneTools tools,string revision,string name,ModelSelection source,
                                         CancellationToken cancel=default,Guid? identity=null)=>Task.Run(async ()=>
    {
        if (string.IsNullOrWhiteSpace(name) || name.Length>Prefab.MaxNameBytes || name.Trim()!=name ||
            name.Any(char.IsControl) || Utf8.GetByteCount(name)>Prefab.MaxNameBytes ||
            !name.IsNormalized(NormalizationForm.FormC))
            throw new ArgumentException("Choose a model name of up to 256 UTF-8 bytes");
        var id=identity ?? Guid.NewGuid();
        if (id==Guid.Empty) throw new ArgumentException("A model ID cannot be empty");
        cancel.ThrowIfCancellationRequested();
        CheckModelProject();
        string mount="Model-"+id.ToString("N");
        string destination=Path.Combine(Path.GetDirectoryName(Assets)!,mount);
        if (Directory.Exists(destination) || File.Exists(destination))
            throw new IOException("A source with this model ID already exists");
        var (library,request)=tools.BeginModel(this,revision);
        string? parent=null;
        try
        {
            var watch=Stopwatch.StartNew();
            parent=ReviewFolder();
            string stage=Path.Combine(parent,mount);
            using var normalized=await ModelSource.Prepare(source.Source,checked((int)library.TextureSize),
                false,cancel).ConfigureAwait(false);
            using var added=request.PrepareModel(normalized.Path,stage,name,id,source.Scene,source.Meshes,cancel);
            normalized.Originals?.Stage(parent,cancel);
            cancel.ThrowIfCancellationRequested();
            tools.CheckReview(this,revision);
            var model=added.Assembly;
            var summary=new ModelReview(revision,id,name,Path.GetFileName(source.Source),source.Scene,added.Digest,
                library.Models,model.Objects,model.Meshes,model.Lights,added.Meshes,added.Materials,added.Files,added.FirstMesh,
                added.FirstMaterial,library.TextureSize,library.ChartDensity,false,added.Budget,
                Array.AsReadOnly(normalized.Warnings.Concat(added.Warnings).ToArray()),watch.Elapsed.TotalMilliseconds)
                {ImageLight=added.ImageLight};
            return new ModelDraft(this,tools,request,summary,parent,stage,destination,added.Recipe,normalized.Originals);
        }
        catch
        {
            request.Dispose();
            if (parent!=null) ReleaseReview(parent);
            throw;
        }
    },cancel);

    // One prepared candidate per project session. Keep the copied source
    // and immutable library through review. No lease or scene lock is held
    // while the creator decides. Only Accept can activate these files.
    internal sealed class ModelDraft(GameWorkspace game,SceneTools tools,Project.Reload request,
                                     ModelReview review,string parent,string stage,string destination,
                                     byte[] recipe,OriginalModel? originals) : IDisposable
    {
        internal ModelReview Review { get; }=review;
        private int taken;

        internal Task<ModelPublished> Accept(string digest,CancellationToken cancel=default,Action? staged=null)
        {
            if (digest!=Review.Digest) throw new InvalidOperationException("Review this model before importing it");
            if (Interlocked.CompareExchange(ref taken,1,0)!=0) throw new ObjectDisposedException(nameof(ModelDraft));
            try
            {
                return Task.Run(()=>
                {
                    try { return Publish(cancel,staged); }
                    finally { Release(); }
                });
            }
            catch { Release(); throw; }
        }

        private ModelPublished Publish(CancellationToken cancel,Action? staged)
        {
            cancel.ThrowIfCancellationRequested();
            using var lease=game.Lease();
            game.CheckModelProject();
            tools.CheckReview(game,Review.Revision);
            Regular(game.Cache,true);
            Regular(parent,true);
            Regular(stage,true);
            var prior=SceneStorage.Read(game.Assets);
            request.VerifyModel(prior.Bytes,recipe,cancel);
            Snapshot? state=null;
            var result=SceneStorage.WriteRecipe(prior.Scene,recipe,cancel,switchRecipe=>
            {
                staged?.Invoke();
                game.CheckModelProject();
                Regular(game.Cache,true);
                Regular(parent,true);
                Regular(stage,true);
                state=tools.PublishModel(game,Review.Revision,request,()=>
                {
                    originals?.Publish(parent,game.Root,cancel);
                    Directory.Move(stage,destination);
                    // Never remove a mount after an ambiguous replacement.
                    // Another reader or a displaced recipe may now need it.
                    try { switchRecipe(); }
                    catch (Exception error) when (error is IOException or UnauthorizedAccessException)
                    {
                        throw new IOException($"Model files were retained in {Path.GetFileName(destination)}. "+
                            "Check the library recipe and backup before continuing.",error);
                    }
                },cancel);
            });
            return new(state!,Review,Path.GetFileName(result.Scene.Backup)!,result.Warning);
        }

        private void Release()
        {
            request.Dispose();
            game.ReleaseReview(parent);
        }

        public void Dispose()
        {
            if (Interlocked.CompareExchange(ref taken,1,0)==0) Release();
        }
    }
}
