using Cosmic;
using System.Diagnostics;
using System.Text.Json.Nodes;
using static Checks.Program;

namespace Checks;

internal static partial class AnimationChecks
{
    private static async Task EditableCopyChecks(string root,string tool,string project,string input,string model,string motion)
    {
        string source=Path.Combine(root,"Packed Sail"),copy=Path.Combine(root,"Editable Sail");
        string assets=Path.Combine(source,"Assets"),fresh=Path.Combine(copy,"Assets");
        foreach (string folder in new[]{"API","Assets/Source","Scripts","Scenes"})
            Directory.CreateDirectory(Path.Combine(source,folder));
        foreach (string file in new[]{"Game.csproj","API/Cosmic.dll","Assets/Game.scene.json","Scripts/Performance.cs","Scenes/.gitkeep"})
            File.Copy(Path.Combine(project,file),Path.Combine(source,file));
        var metadata=JsonNode.Parse(File.ReadAllBytes(Path.Combine(project,"Game.cosmicproject")))!;
        metadata["content"]="character";
        File.WriteAllText(Path.Combine(source,"Game.cosmicproject"),metadata.ToJsonString());
        string notes=Path.Combine(assets,"Source","Notes.txt");
        File.WriteAllText(notes,"Keep me");
        File.Copy(model,Path.Combine(assets,"Game.cpack"));
        File.Copy(motion,Path.Combine(assets,"Game.crig"));

        async Task<JsonNode> Invoke(bool ok,string? reviewed=null)
        {
            var start=new ProcessStartInfo("dotnet")
            {
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,
                ArgumentList={tool,reviewed==null ? "--plan-editable-copy" : "--editable-copy",
                    source,"--destination",copy,"--character",input}
            };
            if (reviewed!=null)
            {
                start.ArgumentList.Add("--confirm");
                start.ArgumentList.Add(reviewed);
            }
            using var child=Process.Start(start)!;
            string log=await child.StandardOutput.ReadToEndAsync();
            await child.WaitForExitAsync();
            Check(child.ExitCode==(ok ? 0 : 2),"Unexpected conversion status. "+log);
            var reply=JsonNode.Parse(log)!;
            Check(reply["status"]!.ToString()==(ok ? reviewed==null ? "planned" : "published" : "review-required"),
                "Unexpected conversion response. "+log);
            if (!ok) Check(!Directory.Exists(copy),"An invalid request published an editable copy");
            return reply;
        }

        const string saved="Scenes/Rig.scene.json";
        string scene=Path.Combine(source,saved);
        byte[] original=File.ReadAllBytes(Path.Combine(assets,"Game.scene.json"));
        var damaged=JsonNode.Parse(original)!;
        damaged["objects"]![0]!["parent"]="999999";
        string broken=damaged.ToJsonString();
        File.WriteAllText(scene,broken);
        var refusal=await Invoke(false,(await Invoke(true))["planId"]!.ToString());
        Check(refusal["message"]!.ToString().Contains(saved) && File.ReadAllText(scene)==broken,
            "The character conversion missed or changed a broken saved scene");
        File.WriteAllBytes(scene,original);
        string plan=(await Invoke(true))["planId"]!.ToString();
        File.AppendAllText(notes," changed after review");
        await Invoke(false,plan);
        File.WriteAllText(notes,"Keep me");
        var dependency=Path.Combine(Path.GetDirectoryName(input)!,"Sail.bin");
        byte[] bytes=File.ReadAllBytes(dependency);
        try
        {
            File.AppendAllText(dependency," changed");
            await Invoke(false,plan);
        }
        finally { File.WriteAllBytes(dependency,bytes); }
        await Invoke(true,plan);
        var published=JsonNode.Parse(File.ReadAllBytes(Path.Combine(copy,"Game.cosmicproject")))!;
        Check(published["id"]!.ToString()==metadata["id"]!.ToString() &&
              published["content"]!.ToString()=="characterLibrary" &&
              File.ReadAllBytes(Path.Combine(copy,saved)).SequenceEqual(original) &&
              File.ReadAllText(Path.Combine(fresh,"Source","Notes.txt"))=="Keep me" &&
              File.Exists(Path.Combine(fresh,"Source-1",Path.GetFileName(input))) &&
              File.Exists(Path.Combine(assets,"Game.cpack")) && File.Exists(Path.Combine(assets,"Game.crig")) &&
              !File.Exists(Path.Combine(fresh,"Game.cpack")) && !File.Exists(Path.Combine(fresh,"Game.crig")),
              "The editable copy lost artist files, overwrote the source or retained a stale pair");
        using var candidate=Project.OpenCharacter(Game,Path.Combine(fresh,"Game.scene.json"),
            Path.Combine(fresh,"Game.library.json"),null,typeof(Sail).Assembly,true,poseSlots:4);
        Check(candidate.Character is { Parts.Count:1,Clips.Count:3 } &&
              candidate.Character.Clips[0].Name=="Drift Ω","The converted rig or motion library changed");
        Console.WriteLine("Recovered an editable rig from reviewed sources. Changed project and buffer inputs were rejected.");
    }
}
