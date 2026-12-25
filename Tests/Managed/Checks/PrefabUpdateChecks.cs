using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2916)]
public sealed class SourceTile : Behaviour
{
    [Expose(1)] public int Amount;
    [Expose(2,Asset=AssetKind.Material)] public AssetReference Paint;
    [Expose(3)] public ObjectReference Target;
    [Expose(4)] public string Note="";
    [Expose(5)] public ObjectReference Child;
}

[Script(2917)]
public sealed class DestinationTile : Behaviour
{
    [Expose(1)] public int Amount;
    [Expose(22,Asset=AssetKind.Material),FormerField(2)] public AssetReference Paint;
    [Expose(3)] public ObjectReference Target;
    [Expose(4)] public string Note="";
    [Expose(5)] public ObjectReference Child;
}

internal static partial class GameplayChecks
{
    private static void PrefabUpdates(string empty)
    {
        static void Reject(Action operation)
        {
            try { operation(); }
            catch (Exception e) when (e is ArgumentException or InvalidOperationException) { return; }
            throw new Exception("Invalid prefab transfer or patch succeeded");
        }
        string Catalog(bool target)
        {
            string owner=target ? "Destination" : "Source";
            var file=Path.Combine(Path.GetDirectoryName(empty)!,owner+".assets.json");
            ulong[] meshIds=target ? [7,70] : [7];
            ulong[] materialIds=target ? [1,2,10,20,40,50,100,200,ulong.MaxValue] : [1,2,3,4,5];
            File.WriteAllText(file,System.Text.Json.JsonSerializer.Serialize(new {
                cosmicAssets=1,
                meshes=meshIds.Select(asset=>new { id=asset.ToString(),name=$"{owner} mesh {asset}",
                    source=$"{owner}/mesh/{asset}",slots=2 }),
                materials=materialIds.Select(asset=>new { id=asset.ToString(),name=$"{owner} material {asset}",
                    source=$"{owner}/material/{asset}" })
            }));
            return file;
        }
        using var source=new Project(Guid.NewGuid(),empty,typeof(SourceTile).Assembly,catalogFile:Catalog(false));
        Revision Source()=>source.State.Revision;
        source.CreateBatch(Source(),[
            new("Signal"),
            new("Tile",Mesh:new(7,[1,2]),Scripts:[2916],Fields:[
                new(2916,1,1),ScriptField.Asset(2916,2,3),ScriptField.Draft(2916,3,0),
                new(2916,4,"Original"),ScriptField.Draft(2916,5,2)]),
            new("Tile Light",ParentIndex:1,Light:new(Vector3.One,4,.1f))]);
        using var original=source.CapturePrefab(Source(),2,"Tile kit");
        source.SetComponents(Source(),2,new(7,[4,2]),null,null);
        source.PatchScriptFields(Source(),2,2916,[new(2916,1,2),ScriptField.Asset(2916,2,5)]);
        source.Rename(Source(),3,"Changed beam");
        source.Transform(Source(),3,2,Matrix4x4.CreateTranslation(3,4,0));
        using var revision=source.CapturePrefab(Source(),2,"Tile kit",original.Id);
        source.Create(Source(),"New child",2);
        using var expanded=source.CapturePrefab(Source(),2,"Tile kit",original.Id);

        using var game=new Project(Id,empty,typeof(DestinationTile).Assembly,catalogFile:Catalog(true));
        Revision Now()=>game.State.Revision;
        game.CreateBatch(Now(),[new("Other mesh",Mesh:new(7,[1,2])),new("Switch A"),new("Switch B")]);
        var old=game.State;
        PrefabAssetMap[] table=[
            new(AssetKind.Mesh,7,70),new(AssetKind.Material,1,10),new(AssetKind.Material,2,20),
            new(AssetKind.Script,2916,2917),new(AssetKind.Material,3,ulong.MaxValue),
            new(AssetKind.Material,4,40),new(AssetKind.Material,5,50)];
        Reject(()=>game.Instantiate(Now(),original,new(Inputs:[2])));
        Reject(()=>game.RemapPrefab(Now(),original,table[1..]));
        Reject(()=>game.RemapPrefab(Now(),original,table[..4]));
        Reject(()=>game.RemapPrefab(Now(),original,[..table,table[1]]));
        Reject(()=>game.RemapPrefab(Now(),original,[new(AssetKind.Mesh,7,99999),..table[1..]]));
        Reject(()=>game.RemapPrefab(Now(),original,[..table[..4],new(AssetKind.Material,3,99999),..table[5..]]));
        Reject(()=>game.RemapPrefab(Now(),original,[..table[..3],new(AssetKind.Script,2916,999999),..table[4..]]));
        var identity=Guid.NewGuid();
        using var asset=game.RemapPrefab(Now(),original,table,identity);
        using var decoded=Prefab.Decode(asset.Encode());
        using var next=game.RemapPrefab(Now(),revision,table,identity);
        using var structural=game.RemapPrefab(Now(),expanded,table,identity);
        Check(game.State==old && decoded.GameId==Id && decoded.Id==identity &&
            original.GameId!=decoded.GameId && decoded.Inputs[0].Script==2917,
            "Detached transfer altered scene, identity or input metadata");
        var placed=game.InstantiateBatch(Now(),decoded,[
            new(Name:"Placed",Inputs:[2]),new(Inputs:[3]),new(Inputs:[2])]);
        ulong a=placed.RootAt(0),b=placed.RootAt(1),c=placed.RootAt(2);
        ScriptField Read(ulong root,uint id)=>game.GetScriptFields(root,2917).Single(field=>field.Id==id);
        Check(game.Find(1).Mesh!.Asset==7 && game.Find(a).Mesh!.Asset==70 &&
            game.Find(a).Mesh!.Materials.SequenceEqual([10UL,20UL]) && Read(a,22).Text=="18446744073709551615" &&
            Read(a,3).Target==2 && Read(b,3).Target==3 && Read(a,5).Target==a+1 && Read(b,5).Target==b+1,
            "Prefab transfer confused colliding mesh, material, migrated field or scene IDs");
        game.SetComponents(Now(),a,new(70,[100,200]),null,null);
        game.PatchScriptFields(Now(),a,2917,[new(2917,1,10),new(2917,4,"Hand painted")]);
        PrefabTarget[] selected=[new(b,[3]),new(a,[2])];
        var unchanged=game.State;
        Reject(()=>game.PatchScriptFields(Now(),a,2917,[ScriptField.Asset(2917,22,99999)]));
        var issues=new PrefabConflict[2];
        Reject(()=>game.UpdatePrefabs(Now(),decoded,next,[selected[0],selected[0]]));
        Reject(()=>game.UpdatePrefabs(Now(),decoded,next,[new(a)]));
        Reject(()=>game.UpdatePrefabs(Now(),decoded,next,[new(a,[9999])]));
        Check(game.UpdatePrefabs(Now(),decoded,structural,selected,issues,PrefabPolicy.TakeSource) is
            { Applied:false,Conflicts:2 } && issues.All(issue=>issue.Property==PrefabProperty.Structure),
            "Structural conflict applied an ambiguous update");
        Check(game.UpdatePrefabs(Now(),decoded,next,selected,policy:PrefabPolicy.Preview) is
            { Applied:false,Objects:4,Conflicts:2 } &&
            game.UpdatePrefabs(Now(),decoded,next,selected,issues) is { Applied:false,Conflicts:2 } &&
            issues[0]==new PrefabConflict(a,a,0,0,PrefabProperty.Material) &&
            issues[1]==new PrefabConflict(a,a,2917,1,PrefabProperty.Field) &&
            game.State==unchanged && Read(b,1).Integer==1,
            "Preview or conflict detection mutated the first selected instance");
        Check(game.UpdatePrefabs(Now(),decoded,next,selected,issues,PrefabPolicy.KeepInstance) is
            { Applied:true,Objects:4,Conflicts:2 } && game.Find(a).Name=="Placed" &&
            game.Find(a).Mesh!.Materials.SequenceEqual([100UL,200UL]) && Read(a,1).Integer==10 &&
            Read(a,4).Text=="Hand painted" && Read(a,22).Text=="50" && game.Find(b+1).Name=="Changed beam" &&
            game.Find(a+1).World.M41==3 && game.Find(b).Mesh!.Materials[0]==40 && Read(b,1).Integer==2 &&
            game.Find(c).Mesh!.Materials[0]==10 && game.Find(c+1).Name=="Tile Light",
            "Selected update discarded disjoint overrides or leaked to other instances");
        Reject(()=>game.UpdatePrefabs(unchanged.Revision,decoded,next,selected));
        game.Undo(Now());
        Check(Read(a,22).Text=="18446744073709551615" && Read(b,1).Integer==1 &&
            game.Find(a+1).Name=="Tile Light" && game.Find(b+1).World.M41==0,"Batch update undo was partial");
        game.Redo(Now());
        Check(Read(b,1).Integer==2 && game.Find(a+1).Name=="Changed beam","Batch update redo was partial");
        Check(game.UpdatePrefabs(Now(),decoded,next,selected,issues,PrefabPolicy.TakeSource) is
            { Applied:true,Objects:1,Conflicts:2 } && game.Find(a).Mesh!.Materials.SequenceEqual([40UL,200UL]) &&
            Read(a,1).Integer==2 && Read(a,4).Text=="Hand painted" && Read(b,3).Target==3,
            "Source policy overwrote unrelated local values");
        var applied=game.State;
        Check(game.UpdatePrefabs(Now(),decoded,next,selected) is { Applied:true,Objects:0,Conflicts:0 } &&
            applied==game.State,"No-op update consumed history");
        game.Play(Now());
        game.Advance(Now(),1);
        game.Stop(Now());
        game.Transform(Now(),b+1,0,Matrix4x4.Identity);
        var broken=game.State;
        Check(game.UpdatePrefabs(Now(),next,decoded,selected,issues,PrefabPolicy.TakeSource) is
            { Applied:false,Conflicts:1 } && broken==game.State && Read(a,1).Integer==2,
            "Missing instance child did not block the entire operation");
    }
}
