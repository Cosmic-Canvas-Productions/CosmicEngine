using Cosmic.Tools;
using System.Diagnostics;
using System.Numerics;
using System.Xml.Linq;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Build an independent component library, attach it through Studio's
    // loader, then launch the actual shipped executable from a clean export.
    private static async Task GameplayExport(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh gameplay verification directory");
        Directory.CreateDirectory(output);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var cancel=limit.Token;
        var game=GameWorkspace.Create(Path.Combine(output,"Workshop"),"Workshop",ProjectTemplate.Empty,cancel);
        var shared=Directory.CreateDirectory(Path.Combine(game.Root,"Shared")).FullName;
        File.WriteAllText(Path.Combine(shared,"WorldKit.csproj"),"""
            <Project Sdk="Microsoft.NET.Sdk">
              <PropertyGroup>
                <TargetFramework>net10.0</TargetFramework>
                <EnableDefaultItems>false</EnableDefaultItems>
                <Nullable>enable</Nullable>
              </PropertyGroup>
              <ItemGroup>
                <Reference Include="Cosmic"><HintPath>../API/Cosmic.dll</HintPath><Private>false</Private></Reference>
                <Compile Include="../Scripts/WorldKit.cs" />
              </ItemGroup>
            </Project>
            """);
        var project=XDocument.Load(game.ProjectFile);
        project.Root!.Add(new XElement("ItemGroup",
            new XElement("Compile",new XAttribute("Remove","Scripts/WorldKit.cs")),
            new XElement("ProjectReference",new XAttribute("Include","Shared/WorldKit.csproj"))));
        project.Save(game.ProjectFile);
        File.WriteAllText(Path.Combine(game.Scripts,"WorldKit.cs"),"""
            using Cosmic;
            namespace WorldKit;

            public enum ToolStyle : short { Plain=0, Painted=5 }
            public struct Finish
            {
                [Expose(1)] public ToolStyle Style;
                [Expose(2,Asset=AssetKind.Material)] public AssetReference Paint;
            }
            [Script(7401)]
            public sealed class Tool : Behaviour
            {
                [ExposeGroup(100)] public Finish Surface;
            }
            [Script(7402,PoolSize=2,PoolSizeField=1)]
            public sealed class Marker : Behaviour
            {
                [Expose(1)] public int Capacity;
            }
            """);
        File.WriteAllText(Path.Combine(game.Scripts,"Control.cs"),"""
            using Cosmic;
            using WorldKit;
            using System.Numerics;

            [Script(7400)]
            public sealed class Control : Behaviour,IPlayReady
            {
                [Expose(1)] public ObjectReference Tool;
                [Expose(2)] public ObjectReference Hand;
                [Expose(3)] public ObjectReference Lamp;
                [Expose(4)] public ObjectReference Camera;
                private readonly SpawnRequest[] requests=new SpawnRequest[2];
                private readonly SpawnHandle[] handles=new SpawnHandle[2];
                private SceneHandle old;
                private static void Need(bool condition)
                {
                    if (!condition) throw new InvalidOperationException("Workshop simulation diverged");
                }
                public void OnReady(ScriptContext item)
                {
                    var book=item.Spawns;
                    Span<SpawnStats> pools=stackalloc SpawnStats[2];
                    Need(book.ReadTemplates(pools).Total==2 && pools[0].Capacity==1 && pools[1].Capacity==2);
                    Need(book.TryGetTemplate(pools[1].TemplateId,out var selected));
                    requests[0]=new(selected,new(-1,-.8f,0),Quaternion.Identity,10);
                    requests[1]=new(selected,new(1,-.8f,0),Quaternion.Identity,11);
                    Need(book.SpawnBatch(requests,handles).Succeeded);
                }
                public override void FixedUpdate(ScriptContext item)
                {
                    var scene=item.Scene;
                    var held=scene.Get(Tool.Id);
                    var hand=scene.Get(Hand.Id);
                    var lamp=scene.Get(Lamp.Id);
                    var camera=scene.Get(Camera.Id);
                    var book=item.Spawns;
                    switch (item.Time.Tick)
                    {
                        case 1:
                            var hit=item.Physics.Raycast(new(Vector3.Zero,new(0,0,-5)));
                            Need(hit.Hit && scene.TryGet(hit.ObjectId,out var wall) && wall.TryGetBody(out _));
                            if (!held.TryGetComponent<WorldKit.Tool>(out var tool)) throw new Exception("Missing library");
                            Need(tool.Surface.Style==ToolStyle.Painted && tool.Surface.Paint.Id==304);
                            old=scene.Get(handles[0].ObjectId).Handle;
                            held.Reparent(hand.Handle,keepWorld:false);
                            held.SetLocal(Matrix4x4.Identity);
                            hand.SetWorld(Matrix4x4.CreateTranslation(.5f,0,0));
                            held.SetMaterial(0,tool.Surface.Paint.Id);
                            lamp.SetLight(new(new Vector3(3),4,.1f));
                            camera.SetCamera(.7f);
                            Need(book.RetireBatch(handles).Succeeded);
                            break;
                        case 2:
                            Need(held.ParentId==hand.Id && held.World.M41==.5f && held.Materials[0]==304 &&
                                lamp.Light is { Range:4 } && camera.CameraFov==.7f && !scene.TryGet(old,out _));
                            held.Detach();
                            hand.SetWorld(Matrix4x4.CreateTranslation(.8f,0,0));
                            Need(book.SpawnBatch(requests,handles).Succeeded);
                            break;
                        case 3:
                            Need(!scene.TryGet(old,out _) && scene.TryGet(handles[0],out var fresh) &&
                                 fresh.Id==old.Id && fresh.Handle.Activation!=old.Activation &&
                                 fresh.TryGetComponent<Marker>(out var marker) && marker.Capacity==2 &&
                                 held.ParentId==0 && held.World.M41==.5f);
                            item.Log("Workshop activation and pickup verified");
                            break;
                    }
                }
            }
            """);
        var report=await game.BuildForKit(cancel);
        Require(report.ExitCode==0,report.Output);
        using var source=new ScriptSource(game.AssemblyPath);
        using var world=source.Open(game.Scene,game.Assets,null,game.Id);
        Revision Now()=>world.State.Revision;
        Require(world.DescribeScript(7401) is [{ Name:"Surface.Style" },{ Asset:AssetKind.Material }],
            "The sibling component settings are missing from the editor");
        ulong first=world.CreateBatch(Now(),[
            new("Control",Scripts:[7400],Fields:[
                ScriptField.Draft(7400,1,2),ScriptField.Draft(7400,2,1),
                ScriptField.Draft(7400,3,3),ScriptField.Reference(7400,4,1)]),
            new("Hand"),new("Tool",Mesh:new(201,[302]),Scripts:[7401],
                Fields:[new(7401,101,5),ScriptField.Asset(7401,102,304)]),
            new("Lamp",Local:Matrix4x4.CreateTranslation(1,2,1),Light:new(Vector3.One,5,.1f)),
            new("Wall",Local:Matrix4x4.CreateTranslation(0,0,-2)){ Body=BodyDefinition.Static(Collider.Sphere(.25f)) },
            new("Indicator",Scripts:[7402],Mesh:new(202,[305]))]);
        using var prefab=world.CapturePrefab(Now(),first+5,"Indicator");
        world.Instantiate(Now(),prefab,new(Name:"Alternate"));
        world.SetScriptFields(Now(),first+5,7402,[new(7402,1,1)]);
        var authored=Path.Combine(game.Saves,"Workshop.scene.json");
        world.SaveNew(Now(),authored);
        world.Play(Now());
        const int frames=8,ticks=4*frames;
        world.Advance(Now(),ticks);
        string digest=world.WorldDigest(Now()).ToString("x16");
        Require(world.Find(first+2).Mesh?.Materials[0]==304 && world.Find(first+2).World.M41==.5f &&
            world.Find(first+3).Light?.Range==4 && world.Find(1).Camera?.VerticalFovRadians==.7f,
            "The editor did not publish the gameplay transaction");
        world.Stop(Now());
        Require(world.Find(first+2).Mesh?.Materials[0]==302,"The session edited its source material");
        string target=Path.Combine(output,"Published");
        await GameWorkspace.ExportSaved(game.Manifest,target,cancel,scene:authored);
        Require(File.Exists(Path.Combine(target,"Scripts","WorldKit.dll")),"The export omitted the component library");
        var launch=new ProcessStartInfo(Path.Combine(target,"Play.exe"))
        {
            UseShellExecute=false,CreateNoWindow=true,WindowStyle=ProcessWindowStyle.Hidden,
            WorkingDirectory=output,RedirectStandardOutput=true,RedirectStandardError=true,
            ArgumentList={"--frames",frames.ToString(),"--verify","--size","640x360","--raster","--mute",
                "--diagnostics","--validation","--no-checkpoints","--pipeline-cache",Path.Combine(output,"PlayerCache")}
        };
        using var child=Process.Start(launch) ?? throw new Exception("The exported game did not launch");
        var standard=child.StandardOutput.ReadToEndAsync();
        var errors=child.StandardError.ReadToEndAsync();
        try { await child.WaitForExitAsync(cancel); }
        catch { if (!child.HasExited) child.Kill(true); throw; }
        string log=await standard+Environment.NewLine+await errors;
        File.WriteAllText(Path.Combine(output,"Player.log"),log);
        Require(child.ExitCode==0 && log.Contains($"world={digest}") && log.Contains($"ticks={ticks}") &&
            log.Contains("Workshop activation and pickup verified") && log.Contains("Validation errors: 0") &&
            log.Contains("Headless replay matched") && log.Contains("droppedTicks=0"),
            $"Expected world {digest} at tick {ticks}. "+log);
        Console.WriteLine($"Studio, Play.exe and headless simulation agreed at tick {ticks}, world={digest}. "+
            "The sibling behaviours, typed settings, pickup, light, camera and two prefab capacities passed.");
    }
}
