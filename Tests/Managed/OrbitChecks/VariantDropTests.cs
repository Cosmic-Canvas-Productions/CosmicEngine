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
    // Two slots share their default material. Odd-numbered finishes
    // change both, even-numbered ones change just the first. A local
    // edit to the remaining slot must survive every change of finish.
    private static void VariantPalette(string path,bool reverse)
    {
        const int count=36;
        int Material(int i)=>reverse ? count+2-i : i;
        int Variant(int i)=>reverse ? count-1-i : i;
        var image=GraphMap.Encode([32,48,128,255,42,128,95,255,39,255,12,255,214,78,94,255],2);
        var accessors=new List<object>();
        var attributes=new Dictionary<string,int>();
        object Position(int i)=>new {bufferView=0,byteOffset=36*i,count=3,componentType=5126,type="VEC3",
            min=new[]{i,0,0},max=new[]{i+1,1,0}};
        for (int i=0;i<3;i++) accessors.Add(Position(i));
        for (int i=0;i<count;i++)
        {
            attributes["TEXCOORD_"+i]=accessors.Count;
            accessors.Add(new {bufferView=0,byteOffset=108+24*i,count=3,componentType=5126,type="VEC2"});
        }
        object Transform(int set,float u)=>new {KHR_texture_transform=new {
            texCoord=set,offset=new[]{u,.375f},scale=new[]{.625f,1.25f},rotation=.8125f}};
        object Texture(int set,float u)=>new {index=0,extensions=Transform(set,u)};
        object Paint(int i)
        {
            // Identical declarations with distinct variant roles. One
            // acquires an independent factor on reimport.
            if (i is 0 or 1)
                return new {name="Matching",pbrMetallicRoughness=new {baseColorTexture=Texture(0,.25f)}};
            if (i is 2 or 4)
                return new {name="Twin",pbrMetallicRoughness=new {baseColorTexture=Texture(2,.5f),
                    metallicRoughnessTexture=Texture(1,.125f),metallicFactor=reverse && i==4 ? .25f : .5f}};
            // A second pair even shares its display label and affected
            // slots. Its differing source declarations are the only tie-break.
            return new {name=i is 6 or 8 ? "Ink" : "Print "+i,alphaMode="MASK",pbrMetallicRoughness=new {
                metallicFactor=i==6 ? .125f : i==8 ? reverse ? .875f : .75f : 0f,
                baseColorTexture=Texture(i,i/128f)},extensions=new {
                    KHR_materials_clearcoat=new {clearcoatFactor=.625f,clearcoatRoughnessTexture=Texture(4,.25f)},
                    KHR_materials_specular=new {specularTexture=Texture(i,.875f)},
                    COSMIC_material_maps=new {opacityTexture=new {index=0,channel="g",complement=true,
                        scale=.75f,extensions=Transform(i,.125f)}}}};
        }
        var paints=new List<object> {new {name="Backing"},new {name="Trim"}};
        paints.AddRange(Enumerable.Range(0,count).Select(Paint));
        paints.Add(new {name="Lining",pbrMetallicRoughness=new {baseColorTexture=Texture(1,.125f)}});
        if (reverse) paints.Reverse();
        object Primitive(int slot)
        {
            var attrs=new Dictionary<string,int>(attributes) {["POSITION"]=slot};
            if (slot==2) return new {attributes=new {POSITION=slot},material=Material(1)};
            var mappings=Enumerable.Range(0,count).Where(i=>slot==0 || i%2!=0)
                .Select(i=>new {material=Material(slot==1 && i==1 ? count+2 : i+2),variants=new[]{Variant(i)}});
            return new {attributes=attrs,material=Material(0),extensions=new {KHR_materials_variants=new {mappings}}};
        }
        var variants=Enumerable.Range(0,count).Select(Variant)
            .Select(i=>new {name=i<2 ? "Original" : i is 6 or 8 ? "Ink" : "Look "+i});
        const int bytes=108+24*count;
        var json=System.Text.Json.JsonSerializer.SerializeToUtf8Bytes(new {
            asset=new {version="2.0"},scene=0,scenes=new[]{new {nodes=new[]{0}}},nodes=new[]{new {mesh=0}},
            extensionsUsed=new[]{"KHR_materials_variants","KHR_texture_transform","KHR_materials_clearcoat",
                "KHR_materials_specular","COSMIC_material_maps"},extensionsRequired=new[]{"KHR_materials_variants"},
            extensions=new {KHR_materials_variants=new {variants}},buffers=new[]{new {byteLength=bytes+image.Length}},
            bufferViews=new object[]{new {buffer=0,byteLength=bytes},new {buffer=0,byteOffset=bytes,byteLength=image.Length}},
            accessors,images=new[]{new {bufferView=1,mimeType="image/png"}},textures=new[]{new {source=0}},
            materials=paints,meshes=new[]{new {name="Palette",primitives=Enumerable.Range(0,3).Select(i=>Primitive(reverse ? 2-i : i))}}
        });
        int text=(json.Length+3)&~3,binary=(bytes+image.Length+3)&~3;
        using var output=new BinaryWriter(File.Create(path));
        output.Write(0x46546C67);
        output.Write(2);
        output.Write(28+text+binary);
        output.Write(text);
        output.Write(0x4E4F534A);
        output.Write(json);
        for (int i=json.Length;i<text;i++) output.Write((byte)' ');
        output.Write(binary);
        output.Write(0x004E4942);
        for (int i=0;i<3;i++) foreach (float n in new float[]{i,0,0,i+1,0,0,i,1,0}) output.Write(n);
        for (int i=0;i<count;i++) foreach (float n in new float[]{i,0,1,i,0,1}) output.Write(n);
        output.Write(image);
        for (int i=bytes+image.Length;i<binary;i++) output.Write((byte)0);
    }

    private static int VariantDrop(string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh material variant test folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=GameWorkspace.NewStudioProject(At("Game"),"Wardrobe",false,64,0,camera:true);
        var source=At("Linen Ω.gltf");
        var image=At("Pigment.png");
        File.WriteAllBytes(image,GraphMap.Encode([80,192,50,255],1));
        var vertices=new byte[60];
        Buffer.BlockCopy(new float[]{0,0,0,1,0,0,0,1,0,0,0,1,0,0,1},0,vertices,0,60);
        File.WriteAllBytes(At("Shape.bin"),[..vertices,..Enumerable.Repeat((byte)255,12)]);
        File.WriteAllBytes(At("Mapped.bin"),vertices[36..]);
        File.WriteAllBytes(At("Tint.bin"),[35,80,31,255,255,0,40,255,80,0,255,255]);
        File.WriteAllBytes(At("Thread.bin"),vertices[..12]);
        File.WriteAllBytes(At("Lot.bin"),[31,12]);
        File.WriteAllBytes(At("Glaze.png"),GraphMap.Encode([95,75,118,192],1));
        string[] retained=["Mapped.bin","Tint.bin","Thread.bin","Lot.bin","Glaze.png"];
        File.WriteAllText(source,"""
        {
          "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
          "extensionsUsed":["KHR_materials_variants","KHR_texture_transform","EXT_mesh_gpu_instancing","KHR_materials_specular"],
          "extensionsRequired":["KHR_materials_variants"],
          "extensions":{"KHR_materials_variants":{"variants":[{"name":"Forest α"},{"name":"Snow"}]}},
          "nodes":[{"mesh":0,"extensions":{"EXT_mesh_gpu_instancing":{"attributes":{"TRANSLATION":6,"_LOT":5}}}},
            {"mesh":1,"translation":[1.25,0,0]}],
          "buffers":[{"uri":"Shape.bin","byteLength":72},{"uri":"Mapped.bin","byteLength":24},
            {"uri":"Tint.bin","byteLength":12},{"uri":"Thread.bin","byteLength":12},{"uri":"Lot.bin","byteLength":2}],
          "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24},
            {"buffer":1,"byteLength":24},{"buffer":2,"byteLength":12},{"buffer":3,"byteLength":12},{"buffer":4,"byteLength":2},{"buffer":0,"byteOffset":60,"byteLength":12}],
          "accessors":[{"bufferView":0,"count":3,"componentType":5126,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
            {"bufferView":1,"count":3,"componentType":5126,"type":"VEC2"},
            {"bufferView":2,"count":3,"componentType":5126,"type":"VEC2"},
            {"bufferView":3,"count":3,"componentType":5121,"type":"VEC4","normalized":true},
            {"bufferView":4,"count":3,"componentType":5126,"type":"SCALAR"},
            {"bufferView":5,"count":1,"componentType":5123,"type":"SCALAR"},
            {"bufferView":0,"count":1,"componentType":5126,"type":"VEC3"},
            {"bufferView":6,"count":3,"componentType":5121,"type":"VEC4","normalized":true}],
          "images":[{"uri":"Pigment.png"},{"uri":"Glaze.png"}],"textures":[{"source":0},{"source":1}],
          "materials":[{"name":"Cotton"},{"name":"Bronze"},
            {"name":"Moss","extensions":{"KHR_materials_specular":{"specularTexture":{"index":1}}},
              "pbrMetallicRoughness":{"metallicFactor":0,"baseColorTexture":{"index":0,"texCoord":2,
              "extensions":{"KHR_texture_transform":{"offset":[0.25,0.125]}}}}},
            {"name":"Snow","pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1],"metallicFactor":0}}],
          "meshes":[
            {"name":"Cloth","primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":1,"TEXCOORD_2":2,"COLOR_0":7,"COLOR_1":3,"_THREAD":4},"material":0,
              "extensions":{"KHR_materials_variants":{"mappings":[{"material":2,"variants":[0]},
                {"material":3,"variants":[1]}]}}}]},
            {"name":"Metal","primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":1,"TEXCOORD_2":2},"material":1,
              "extensions":{"KHR_materials_variants":{"mappings":[{"material":2,"variants":[0]}]}}}]}]
        }
        """);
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
                    scene.Shown.Stamp==p.State.Revision,"Scene did not settle.",120);
                Require(!scene.Failed && scene.Shown.Errors==0,"Scene drop failed rendering.");
                await Flush();
            }
            Require(pane.CanImport && p.State.Count==1 && p.At(0).Camera!=null,"Studio did not open an editable project. "+s.CompilerOutput);
            await Frame();
            var region=scene.Region();
            var point=new Point(region.Left+.58*region.Width,region.Top+.57*region.Height);
            uint index=p.Library.Models;
            await DropFiles(host,scene.Area,point,DragDropEffects.Copy,source);
            await Until(()=>!pane.Importing && (p.Library.Models>index || Issues()!=""),"Scene drop timed out.",120);
            Require(!pane.Reviewing && host.OwnedWindows.Count==0 && p.Library.Models==index+1 && s.Selection.Count==1,
                "Variant scene drop required intervention. "+Issues());
            var root=s.Selection.Single();
            await Frame();
            var linen=p.ModelAt(index);
            pane.Browse(Shelf.Models);
            await pane.ReimportOriginal(pane.Matches.Single(x=>x.Model?.Id==linen.Id));
            await Frame();
            s.Select(root);
            await Flush();
            var files=Enumerable.Range(1,checked((int)p.Library.Files)-1)
                .Select(i=>p.SourceAt((uint)i).Path).ToArray();
            foreach (var name in retained)
            {
                var path=files.Single(file=>Path.GetFileName(file)==name);
                Require(File.ReadAllBytes(Path.Combine(Path.GetDirectoryName(s.Game!.Assets)!,path))
                    .SequenceEqual(File.ReadAllBytes(At(name))),"Reimport changed "+name);
            }
            ulong Material(string name)=>s.Assets.Single(a=>a.Kind==AssetKind.Material && a.Name==name).Id;
            ulong[] Meshes()=>Enumerable.Range(0,checked((int)p.State.Count)).Select(i=>p.At((uint)i))
                .Where(o=>o.Mesh!=null).OrderBy(o=>o.Mesh!.Asset).Select(o=>o.Id).ToArray();
            ulong[] Slots(ulong[] objects)=>objects.Select(id=>p.Find(id).Mesh!.Materials.Single()).ToArray();
            ulong[] ids=Meshes();
            ulong[] original=Slots(ids);
            var moss=Material("Moss");
            var snow=Material("Snow");
            Require(ids.Length==2 && original.ToHashSet().SetEquals([Material("Cotton"),Material("Bronze")]),
                "Variant assignment changed originals.");
            host.Invoke("duplicate");
            await Frame();
            var copy=Meshes().Except(ids).ToArray();
            Require(copy.Length==2 && Slots(copy).SequenceEqual(original),"Initial duplicate lost original assignments.");
            var duplicate=s.Selection.Single();
            string[] Children(ulong id)=>Enumerable.Range(0,checked((int)p.State.Count)).Select(i=>p.At((uint)i))
                .Where(o=>o.Parent==id).Select(o=>o.Name).ToArray();
            Require(duplicate!=root && Children(root).SequenceEqual(Children(duplicate)),
                "Duplicating the imported model reordered its child objects.");
            var offset=p.Find(root).Local.Translation;
            s.Edit((tools,r)=>tools.Position(r,duplicate.ToString(),offset.X-2.65f,offset.Y,offset.Z));
            await Frame();
            s.Select(root);
            await Flush();
            ComboBox Choice()=>host.Inspector.Root.GetVisualDescendants().OfType<ComboBox>()
                .Single(c=>c.IsEffectivelyVisible && AutomationProperties.GetName(c)=="Material variant · Variant");
            void AssertChoice(int row)
            {
                ulong[] expected=row switch
                {
                    1=>[moss,moss],
                    2=>original.Select(id=>id==Material("Cotton") ? snow : id).ToArray(),
                    _=>original
                };
                Require(Slots(ids).SequenceEqual(expected) && Slots(copy).SequenceEqual(original) &&
                    Choice().SelectedIndex==row,"Wrong variant or changed a separate instance. "+Issues());
            }
            async Task Choose(int row)
            {
                Choice().SelectedIndex=row;
                await Frame();
                AssertChoice(row);
            }
            Require(Choice().Items.Cast<string>().SequenceEqual(["Original","Forest α","Snow"]),
                "Missing material variant names.");
            AssertChoice(0);
            await Choose(1);
            await Choose(2);
            host.Invoke("undo");
            await Frame();
            AssertChoice(1);
            host.Invoke("redo");
            await Frame();
            AssertChoice(2);
            await Choose(0);
            await Choose(1);
            StudioWindow.Capture(host.Shell,At("Variants.png"));
            await s.Save();
            await pane.Operations.Reload(s.Token);
            p=s.Project;
            await Frame();
            s.Select(root);
            await Flush();
            AssertChoice(1);
            // The binary form exercises high source sets and overlapping
            // assignments through Studio's actual drop and graph workflows.
            var binary=At("Palette.glb");
            VariantPalette(binary,false);
            var ordinal=p.Library.Models;
            await DropFiles(host,scene.Area,new Point(region.Left+.72*region.Width,point.Y),DragDropEffects.Copy,binary);
            await Until(()=>!pane.Importing && (p.Library.Models>ordinal || Issues()!=""),"Palette drop timed out.",120);
            Require(!pane.Reviewing && host.OwnedWindows.Count==0 && p.Library.Models==ordinal+1 &&
                s.Selection.Count==1,"Palette drop required intervention. "+Issues());
            var selected=s.Selection.Single();
            var model=p.ModelAt(ordinal);
            await Frame();
            var instance=Meshes().Single(id=>p.Find(id).Mesh!.Materials.Length==3);
            var mesh=p.Find(instance).Mesh!;
            var palette=p.MaterialVariants(mesh.Asset).Variants;
            var choices=palette.Select(variant=>variant.Slots[0].Material).ToArray();
            Require(palette.Count==36 && choices.Distinct().Count()==36 &&
                mesh.Materials[0]==mesh.Materials[1] && Choice().Items.Cast<string>().Distinct().Count()==37 &&
                Choice().Items.Cast<string>().Take(3).SequenceEqual(["Original","Original (1)","Original (2)"]),
                "Duplicate slots, labels or finish declarations collapsed.");
            ulong backing=mesh.Materials[0],high=choices[35];
            p.SetComponents(p.State.Revision,instance,new(mesh.Asset,[backing,backing,moss]),null,null);
            s.Refresh();
            await Frame();
            async Task Swatch(int row,ulong first,ulong second)
            {
                Choice().SelectedIndex=row;
                await Frame();
                Require(Choice().SelectedIndex==row && p.Find(instance).Mesh!.Materials.SequenceEqual([first,second,moss]) &&
                    Slots(ids).All(id=>id==moss) && Slots(copy).SequenceEqual(original),
                    "A finish affected the wrong material slots. "+Issues());
            }
            await Swatch(2,choices[1],Material("Lining"));
            await Swatch(3,choices[2],backing);
            await Swatch(5,choices[4],backing);
            await Swatch(0,backing,backing);
            await Swatch(36,high,high);
            using var before=Host.ReadSource(s,high,s.Token);
            Require(before?.Properties.Mappings?.Inputs is {Length:4} inputs &&
                inputs.Contains(new SourceTransform(35,35/128f,.375f,.625f,1.25f,.8125f)) &&
                inputs.Contains(new SourceTransform(35,.125f,.375f,.625f,1.25f,.8125f)) &&
                before.Properties.Scalars.Opacity is {Channel:1,Scale:.75f,Invert:false} opacity &&
                (opacity.Sampler&65536)!=0,"High UV source, affine mapping or complemented opacity was lost.");
            await s.Save();
            // Exercise an older project that recorded default material
            // IDs but no per-primitive identities. Its accepted source
            // still provides the evidence needed for a safe migration.
            var accepted=s.Game!;
            var stamp=s.Tools.Status().Revision;
            await s.Activity.Run("Prepare legacy palette",job=>Task.Run(()=>
            {
                using var lease=accepted.ContentLease();
                return new RecipeWriter(s).Apply(accepted,stamp,doc=>
                {
                    var item=doc["sources"]!.AsArray().Single(row=>row!["file"]!.GetValue<string>().EndsWith("Palette.glb",StringComparison.Ordinal));
                    Require(item!["meshes"]![0]!.AsObject().Remove("slotBindings"),"Missing native primitive role table.");
                    int removed=0;
                    foreach (var material in item["materials"]!.AsArray())
                        if (material!.AsObject().Remove("bindingEvidence")) removed++;
                    Require(removed>=2,"Missing identities on the matching declarations.");
                },job);
            },job.Token),s.Token);
            await Frame();
            VariantPalette(binary,true);
            pane.Browse(Shelf.Models);
            await pane.ReimportOriginal(pane.Matches.Single(x=>x.Model?.Id==model.Id));
            await Frame();
            s.Select(selected);
            await Flush();
            using (var recipe=System.Text.Json.JsonDocument.Parse(File.ReadAllBytes(accepted.Assets)))
            {
                var item=recipe.RootElement.GetProperty("sources").EnumerateArray().Single(row=>
                    row.GetProperty("file").GetString()!.EndsWith("Palette.glb",StringComparison.Ordinal));
                Require(item.GetProperty("meshes")[0].GetProperty("slotBindings").GetArrayLength()==3,
                    "Legacy recipe did not recover its primitive identities.");
                Require(item.GetProperty("materials").EnumerateArray().Count(row=>
                    row.TryGetProperty("bindingEvidence",out var evidence) && evidence.GetArrayLength()==2)>=2,
                    "Legacy recipe did not recover the matching declarations.");
            }
            var reordered=p.MaterialVariants(mesh.Asset).Variants;
            Require(reordered.Count==palette.Count && reordered[0].Name=="Look 35" &&
                Enumerable.Range(0,36).All(i=>reordered[35-i].Slots.SequenceEqual(palette[i].Slots)) &&
                Choice().SelectedIndex==1 && p.Find(instance).Mesh!.Materials.SequenceEqual([high,high,moss]),
                "Reimport changed a named finish or forgot the active assignment.");
            using var twinA=Host.ReadSource(s,choices[2],s.Token);
            using var twinB=Host.ReadSource(s,choices[4],s.Token);
            Require(twinA?.Properties.Finish.Y==.5f && twinB?.Properties.Finish.Y==.25f,
                "Reimport edited the wrong duplicate declaration.");
            using var inkA=Host.ReadSource(s,choices[6],s.Token);
            using var inkB=Host.ReadSource(s,choices[8],s.Token);
            Require(inkA?.Properties.Finish.Y==.125f && inkB?.Properties.Finish.Y==.875f,
                "Reimport exchanged the appearances of two identically labelled finishes.");
            using var after=Host.ReadSource(s,high,s.Token);
            CompareInputs(before,after,"Reordered palette");
            var book=new GraphLibrary(s);
            using var draft=book.Fork(high,"Palette copy",s.Token);
            var publication=await book.Publish(draft,s.Tools.Status().Revision,s.Token);
            ulong fork=ulong.Parse(publication.Document.Graph.Instances[0].Material);
            using var published=Host.ReadSource(s,fork,s.Token);
            CompareInputs(before,published,"Palette publication");
            using var reopen=book.Open(fork,s.Token);
            Require(reopen.Graph.Native==before!.Properties,"Reopened graph lost the imported texture mappings.");
            await s.Save();
            await pane.Operations.Reload(s.Token);
            p=s.Project;
            await Frame();
            using var saved=Host.ReadSource(s,fork,s.Token);
            CompareInputs(before,saved,"Reloaded palette");
            s.Select(selected);
            await Flush();
            await Swatch(1,high,high);
            StudioWindow.Capture(host.Shell,At("Palette.png"));
            Require((await pane.Operations.Check(s.Token,true)).Length==0,"Variant dependencies failed validation.");
            await ExportModel(s,output,ModelSnapshot(s.Project));
            void VerifyLots(string path)
            {
                using var doc=System.Text.Json.JsonDocument.Parse(File.ReadAllBytes(path));
                var lots=doc.RootElement.GetProperty("objects").EnumerateArray()
                    .Where(obj=>obj.TryGetProperty("mesh",out var value) && value.TryGetProperty("instanceAttributes",out _))
                    .Select(obj=>obj.GetProperty("mesh").GetProperty("instanceAttributes").EnumerateArray()
                        .Single(a=>a.GetProperty("name").GetString()=="_LOT")).ToArray();
                Require(lots.Length==2 && lots.All(a=>a.GetProperty("componentType").GetInt32()==5123 &&
                    a.GetProperty("values")[0].GetInt32()==0x0c1f),"Variant selection changed a per-instance channel in "+path);
            }
            VerifyLots(At("Game/Assets/Game.scene.json"));
            VerifyLots(At("Published/Assets/Game.scene.json"));
            await VerifyModelPlayer(output,true,s.Token);
            using var scripts=new ScriptSource(At("Published/Scripts/Game.dll"));
            using var packed=scripts.Open(At("Published/Assets/Game.scene.json"),null,
                At("Published/Assets/Game.cpack"),s.Game!.Id);
            var names=ids.SelectMany(id=>packed.MaterialVariants(packed.Find(id).Mesh!.Asset).Variants)
                .Select(x=>x.Name).ToHashSet();
            Require(names.SetEquals(["Forest α","Snow"]) && ids.All(id=>packed.Find(id).Mesh!.Materials.Single()==moss)
                && copy.Select(id=>packed.Find(id).Mesh!.Materials.Single()).SequenceEqual(original),
                "Exported game lost a material variant or its assignments.");
            Require(packed.Find(instance).Mesh!.Materials.SequenceEqual([high,high,moss]) &&
                packed.MaterialVariants(mesh.Asset).Variants.Count==36,"Export lost the GLB palette.");
            using var packedCopy=Host.ReadSource(packed,fork,s.Token,out _);
            CompareInputs(before,packedCopy,"Exported palette");
            Require(Issues()=="","Unexpected Studio errors. "+Issues());
            Console.WriteLine("Passed glTF and GLB variants, partial bindings, placement isolation, undo, source reorder, legacy slot migration, auxiliary and instance channels, graph publication, reload and export.");
        });
    }
}
