using Cosmic;
using System.Reflection;
using System.Reflection.Emit;
using static Checks.Program;

namespace Checks;

// Build small, independent user assemblies. A malformed component must be
// rejected by the normal loader, without poisoning the rest of the checks.
internal static class FieldSchemaChecks
{
    private sealed record Slot(uint Id, Type Type, FieldAttributes Flags = FieldAttributes.Public,
                               double Minimum = double.NegativeInfinity, double Maximum = double.PositiveInfinity,
                               bool Watch = false, bool Both = false,
                               (uint Id,ScriptFieldKind? Kind)[]? Former=null);

    private static Assembly Script(params Slot[] fields)
    {
        string name = "CosmicFieldClient" + Guid.NewGuid().ToString("N");
        var builder = new PersistedAssemblyBuilder(new AssemblyName(name), typeof(object).Assembly);
        var module = builder.DefineDynamicModule(name);
        var type = module.DefineType("Client", TypeAttributes.Public | TypeAttributes.Sealed, typeof(Behaviour));
        type.DefineDefaultConstructor(MethodAttributes.Public);
        type.SetCustomAttribute(new CustomAttributeBuilder(
            typeof(ScriptAttribute).GetConstructor([typeof(ulong)])!, [9UL]));
        for (int i = 0; i < fields.Length; ++i)
        {
            var field = fields[i];
            var member = type.DefineField("Setting" + i, field.Type, field.Flags);
            if (field.Former!=null)
                foreach (var old in field.Former)
                {
                    var attributeType=typeof(FormerFieldAttribute);
                    member.SetCustomAttribute(old.Kind is ScriptFieldKind kind
                        ? new CustomAttributeBuilder(attributeType.GetConstructor([typeof(uint),typeof(ScriptFieldKind)])!,
                            [old.Id,kind])
                        : new CustomAttributeBuilder(attributeType.GetConstructor([typeof(uint)])!,[old.Id]));
                }
            if (field.Watch || field.Both)
                member.SetCustomAttribute(new CustomAttributeBuilder(
                    typeof(ObserveAttribute).GetConstructor([typeof(uint)])!, [field.Id]));
            if (field.Watch && !field.Both) continue;
            var attribute = typeof(ExposeAttribute);
            member.SetCustomAttribute(new CustomAttributeBuilder(
                attribute.GetConstructor([typeof(uint)])!, [field.Id],
                [attribute.GetProperty(nameof(ExposeAttribute.Minimum))!, attribute.GetProperty(nameof(ExposeAttribute.Maximum))!],
                [field.Minimum, field.Maximum]));
        }
        type.CreateType();
        using var buffer = new MemoryStream();
        builder.Save(buffer);
        return Assembly.Load(buffer.ToArray());
    }

    private static void Migration(string empty)
    {
        var old=Script(new Slot(1,typeof(int)),new Slot(2,typeof(ObjectReference)),
            new Slot(3,typeof(string)),new Slot(7,typeof(float)));
        var next=Script(new Slot(9,typeof(string),Former:[(3,null)]),
            new Slot(6,typeof(ObjectReference),Former:[(2,null)]),
            new Slot(1,typeof(float),Former:[(1,ScriptFieldKind.Int),(uint.MaxValue,null)]),
            new Slot(8,typeof(int),Former:[(7,ScriptFieldKind.Float)]));
        using var owner=new Project(empty,old);
        Revision Now()=>owner.State.Revision;
        ScriptField[] Legacy(int value) => [new(9,1,value),ScriptField.Reference(9,2,2),new(9,3,"Αθήνα"),new(9,7,-4f)];
        var seed=Legacy(12);
        seed[1]=ScriptField.Draft(9,2,1);
        owner.CreateBatch(Now(),[new("Maker",Scripts:[9],Fields:seed),new("Target")]);
        using var memory=new MemoryStream();
        owner.WriteAuthored(Now(),memory);
        var original=memory.ToArray();
        var directory=Path.Combine(Path.GetDirectoryName(Path.GetFullPath(empty))!,"Upgrade-"+Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        var path=Path.Combine(directory,"Before.scene.json");
        var saved=Path.Combine(directory,"After.scene.json");
        owner.SaveNew(Now(),path);
        owner.SetScriptFields(Now(),1,9,Legacy(21));
        owner.Undo(Now());
        void CheckFields(Project p,float expected)
        {
            var fields=p.GetScriptFields(1,9);
            Check(fields is [{ Id:1,Kind:ScriptFieldKind.Float },{ Id:6,Kind:ScriptFieldKind.Object,Target:2 },
                  { Id:8,Kind:ScriptFieldKind.Int,Integer:-4 },{ Id:9,Kind:ScriptFieldKind.Text,Text:"Αθήνα" }] &&
                  fields[0].Number==expected && p.DescribeFormerFields(9).Count==5 &&
                  p.DescribeFormerFields(7).Count==0,"Incorrect migrated values or metadata");
        }
        owner.ReloadScripts(Now(),next);
        CheckFields(owner,12);
        Check(owner.LastScriptMigration is { Objects:1,Fields:4,HistoryValues:12,States:2 } &&
              owner.State.CanUndo && owner.State.CanRedo,"Migration history or report missing");
        owner.Redo(Now());
        CheckFields(owner,21);
        owner.Undo(Now());
        owner.Play(Now());
        owner.Advance(Now(),2);
        owner.Stop(Now());
        CheckFields(owner,12);
        owner.SaveNew(Now(),saved);
        using var loaded=new Project(path,next);
        CheckFields(loaded,12);
        Check(loaded.LastScriptMigration is { Objects:1,Fields:4,HistoryValues:0,States:1 },
              "First load missed the migration");
        using var current=new Project(saved,next);
        CheckFields(current,12);
        Check(current.LastScriptMigration==default,"Canonical data was changed twice");
        using var candidate=owner.PrepareScene(Now(),original);
        owner.CommitScene(candidate);
        CheckFields(owner,12);
        Check(!owner.State.CanUndo && owner.LastScriptMigration==loaded.LastScriptMigration &&
              File.ReadAllBytes(path).AsSpan().SequenceEqual(original),"A load rewrote disk data or kept history");
        owner.ReloadScripts(Now(),next);
        Check(owner.LastScriptMigration==default,"Repeated refresh reapplied a migration");
        using var loss=new Project(path,old);
        loss.SetScriptFields(loss.State.Revision,1,9,Legacy(16_777_217));
        loss.Undo(loss.State.Revision);
        var before=loss.State;
        // A deleted object can be the sole remaining carrier of an old
        // script field. Review and migrate that undo record, even when it
        // is beyond the original 128-action frontier.
        using var removed=new Project(path,old);
        Revision At()=>removed.State.Revision;
        removed.ConfigureHistory(At(),512,Project.DefaultHistoryBytes);
        for (int i=0;i<180;++i) removed.Rename(At(),2,"Target "+i);
        removed.Erase(At(),1);
        using var missing=removed.PrepareScripts(At(),typeof(FollowProbe).Assembly);
        var history=removed.ReviewScripts(At(),missing);
        Check(history is {Current:0,Historical:1} && history.Issues is
            [{Object:1,Script:9,Action:181,Reason:ScriptIssueReason.MissingScript}],
            "Deleted script was not identified in retained history");
        Check(removed.ReviewScripts(At(),missing,includeHistory:false).Total==0,
            "A deleted object blocked the live scene");
        using var pending=removed.PrepareScripts(At(),next);
        Check(removed.ReviewScripts(At(),pending).Total==0 && removed.LastScriptMigration==default,
            "Review changed code or rejected compatible migration");
        removed.PublishScripts(At(),pending);
        Check(removed.LastScriptMigration is {Objects:0,Fields:0,HistoryValues:4,States:181},
            "Deleted component migration lost reachable states");
        removed.Undo(At());
        CheckFields(removed,12);
        removed.Redo(At());
        Check(removed.State.Count==1 && removed.ReviewScripts(At()).Total==0,"Redo lost migrated history");
        removed.Undo(At());
        CheckFields(removed,12);
        using var trial=loss.PrepareScripts(before.Revision,next);
        var lossCheck=loss.ReviewScripts(before.Revision,trial);
        Check(lossCheck.Current==0 && lossCheck.Issues is
            [{Object:1,Script:9,Field:1,Action:1,Reason:ScriptIssueReason.LossyMigration}] && loss.State==before,
            "Lossy redo did not identify its exact source");
        bool refused=false;
        try { loss.ReloadScripts(before.Revision,next); }
        catch (InvalidOperationException failure) { refused=failure.Message.Contains("Edit history"); }
        Check(refused && loss.State==before && loss.DescribeFormerFields(9).Count==0 &&
              loss.LastScriptMigration==default,"Lossy conversion replaced the active code");
        loss.Redo(before.Revision);
        Check(loss.GetScriptFields(1,9)[0].Integer==16_777_217,"Lossy redo after rejected migration");
        loss.Play(loss.State.Revision);
        loss.Stop(loss.State.Revision);
        Console.WriteLine("C# former fields, exact conversions, saved links, direct load, undo and rollback passed");
    }

    internal static void Run(string empty)
    {
        void Invalid(string reason, params Slot[] fields)
        {
            var assembly = Script(fields);
            try { using var game = new Project(empty, assembly); }
            catch (ArgumentException error) when (error.Message.Contains(reason, StringComparison.Ordinal)) { return; }
            throw new Exception("Invalid user assembly accepted, expected " + reason);
        }

        Invalid("requires Expose",new Slot(1,typeof(float),Watch:true,Former:[(2,null)]));
        Invalid("Invalid former field",new Slot(1,typeof(float),Former:[(0,null)]));
        Invalid("Invalid former field",new Slot(1,typeof(float),Former:[(1,null)]));
        Invalid("Invalid former field",new Slot(1,typeof(float),Former:[(2,ScriptFieldKind.Text)]));
        Invalid("Invalid former field",new Slot(1,typeof(int),Former:[(2,ScriptFieldKind.Draft)]));
        Invalid("Invalid former field",new Slot(1,typeof(float),Former:[(2,(ScriptFieldKind)0)]));
        Invalid("Invalid former field",new Slot(1,typeof(float),Former:[(2,null),(2,ScriptFieldKind.Float)]));
        Invalid("still in use",new Slot(1,typeof(float),Former:[(2,null)]),new Slot(2,typeof(int)));
        Invalid("Invalid former field",new Slot(1,typeof(float),Former:[(3,null)]),
                new Slot(2,typeof(int),Former:[(3,ScriptFieldKind.Float)]));
        Invalid("Invalid former field",new Slot(1,typeof(float),
                Former:Enumerable.Range(2,65).Select(i=>((uint)i,(ScriptFieldKind?)null)).ToArray()));
        Migration(empty);
        Invalid("Invalid exposed", new Slot(0, typeof(bool)));
        Invalid("Invalid exposed", new Slot(1, typeof(bool), FieldAttributes.Private));
        Invalid("Invalid exposed", new Slot(1, typeof(bool), FieldAttributes.Public | FieldAttributes.Static));
        Invalid("Invalid exposed", new Slot(1, typeof(bool), FieldAttributes.Public | FieldAttributes.InitOnly));
        Invalid("Unsupported field", new Slot(1, typeof(double)));
        Invalid("Duplicate field", new Slot(1, typeof(bool)), new Slot(1, typeof(float)));
        Invalid("Invalid exposed", Enumerable.Range(1, 65).Select(i => new Slot((uint)i, typeof(bool))).ToArray());
        Invalid("Invalid range", new Slot(1, typeof(string), Minimum: 0));
        Invalid("Invalid range", new Slot(1, typeof(float), Minimum: 2, Maximum: -1));
        Invalid("Invalid range", new Slot(1, typeof(float), Minimum: double.NaN));
        Invalid("Invalid range", new Slot(1, typeof(float), Maximum: double.NegativeInfinity));
        Invalid("Invalid range", new Slot(1, typeof(float), Minimum: double.Epsilon));
        Invalid("Invalid range", new Slot(1, typeof(float), Maximum: double.MaxValue));
        Invalid("Invalid range", new Slot(1, typeof(int), Minimum: .5));
        Invalid("Invalid range", new Slot(1, typeof(int), Maximum: 2147483648.0));
        Invalid("Invalid observed", new Slot(0, typeof(bool), Watch: true));
        Invalid("Invalid observed", new Slot(1, typeof(bool), FieldAttributes.Private, Watch: true));
        Invalid("Invalid observed", new Slot(1, typeof(bool), FieldAttributes.Public | FieldAttributes.Static, Watch: true));
        Invalid("Invalid exposed", new Slot(1, typeof(bool), Both: true));
        Invalid("Unsupported field", new Slot(1, typeof(Behaviour), Watch: true));
        Invalid("Invalid observed", new Slot(1, typeof(float), Watch: true), new Slot(1, typeof(int), Watch: true));
        Invalid("conflicts", new Slot(1, typeof(float), Watch: true), new Slot(1, typeof(int)));
        Invalid("Invalid observed", Enumerable.Range(1,65).Select(i => new Slot((uint)i, typeof(bool), Watch: true)).ToArray());
        using (var max = new Project(empty,Script(Enumerable.Range(1,64)
            .Select(i => new Slot((uint)i, typeof(bool), Watch:true)).ToArray())))
            Check(max.DescribeObservations(9).Count == 64, "Lost observed field at limit");

        using var valid = new Project(empty, Script(new Slot(1, typeof(float), Minimum: -.1, Maximum: .1),
                                                     new Slot(uint.MaxValue, typeof(int), Maximum: int.MaxValue - 1)));
        valid.CreateBatch(valid.State.Revision, [new("Client", Scripts: [9], Fields:
            [new(9,1,.1f), new(9,uint.MaxValue,int.MaxValue - 1)])]);
        var stamp = valid.State.Revision;
        foreach (var bad in new ScriptField[] { new(9,1,MathF.BitIncrement(.1f)), new(9,uint.MaxValue,int.MaxValue) })
        {
            try { valid.SetScriptFields(stamp, 1, 9, [bad]); }
            catch (ArgumentException) { continue; }
            throw new Exception("Number beyond the endpoint accepted");
        }
        valid.Play(stamp);
        valid.Stop(valid.State.Revision);
        Console.WriteLine("C# exposed member visibility, shape, duplicate IDs, 64 field cap and exact range endpoints passed");
    }
}

