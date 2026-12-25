using System.Text.Json;
using Avalonia.Controls;
using Avalonia.VisualTree;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int SceneProjection(string scene,string provider,string file,ulong id,string folder)
    {
        if (provider is not ("--catalog" or "--library") || Path.Exists(folder))
            throw new ArgumentException("Supply an asset provider and a fresh projection test folder");
        Directory.CreateDirectory(folder);
        string At(string name)=>Path.Combine(folder,name);
        return Program.Launch(["--scene",scene,provider,file,"--profile",At("Profile"),"--raster",
            "--save-directory",folder,"--cache",At("Cache"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            await Until(()=>host.Scene.Failed || host.Scene.Presentations>0,"No projected scene frame",90);
            Require(!host.Scene.Failed,"Could not display the projected scene");
            var before=s.Project.Find(id);
            var position=before.Local.Translation;
            s.Select(id);
            s.Position(id,position.X+.01f,position.Y,position.Z);
            var edited=s.Project.Find(id);
            Require(edited.Local.M41==position.X+.01f && s.Dirty,"Studio did not move the projected object");
            var copy=await s.Tools.SaveCopy(s.Tools.Status().Revision,s.Token);
            host.Invoke("undo");
            await Until(()=>s.Project.Find(id).Local==before.Local,"Could not undo the projected edit");
            var path=At(copy.File);
            using var reopened=new Project(path,catalogFile:provider=="--catalog" ? file : null,
                libraryFile:provider=="--library" ? file : null);
            Require(reopened.State.Count==s.Project.State.Count && reopened.Find(id).Local==edited.Local,
                "Reopened projection lost the edit");
            File.WriteAllText(At("Saved.txt"),path);
        });
    }

    private static int SceneWorkflows(string repo,string folder,string phase)
    {
        string At(string name)=>Path.Combine(folder,name);
        var scene=At("Studio.scene.json");
        var assets=At("Studio.assets.json");
        if (phase=="create")
        {
            if (Path.Exists(folder)) throw new IOException("Use a fresh scene workflow workspace.");
            Directory.CreateDirectory(folder);
            File.Copy(Path.Combine(repo,"Samples","Games","Orbit","Orbit.assets.json"),assets);
            var objects=Enumerable.Range(1,70).Select(i=>new {
                id=i.ToString(),parent="0",name="Record "+i,
                local=new[] {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,4,1},
                scripts=new[] {(90000+i).ToString()},
                camera=i==1 ? new {verticalFovRadians=1f} : null
            });
            File.WriteAllBytes(scene,JsonSerializer.SerializeToUtf8Bytes(new {cosmicScene=1,lastId="70",objects},
                new JsonSerializerOptions { DefaultIgnoreCondition=System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull }));
        }
        else if (phase!="reopen") throw new ArgumentException("Expected create or reopen");
        return Program.Launch(["--scene",scene,"--catalog",assets,"--profile",At("Profile"),"--raster",
            "--cache",At("Cache"),"--check",At(phase)],async host=>
        {
            var s=host.Session;
            var project=s.Project;
            if (phase=="reopen")
            {
                Require(project.History is {ActionLimit:2,ByteLimit:1234567,Undo:0,Redo:0} && !s.Dirty,
                    "Retained edits or lost workspace limits across reopen");
                return;
            }
            async Task<Window> Dialog(Window owner,string title)
            {
                await Until(()=>owner.OwnedWindows.Any(w=>w.Title==title),"Missing "+title);
                await Flush();
                return owner.OwnedWindows.Single(w=>w.Title==title);
            }
            static void Click(Window window,string text)=>
                PressButton(window.GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string==text));
            static bool Contains(Window window,string text)=>window.GetVisualDescendants().OfType<TextBlock>()
                .Any(t=>t.Text?.Contains(text,StringComparison.Ordinal)==true);

            var before=project.History;
            host.Invoke("scripts.review");
            var first=await Dialog(host,"Review script bindings");
            Require(Contains(first,"script 90001") && Contains(first,"script 90064"),"Wrong review range");
            Click(first,"Next");
            await Until(()=>!first.IsVisible,"No next review page");
            var next=await Dialog(host,"Review script bindings");
            Require(Contains(next,"script 90065") && Contains(next,"script 90070"),"Truncated review");
            Click(next,"Select #65");
            await Until(()=>s.Selection.SingleOrDefault()==65,"Did not select missing script owner");
            Require(project.History==before && !s.Dirty,"Review modified document");

            for (int i=1;i<=5;i++) s.Position(65,i,0,4);
            host.Invoke("undo");
            await Until(()=>project.History is {Undo:4,Redo:1},"Missing redo");
            host.Invoke("edit.history");
            var limits=(HistoryWindow)await Dialog(host,"Scene and undo limits");
            Click(limits,"Measure saved size");
            await Until(()=>Contains(limits,"bytes in the scene file"),"Missing exact size");
            limits.CountBox.Text="0";
            await Until(()=>!limits.Commit.IsEnabled,"Accepted zero actions");
            limits.CountBox.Text="2";
            limits.BytesBox.Text="1234567";
            await Until(()=>limits.Commit.IsEnabled && Contains(limits,"Keep 1 undo and 1 redo"),"Wrong preview");
            PressButton(limits.Commit);
            Click(await Dialog(limits,"Discard older edits?"),"Cancel");
            await Flush();
            Require(project.History is {Undo:4,Redo:1} && limits.IsVisible,"Cancel discarded edits");
            PressButton(limits.Commit);
            Click(await Dialog(limits,"Discard older edits?"),"Discard and apply");
            await Until(()=>!limits.IsVisible,"History did not apply");
            Require(project.History is {ActionLimit:2,ByteLimit:1234567,Undo:1,Redo:1} && project.Find(65).Local.M41==4,
                "Unexpected history after approval");
            host.Invoke("redo");
            await Until(()=>project.Find(65).Local.M41==5,"Retained redo inoperable");
            File.WriteAllText(At("Passed.txt"),"Paged unresolved IDs, selection, exact size, preview, discard and redo passed");
        });
    }
}
