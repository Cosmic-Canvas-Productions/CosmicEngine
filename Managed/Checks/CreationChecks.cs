using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

internal static class CreationChecks
{
    internal static void Run(string scene)
    {
        string catalog = Path.Combine(Path.GetDirectoryName(Path.GetFullPath(scene))!, "Orbit.assets.json");
        using var project = new Project(scene, typeof(Orbit.Turntable).Assembly, catalogFile: catalog);
        var original = project.State;
        ulong first = project.CreateBatch(original.Revision, [new("", Parent: 1)]);
        Check(first == 5 && project.Find(first).Name.Length == 0, "Empty name or reference array");
        project.Undo(project.State.Revision);
        var before = project.State;
        Check(before.CanRedo, "Expected a redo branch");

        void Reject(params NewObject[] objects)
        {
            try { project.CreateBatch(before.Revision, objects); }
            catch (Exception error) when (error is InvalidOperationException or ArgumentException)
            {
                Check(project.State == before, "Invalid creation changed project or history");
                return;
            }
            throw new Exception("Accepted invalid creation");
        }
        Reject();
        Reject(new NewObject[1025]);
        Reject(new NewObject("Before"), null!);
        Reject(new NewObject("Nul\0character"));
        Reject(new NewObject("\ud800"));
        Reject(new NewObject(new string('Ω', 513)));
        Reject(new NewObject("Bad link", ParentIndex: -1));
        Reject(new NewObject("Bad link", ParentIndex: 1));
        Reject(new NewObject("Ambiguous", Parent: 1, ParentIndex: 1), new NewObject("Pivot"));
        Reject(new NewObject("Guessed", Parent: 7), new NewObject("Pivot"));
        Reject(new NewObject("A", ParentIndex: 1), new NewObject("B", ParentIndex: 0));
        Reject(new NewObject("Pivot"), new NewObject("Unresolved", Mesh: new(202, [ulong.MaxValue])));
        Reject(new NewObject("Pivot"), new NewObject("Missing", Mesh: new(202, [])));
        Reject(new NewObject("No imported model", ImportedMesh: 202));
        Reject(new NewObject("Empty asset", ImportedMesh: 0));
        Reject(new NewObject("Conflicting materials", Mesh: new(202, [305]), ImportedMesh: 202));
        Reject(new NewObject("Pivot"), new NewObject("Duplicate", Scripts: [1002, 1002]));
        Reject(new NewObject("Invalid", Local: Matrix4x4.CreateScale(float.NaN)));
        Reject(new NewObject("Invalid", Scripts: new ulong[65]));
        Reject(new NewObject("Invalid", Camera: new(0)));

        var rows = new NewObject[1024];
        rows[^1] = new("Pivot", Parent: 1, Local: Matrix4x4.CreateTranslation(1, 0, 0));
        rows[0] = new(new string('Ω', 512), ParentIndex: rows.Length-1, Camera: new(.98f),
                      Light: new(new(1, 2, 3), 5, .2f), Mesh: new(202, [306]), Scripts: [1002]);
        for (int i = 1; i < rows.Length-1; ++i)
            rows[i] = new($"Part {i}", ParentIndex: 0, Local: Matrix4x4.CreateTranslation(i, 2, 1),
                          Mesh: new(202, [i % 2 == 0 ? 305UL : 306UL]));
        first = project.CreateBatch(before.Revision, rows);
        var created = project.State;
        Check(first == 6 && created.Revision.Edit == before.Revision.Edit+1 && created.Selection == first &&
              created.Count == 1028 && !created.CanRedo, "Wrong group identity, selection or history");
        var child = project.Find(first);
        Check(child.Parent == first+1023 && child.Name == rows[0].Name &&
              child.Mesh?.Materials.Single() == 306 && child.Camera == rows[0].Camera && child.Light == rows[0].Light &&
              child.Scripts.SequenceEqual([1002UL]), "Forward link, UTF-8 bytes or attached components changed");
        for (int i = 1; i < rows.Length-1; ++i)
        {
            var obj = project.Find(first+(ulong)i);
            Check(obj.Parent == first && obj.Name == rows[i].Name && obj.Local == rows[i].Local &&
                  obj.World.Translation == new Vector3(i+1, 2, 1) && obj.Scripts.Length == 0 &&
                  obj.Mesh?.Materials.Single() == rows[i].Mesh!.Materials[0], "Inconsistent batch contents");
        }
        project.Play(created.Revision);
        project.Advance(project.State.Revision, 60);
        Check(project.Find(first+1022).World.M42 == 2.25f, "Grouped script failed to drive child");
        project.Stop(project.State.Revision);
        project.Undo(project.State.Revision);
        Check(!project.State.CanUndo && project.State.Count == original.Count &&
              project.State.Selection == original.Selection, "Expected one undoable edit");
        project.Redo(project.State.Revision);
        Check(project.Find(first+1022).World.M42 == 2 && project.State.Selection == first, "Grouped redo lost edit state");
        Console.WriteLine("Atomic creation, 1024-object hierarchy, UTF-8, component bindings, script play and undo passed");
    }
}
