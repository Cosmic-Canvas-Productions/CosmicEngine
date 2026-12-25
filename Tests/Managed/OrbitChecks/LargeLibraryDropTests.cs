using Avalonia;
using Avalonia.Automation;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int LargeLibraryDrop(string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh large library test folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=GameWorkspace.NewStudioProject(At("Game"),"Samples",false,32,0,camera:true);
        const int count=2055;
        var source=At("Dyes Ω.glb");
        var meshFile=At("Wall.obj");
        var paint=At("Swatch.png");
        File.WriteAllBytes(paint,GraphMap.Encode([69,92,195,255,255,248,255,255,123,33,1,255,119,124,199,255],2));
        // One mesh with lots of alternatives and a second model with
        // lots of simultaneously drawn, independently textured faces.
        void WritePalette(bool reverse)
        {
            int Index(int i)=>reverse ? count-1-i : i;
            var numbers=Enumerable.Range(0,count);
            var variants=numbers.Skip(1).Select(i=>new {name="Tint "+i});
            var mappings=numbers.Skip(1).Select(i=>new {material=Index(i),variants=new[]{i-1}});
            var materials=numbers.Select(Index).Select(i=>new {name="Tint "+i,doubleSided=true,
                pbrMetallicRoughness=new {baseColorTexture=new {index=0},
                    baseColorFactor=new[]{i/(float)count,.25f,reverse && i==count-1 ? 1f : .5f,1f}},
                emissiveFactor=new[]{.25f,0f,.5f},emissiveTexture=new {index=0}});
            var json=System.Text.Json.JsonSerializer.SerializeToUtf8Bytes(new {
                asset=new {version="2.0"},scene=0,scenes=new[]{new {nodes=new[]{0}}},nodes=new[]{new {mesh=0}},
                extensionsUsed=new[]{"KHR_materials_variants"},extensionsRequired=new[]{"KHR_materials_variants"},
                extensions=new {KHR_materials_variants=new {variants}},buffers=new[]{new {byteLength=60}},
                bufferViews=new[]{new {buffer=0,byteLength=60}},
                accessors=new object[]{new {bufferView=0,count=3,componentType=5126,type="VEC3",
                    min=new[]{0,0,0},max=new[]{1,1,0}},
                    new {bufferView=0,byteOffset=36,count=3,componentType=5126,type="VEC2"}},
                images=new[]{new {uri="Swatch.png"}},textures=new[]{new {source=0}},materials,
                meshes=new[]{new {name="Samples",primitives=new[]{new {attributes=new {POSITION=0,TEXCOORD_0=1},
                    material=Index(0),extensions=new {KHR_materials_variants=new {mappings}}}}}}
            });
            int text=(json.Length+3)&~3;
            using var stream=new BinaryWriter(File.Create(source));
            foreach (int n in new[]{0x46546C67,2,28+text+60,text,0x4E4F534A}) stream.Write(n);
            stream.Write(json);
            for (int i=json.Length;i<text;i++) stream.Write((byte)' ');
            stream.Write(60);
            stream.Write(0x004E4942);
            foreach (float n in new float[]{0,0,0,1,0,0,0,1,0,0,0,1,0,0,1}) stream.Write(n);
        }
        WritePalette(false);
        using (var obj=new StreamWriter(meshFile))
        using (var mtl=new StreamWriter(At("Wall.mtl")))
        {
            obj.WriteLine("mtllib Wall.mtl\no Tiles\nvt 0 0\nvt 1 0\nvt 0 1");
            for (int i=0;i<count;i++)
            {
                var x=i%48;
                var y=i/48;
                obj.WriteLine($"v {x} {y} 0\nv {x+1} {y} 0\nv {x} {y+1} 0\nusemtl Tile{i}\nf -3/1 -2/2 -1/3");
                mtl.WriteLine(FormattableString.Invariant($"newmtl Tile{i}\nKd {i/(float)count:R} 0.6 0.8\nmap_Kd Swatch.png"));
            }
        }
        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--validation","--cache",
            At("Cache"),"--profile",At("Profile"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            var pane=host.ProjectPane;
            var p=s.Project;
            var scene=host.Scene;
            string Issues()=>string.Join('\n',s.Activity.Entries().Where(row=>row.State==ActivityState.Failed)
                .Select(row=>row.Title+" · "+row.Detail));
            async Task Frame()
            {
                await Until(()=>scene.Failed || scene.Loaded && scene.Displayed==scene.CameraVersion &&
                    scene.Shown.Stamp==p.State.Revision,"Scene did not settle.",180);
                Require(!scene.Failed && scene.Shown.Errors==0,"Scene drop failed rendering.");
                await Flush();
            }
            Require(pane.CanImport && p.State.Count==1 && p.At(0).Camera!=null,"Studio did not open an editable project. "+s.CompilerOutput);
            await Frame();
            var region=scene.Region();
            var point=new Point(region.Left+.58*region.Width,region.Top+.57*region.Height);
            uint index=p.Library.Models;
            await DropFiles(host,scene.Area,point,DragDropEffects.Copy,source);
            await Until(()=>!pane.Importing && (p.Library.Models>index || Issues()!=""),"Scene drop timed out.",180);
            Require(!pane.Reviewing && host.OwnedWindows.Count==0 && p.Library.Models==index+1 && s.Selection.Count==1,
                "Large palette drop required intervention. "+Issues());
            var selected=s.Selection.Single();
            var model=p.ModelAt(index);
            await Frame();
            ulong[] Meshes()=>Enumerable.Range(0,checked((int)p.State.Count)).Select(i=>p.At((uint)i))
                .Where(o=>o.Mesh!=null).OrderBy(o=>o.Mesh!.Asset).Select(o=>o.Id).ToArray();
            var id=Meshes().Single();
            var mesh=p.Find(id).Mesh!;
            var palette=p.MaterialVariants(mesh.Asset).Variants;
            Require(palette.Count==count-1 && palette.Select(v=>v.Slots.Single().Material).Distinct().Count()==count-1,
                "Large library lost a slot or finish.");
            var last=palette[^1].Slots.Single().Material;
            s.Select(selected);
            await Flush();
            var choice=host.Inspector.Root.GetVisualDescendants().OfType<ComboBox>()
                .Single(c=>c.IsEffectivelyVisible && AutomationProperties.GetName(c)=="Material variant · Variant");
            choice.SelectedIndex=count-1;
            await Frame();
            void VerifyChoice()=>Require(p.Find(id).Mesh!.Materials.Single()==last,
                "The last variant picked the wrong material or lost its binding. "+Issues());
            VerifyChoice();
            await s.Save();
            WritePalette(true);
            pane.Browse(Shelf.Models);
            await pane.ReimportOriginal(pane.Matches.Single(x=>x.Model?.Id==model.Id));
            await Frame();
            VerifyChoice();
            var high=p.Library.Models;
            await DropFiles(host,scene.Area,new Point(region.Left+.72*region.Width,point.Y),DragDropEffects.Copy,meshFile);
            await Until(()=>!pane.Importing && (p.Library.Models>high || Issues()!=""),"OBJ drop timed out.",180);
            Require(!pane.Reviewing && host.OwnedWindows.Count==0 && p.Library.Models==high+1 && s.Selection.Count==1,
                "The tiled OBJ required intervention. "+Issues());
            await Frame();
            var tiles=Meshes().Where(item=>item!=id).ToArray();
            ulong[] Assignments()=>tiles.SelectMany(item=>p.Find(item).Mesh!.Materials).ToArray();
            var assigned=Assignments();
            Require(assigned.Distinct().Count()==count,"OBJ lost material assignments.");
            VerifyChoice();
            await s.Save();
            await pane.Operations.Reload(s.Token);
            await Frame();
            VerifyChoice();
            Require(Assignments().SequenceEqual(assigned),"Loading changed a material slot.");
            Require((await pane.Operations.Check(s.Token,true)).Length==0,"Large library dependencies failed validation.");
            await ExportModel(s,output,ModelSnapshot(s.Project));
            await VerifyModelPlayer(output,true,s.Token);
            using var scripts=new ScriptSource(At("Published/Scripts/Game.dll"));
            using var packed=scripts.Open(At("Published/Assets/Game.scene.json"),null,
                At("Published/Assets/Game.cpack"),s.Game!.Id);
            Require(packed.Find(id).Mesh!.Materials.Single()==last &&
                packed.MaterialVariants(mesh.Asset).Variants.Count==count-1 &&
                tiles.SelectMany(item=>packed.Find(item).Mesh!.Materials).SequenceEqual(assigned),
                "Exported game lost a named finish or a simultaneously drawn material.");
            Require(Issues()=="","Unexpected Studio errors. "+Issues());
            Console.WriteLine($"Passed two {count}-material drops, palette reversal, reload and Player export.");
        });
    }
}
