using System.Diagnostics;
using System.Security.Cryptography;
using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int GraphScaleChecks(string output,int side)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh material check folder.");
        Directory.CreateDirectory(output);
        string source=Path.Combine(output,"Signal.gltf"),folder=Path.Combine(output,"Workshop");
        using (var data=new BinaryWriter(File.Create(Path.Combine(output,"Panel.bin"))))
        {
            foreach (float n in new float[]{-1,-1,0,1,-1,0,1,1,0,-1,1,0,0,0,1,0,1,1,0,1}) data.Write(n);
            foreach (ushort n in new ushort[]{0,1,2,0,2,3}) data.Write(n);
        }
        File.WriteAllBytes(Path.Combine(output,"Light.png"),GraphMap.Encode([
            18,80,40,210,210,14,30,192,60,150,240,128,20,48,136,250],2));
        File.WriteAllText(source,"""
        {
          "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
          "extensionsUsed":["KHR_materials_emissive_strength"],
          "nodes":[{"mesh":0,"name":"Signal"}],
          "buffers":[{"uri":"Panel.bin","byteLength":92}],
          "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":32},
            {"buffer":0,"byteOffset":80,"byteLength":12}],
          "accessors":[{"bufferView":0,"count":4,"componentType":5126,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
            {"bufferView":1,"count":4,"componentType":5126,"type":"VEC2"},
            {"bufferView":2,"count":6,"componentType":5123,"type":"SCALAR"}],
          "images":[{"uri":"Light.png"}],"samplers":[{"magFilter":9728,"minFilter":9728,"wrapS":33071,"wrapT":33648}],
          "textures":[{"source":0,"sampler":0},{"source":0}],
          "materials":[{"name":"Overlay","alphaMode":"BLEND","pbrMetallicRoughness":{"baseColorTexture":{"index":0}},
             "emissiveFactor":[0.125,0.25,1],"emissiveTexture":{"index":1,"texCoord":1},
             "extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":4}},
             "occlusionTexture":{"index":0,"strength":0.5}}],
          "meshes":[{"name":"Plate","primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":1},
             "indices":2,"material":0}]}]
        }
        """);
        GameWorkspace.FromModel(folder,"Workshop",new(source,side,0)).GetAwaiter().GetResult();
        return Program.Launch(["--project",folder,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--check",Path.Combine(output,"Checks"),"--validation"],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var book=new GraphLibrary(s);
            var mesh=p.Find(1).Mesh!;
            ulong original=mesh.Materials.Single();
            string Stamp()=>s.Tools.Status().Revision;
            static string Hash(byte[] bytes)=>Convert.ToHexString(SHA256.HashData(bytes));
            var copied=await Task.Run(()=>book.Fork(original,"Duplicate",s.Token));
            Require(copied.Graph.Channels?.Source is { Blend:1, Lighting:1, Blue:4, ColorSampler:>0, EmissionSampler:>=256 },
                "Fork lost alpha blending, emission, sampling or the secondary UV layout.");
            var maps=copied.Maps;
            var graph=copied.Graph.AddInstance("Relief");
            string large=Path.Combine(output,"TiledNormal.png");
            using (var pixels=new SKBitmap(8192,4096,SKColorType.Rgba8888,SKAlphaType.Opaque))
            {
                pixels.Erase(new SKColor(144,144,250));
                using var file=File.Create(large);
                Require(pixels.Encode(file,SKEncodedImageFormat.Png,100),"Failed to write a large normal.");
            }
            var normal=await Task.Run(()=>GraphMap.Read(large,source:true));
            Require(normal.Bytes==normal.EncodedBytes,"The retained graph held an unneeded 8K pixel buffer.");
            maps.Add(normal.Digest,normal);
            graph=graph.Set(1,graph.Current(3,1) with {Map=normal.Digest});
            var preview=new SurfaceProgram(graph,1,maps).Bake(256,s.Token);
            Require(Host.DrawGraph(s,mesh.Asset,preview,128,0,0).Length==128*128*4,"No preview.");
            var result=await book.Publish(copied with {Graph=graph},Stamp(),s.Token);
            Require(result.Side==side && result.BakedOutputs==0,"Publication resampled an original texture.");
            ulong fork=ulong.Parse(result.Document.Graph.Instances[0].Material);
            ulong variant=ulong.Parse(result.Document.Graph.Instances[1].Material);
            var reopened=await Task.Run(()=>book.Open(variant,s.Token));
            Require(reopened.Graph.Current(3,1).Map==normal.Digest && reopened.Graph.Current(3,0).Map!=normal.Digest &&
                reopened.Graph.Channels==copied.Graph.Channels,"Graph channels or per-instance maps changed after reopening.");
            await Task.Run(()=>
            {
                (string Base,string Surface,string Aux,SurfaceChannels State) Digest(ulong id)
                {
                    var value=BakedSurface.Read(s,id);
                    return (Hash(value.Base),Hash(value.Packed),Hash(value.Lighting!),value.Channels);
                }
                var start=Digest(original);
                var after=Digest(fork);
                var altered=Digest(variant);
                Require(start==after,"Original and fork disagree. "+start+" and "+after);
                Require(start.Base==altered.Base && start.Surface!=altered.Surface && start.Aux==altered.Aux &&
                    start.State==altered.State,"A normal override changed unrelated channels.");
                var source=Host.ReadSource(s,original,s.Token);
                CompareInputs(source,Host.ReadSource(s,fork,s.Token),"Metallic-roughness fork");
                var relief=Host.ReadSource(s,variant,s.Token);
                Require(source!=null && relief is {Normal:{Width:8192,Height:4096}} &&
                    relief.Normal.Digest==normal.Digest && relief.Color.Digest==source.Color.Digest &&
                    relief.Finish.Digest==source.Finish.Digest && relief.Properties.Emission==source.Properties.Emission &&
                    relief.Properties.Occlusion==source.Properties.Occlusion,
                    "The 8K normal override lost source resolution, image bytes or independent lighting.");
            });
            p.SetComponents(p.State.Revision,1,new(mesh.Asset,[variant]),null,null);
            var prefab=await s.Game!.SavePrefab(s.Tools,Stamp(),1,"Panel","new",s.Token);
            var instance=await s.Game.PlacePrefab(s.Tools,Stamp(),prefab.Asset.Name,prefab.Asset.Digest,
                [new(Local:System.Numerics.Matrix4x4.CreateTranslation(3,0,0))],s.Token);
            var placed=instance.Instances.RootAt(0);
            p.SetComponents(p.State.Revision,placed,new(mesh.Asset,[original]),null,null);
            Require(s.Placements.Origin(placed)?.Members.Single().Components.Mesh?.Materials.Single()==variant.ToString(),
                "Missing placed variant baseline.");
            s.Refresh();
            await s.Save();
            await Until(()=>host.Scene.Failed || host.Scene.Shown.Stamp==p.State.Revision,
                "The displayed version did not catch up.",120);
            Require(!host.Scene.Failed,"The updated material failed to render.");
            string target=Path.Combine(output,"Published");
            await s.Game!.Export(s.Tools,Stamp(),null,target,s.Token);
            var options=new ProcessStartInfo(Path.Combine(target,"Play.exe"))
            {
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,
                WorkingDirectory=output,ArgumentList={"--frames","2","--verify","--size","320x180","--raster","--mute",
                    "--diagnostics","--validation","--no-checkpoints","--pipeline-cache",Path.Combine(output,"PlayerCache"),
                    "--capture",Path.Combine(output,"Last.png")}
            };
            using var child=Process.Start(options)!;
            var standard=child.StandardOutput.ReadToEndAsync();
            var errors=child.StandardError.ReadToEndAsync();
            await child.WaitForExitAsync(s.Token);
            string log=await standard+await errors;
            File.WriteAllText(Path.Combine(output,"Player.log"),log);
            Require(child.ExitCode==0 && log.Contains("Headless replay matched") && !log.Contains("VUID-"),
                "Material export failed. "+log);
            Console.WriteLine($"Passed {side}px material fork, instance normal override, channel readback, export and launch.");
        });
    }
}
