using Cosmic;
using System.Diagnostics;
using System.Numerics;
using System.Text;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static class SceneCacheChecks
{
    // One two-section mesh, two material sets, three placements and two UV sets.
    private static long WriteCache(string path)
    {
        using var output=new BinaryWriter(new FileStream(path,FileMode.CreateNew));
        void Numbers(params uint[] values) {foreach(uint value in values) output.Write(value);}
        void Floats(params float[] values) {foreach(float value in values) output.Write(value);}
        void Bounds()=>Floats(0,0,0,1,1,0);
        output.Write("COSMIC"u8);
        output.Write((ushort)3);
        Numbers(4,6,4,1,2,3,6);
        Numbers(0,1,2,3); // opaque, glass, self-lit, decal
        Bounds(); Numbers(817,0,2,2);
        Numbers(0,3); Bounds(); Numbers(0);
        Numbers(3,3); Bounds(); Numbers(1);
        for (uint i=0;i<3;i++)
        {
            Floats(1,0,0,0,0,1,0,0,0,0,1,0,2*i,0,0,1);
            Numbers(0,2*i,273+i);
            var name=new byte[96];
            Encoding.UTF8.GetBytes("Sail "+i+" Ω",name);
            output.Write(name);
        }
        long binding=output.BaseStream.Position;
        Numbers(0,1,2,3,0,1);
        for (int i=0;i<4;i++) Floats(i%2,i/2,0,0,0,1,i%2,i/2,1-i%2,1-i/2);
        Numbers(0,1,2,1,3,2);
        void Pixels(uint color,int side)
        {
            var row=new byte[4*side];
            for (int i=0;i<side;i++) BitConverter.TryWriteBytes(row.AsSpan(i*4),color);
            for (int i=0;i<side;i++) output.Write(row);
        }
        for (int i=0;i<4;i++) Pixels(0x688090ff,2048);
        for (int i=0;i<4;i++) Pixels(0x10808080,1024);
        return binding;
    }

    internal static void Run(string root,string tool)
    {
        string At(string name)=>Path.Combine(root,name);
        Directory.CreateDirectory(root);
        var source=At("Sample.cscene");
        long binding=WriteCache(source);
        var folder=At("Converted");
        void Invoke(bool success,params string[] args)
        {
            var command=new ProcessStartInfo(tool) { UseShellExecute=false,RedirectStandardError=true };
            foreach (var arg in args) command.ArgumentList.Add(arg);
            using var worker=Process.Start(command)!;
            var diagnostic=worker.StandardError.ReadToEnd();
            worker.WaitForExit();
            Check((worker.ExitCode==0)==success,"Unexpected converter exit code "+worker.ExitCode+" "+diagnostic);
        }
        Invoke(true,"convert-cache",source,folder,"--size","16","--workers","2","--emitter-nits","500","--decal-opacity",".55");
        var library=Path.Combine(folder,"Scene.library.json");
        var scene=Path.Combine(folder,"Scene.scene.json");
        var notes=File.ReadAllText(Path.Combine(folder,"Conversion.txt"));
        Check(notes.Contains("500 nit") && notes.Contains("opacity 0.55"),"Missing surface conversion notes");
        using var model=JsonDocument.Parse(File.ReadAllBytes(Path.Combine(folder,"Source.gltf")));
        var meshes=model.RootElement.GetProperty("meshes");
        int UV(int i)=>meshes[i].GetProperty("primitives")[0].GetProperty("attributes").GetProperty("TEXCOORD_1").GetInt32();
        Check(meshes.GetArrayLength()==2 && UV(0)==UV(1),"Duplicated variant geometry or dropped secondary UVs");
        ulong digest;
        using (var project=new Project(scene,libraryFile:library))
        {
            Revision Now()=>project.State.Revision;
            var first=project.Find(1);
            var second=project.Find(2);
            Check(project.State.Count==4 && project.Find(4).Camera!=null && second.Name=="Sail 1 Ω" &&
                first.Mesh!.Asset==second.Mesh!.Asset && first.Mesh.Materials.SequenceEqual([2ul,3ul]) &&
                second.Mesh.Materials.SequenceEqual([4ul,5ul]) && second.Local.M41==2,"Cache projection changed bindings");
            digest=project.WorldDigest(Now());
            project.Transform(Now(),2,0,Matrix4x4.CreateTranslation(42,0,0));
            Check(project.Find(2).World.M41==42 && project.Find(3).World.M41==4,"Placement did not edit independently");
            project.Undo(Now());
            Check(project.WorldDigest(Now())==digest,"Undo did not restore converted data");
        }
        var pack=At("Published.cpack");
        Invoke(true,"cook",library,pack);
        using (var project=new Project(scene,libraryFile:pack))
            Check(project.WorldDigest(project.State.Revision)==digest,"Cooked conversion changed the scene");
        Invoke(false,"convert-cache",source,folder);
        using (var patch=new BinaryWriter(new FileStream(source,FileMode.Open,FileAccess.Write)))
        {
            patch.BaseStream.Position=binding;
            patch.Write(uint.MaxValue);
        }
        Invoke(false,"convert-cache",source,At("Broken"));
        Check(!Directory.Exists(At("Broken")) && File.ReadAllText(Path.Combine(folder,"Conversion.txt"))==notes,
            "An invalid input or existing folder received partial output");
        Console.WriteLine("Static cache converted, independently edited, undone, cooked and reopened");
    }
}
