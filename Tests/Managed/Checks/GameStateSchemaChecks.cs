using Cosmic;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using static Checks.Program;

namespace Checks;

internal static partial class LevelChecks
{
    // Use real collectible game assemblies to exercise the same reflection
    // and binding path as a game load, without project builds in the test.
    private enum Shape { Number, MissingContract, Pointer, Handle, Reference, Generic, Duplicate, InvalidId, ZeroVersion,
        PrivateField, StaticField, NoId, RepeatedField, TooManyFields, BadFieldType, EditableField }

    private static MemoryStream MakeSchema(Shape shape,int count,int size,GameStateLimitsAttribute? limits)
    {
        var assembly=new PersistedAssemblyBuilder(new AssemblyName("Game_"+Guid.NewGuid().ToString("N")),
            typeof(object).Assembly);
        var module=assembly.DefineDynamicModule("Test");
        if (limits!=null)
            assembly.SetCustomAttribute(new CustomAttributeBuilder(typeof(GameStateLimitsAttribute)
                .GetConstructor([typeof(int),typeof(int),typeof(int)])!,[limits.MaxTypes,limits.MaxValueBytes,limits.MaxTotalBytes]));
        var attribute=typeof(GameStateAttribute).GetConstructor([typeof(uint)])!;
        for (int i=0;i<count;++i)
        {
            var type=module.DefineType("Game.Value"+i,TypeAttributes.Public|TypeAttributes.Sealed|
                (shape==Shape.Number ? TypeAttributes.ExplicitLayout : TypeAttributes.SequentialLayout),
                typeof(ValueType),PackingSize.Size1,size);
            if (shape==Shape.Generic) type.DefineGenericParameters("T");
            uint id=shape switch { Shape.InvalidId=>0, Shape.Duplicate=>7, _=>(uint)(count-i) };
            type.SetCustomAttribute(new CustomAttributeBuilder(attribute,[id]));
            Type field=shape switch
            {
                Shape.Handle=>typeof(IntPtr),
                Shape.Pointer=>typeof(int).MakePointerType(),
                Shape.Reference=>typeof(string),
                Shape.BadFieldType=>typeof(short),
                _=>typeof(int)
            };
            FieldBuilder Member(string name,Type value,uint key)
            {
                var member=type.DefineField(name,value,shape switch
                {
                    Shape.PrivateField=>FieldAttributes.Private,
                    Shape.StaticField=>FieldAttributes.Public|FieldAttributes.Static,
                    _=>FieldAttributes.Public
                });
                var tag=shape==Shape.EditableField ? typeof(ExposeAttribute) : typeof(ObserveAttribute);
                member.SetCustomAttribute(new CustomAttributeBuilder(tag.GetConstructor([typeof(uint)])!,[key]));
                return member;
            }
            var member=Member("Data",field,shape==Shape.NoId ? 0u : 1u);
            if (shape==Shape.Number)
            {
                member.SetOffset(size-sizeof(int));
                if (size>=16) Member("Flag",typeof(ulong),uint.MaxValue).SetOffset(0);
            }
            if (shape==Shape.RepeatedField) Member("Other",typeof(int),1);
            if (shape==Shape.TooManyFields)
                for (uint j=2;j<=65;++j) Member("Other"+j,typeof(int),j);
            if (shape!=Shape.MissingContract)
            {
                type.AddInterfaceImplementation(typeof(ISaveState));
                foreach (var target in typeof(ISaveState).GetMethods())
                {
                    var method=type.DefineMethod(target.Name,MethodAttributes.Public|MethodAttributes.Final|
                        MethodAttributes.NewSlot|MethodAttributes.Virtual|MethodAttributes.HideBySig,
                        target.ReturnType,target.GetParameters().Select(p=>p.ParameterType).ToArray());
                    var code=method.GetILGenerator();
                    if (target.ReturnType==typeof(uint)) code.Emit(shape==Shape.ZeroVersion ? OpCodes.Ldc_I4_0 : OpCodes.Ldc_I4_1);
                    code.Emit(OpCodes.Ret);
                    type.DefineMethodOverride(method,target);
                }
            }
            type.CreateType();
        }
        var result=new MemoryStream();
        assembly.Save(result);
        result.Position=0;
        return result;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference TestSchema(string scene,Shape shape,int count,int size,string? expected,
        GameStateLimitsAttribute? limits=null)
    {
        using var stream=MakeSchema(shape,count,size,limits);
        var loader=new AssemblyLoadContext("schema",isCollectible:true);
        try
        {
            var image=loader.LoadFromStream(stream);
            if (shape==Shape.Number)
            {
                var layout=image.GetType("Game.Value0",true)!;
                int actual=System.Runtime.InteropServices.Marshal.SizeOf(layout);
                Check(actual==size,$"Generated a {actual} byte layout instead of {size}");
            }
            try
            {
                using var project=new Project(Guid.NewGuid(),scene,image,true);
                if (shape==Shape.ZeroVersion)
                {
                    var state=project.State;
                    ulong before=project.WorldDigest(state.Revision);
                    Reject<InvalidOperationException>(()=>project.Play(state.Revision));
                    // A normal start enters and leaves a provisional play generation.
                    // Keep the new edit revision to invalidate prior commands.
                    var after=project.State;
                    Check(after.Revision!=state.Revision && after==state with { Revision=after.Revision } &&
                        before==project.WorldDigest(after.Revision) && project.SaveParticipants==0,
                        "Rejected game state damaged the edited document");
                    Reject<InvalidOperationException>(()=>project.CaptureState(after.Revision));
                }
                else
                {
                    Check(expected==null,"Accepted invalid game schema "+shape+" "+count+" "+size+" actual="+project.GameStates[0].Bytes);
                    Check(project.GameStates.Count==count && project.GameStates.Sum(v=>v.Bytes)==size*count &&
                        project.GameStates.Select(v=>v.Id).SequenceEqual(Enumerable.Range(1,count).Select(n=>(uint)n)),
                        "Boundary schema dimensions changed");
                    project.Play(project.State.Revision);
                    var revision=project.State.Revision;
                    int seen=0;
                    while (true)
                    {
                        var page=project.ObserveGameState(revision,seen,127);
                        Check(page.Total==count*2 && page.Total==project.GameObservationCount &&
                            page.Fields.Length==Math.Min(127,count*2-seen),"Incorrect game observation window");
                        foreach (var record in page.Fields)
                        {
                            Check(record.StateId==seen/2+1 && record.Value=="0" &&
                                record.FieldId==(seen%2==0 ? 1u : uint.MaxValue),"Disordered observation");
                            ++seen;
                        }
                        if (page.Next==0) break;
                        Check(page.Next==seen,"Misplaced game observation cursor");
                    }
                    Check(seen==count*2,"Lost game values in a wide observation");
                    var saved=project.CaptureState(project.State.Revision);
                    Check(saved.Count==count && saved[0].Key==new SaveKey(2,0) &&
                        saved[count-1].Key==new SaveKey((ulong)count+1,0),"Invalid empty component save");
                    project.Stop(project.State.Revision);
                    project.Play(project.State.Revision,saved);
                    CompareBoundary(saved,project.CaptureState(project.State.Revision));
                    project.Stop(project.State.Revision);
                }
            }
            catch (ArgumentException error) when (expected!=null && error.Message.Contains(expected,StringComparison.Ordinal)) { }
        }
        finally { loader.Unload(); }
        return new WeakReference(loader);
    }

    private static void CheckSchemas(string scene)
    {
        List<WeakReference> images=[];
        foreach (Shape bad in new[]{Shape.MissingContract,Shape.Pointer,Shape.Handle,Shape.Reference,Shape.Generic,Shape.InvalidId})
            images.Add(TestSchema(scene,bad,1,16,"Invalid game state"));
        images.Add(TestSchema(scene,Shape.Duplicate,2,4,"Duplicate game state ID"));
        images.Add(TestSchema(scene,Shape.Number,1,16385,"exceeds 16384"));
        images.Add(TestSchema(scene,Shape.Number,17,16384,"exceeds 262144"));
        images.Add(TestSchema(scene,Shape.Number,257,4,"More than 256"));
        images.Add(TestSchema(scene,Shape.Number,1,16,"Game state limits",new(0)));
        images.Add(TestSchema(scene,Shape.Number,1,16,"Game state limits",new(maxValueBytes:65536)));
        images.Add(TestSchema(scene,Shape.Number,1,16,"Game state limits",new(maxTotalBytes:64*1024*1024+1)));
        images.Add(TestSchema(scene,Shape.Number,2,16,"exceeds 31",new(maxTotalBytes:31)));
        images.Add(TestSchema(scene,Shape.Number,1,65535,null,new(maxValueBytes:65535)));
        images.Add(TestSchema(scene,Shape.Number,257,1024,null,new(257,1024,257*1024)));
        foreach (Shape bad in new[]{Shape.PrivateField,Shape.StaticField,Shape.NoId,Shape.RepeatedField,Shape.TooManyFields})
            images.Add(TestSchema(scene,bad,1,16,"Invalid observed game value"));
        images.Add(TestSchema(scene,Shape.BadFieldType,1,16,"Unsupported observed game value"));
        images.Add(TestSchema(scene,Shape.EditableField,1,16,"only support Observe"));
        images.Add(TestSchema(scene,Shape.ZeroVersion,1,4,null));
        images.Add(TestSchema(scene,Shape.Number,16,16384,null));
        images.Add(TestSchema(scene,Shape.Number,256,1024,null));
        for (int i=0;i<10 && images.Any(a=>a.IsAlive);++i)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
        Check(images.All(a=>!a.IsAlive),"A game state schema kept its collectible assembly alive");
        Console.WriteLine($"Game schema checks passed and released {images.Count} assemblies.");
    }
}
