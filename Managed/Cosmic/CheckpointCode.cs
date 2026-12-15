using System.Reflection;
using System.Runtime.CompilerServices;

namespace Cosmic;

// Bind engine code once when a host enables gameplay checkpoints.
// The two groups only prepare method bodies. They never touch a game,
// synthesize a request, call a serializer or open a file.
internal static class CheckpointCode
{
    private static readonly Lazy<bool> Ready=new(Compile);
    internal static void Prepare()
    {
        if (!RuntimeFeature.IsDynamicCodeCompiled) return;
        _=Ready.Value;
    }

    private static bool Compile()
    {
        if (ExecutionContext.IsFlowSuppressed()) CompileGroups();
        else
        {
            using var suppressed=ExecutionContext.SuppressFlow();
            CompileGroups();
        }
        return true;
    }

    private static void CompileGroups()
    {
        // Keep this outside a type initializer. Let a worker prepare the
        // encoding and storage methods while we bind the simulation path.
        Parallel.Invoke(new ParallelOptions { MaxDegreeOfParallelism=2,TaskScheduler=TaskScheduler.Default },
                        Simulation,Storage);
    }

    private const BindingFlags Methods=BindingFlags.Instance|BindingFlags.Static|BindingFlags.DeclaredOnly|
                                       BindingFlags.Public|BindingFlags.NonPublic;
    private static void Bind(Type type,string name)
    {
        var method=type.GetMethod(name,Methods) ?? throw new MissingMethodException(type.FullName,name);
        RuntimeHelpers.PrepareMethod(method.MethodHandle);
    }

    private static void Simulation()
    {
        Bind(typeof(Dispatcher),"ConfirmCommit");
        Bind(typeof(Dispatcher),nameof(Dispatcher.WriteRecords));
        Bind(typeof(CheckpointWriter),nameof(CheckpointWriter.TryRequest));
        Bind(typeof(CheckpointWriter),nameof(CheckpointWriter.Confirm));
        Bind(typeof(CheckpointWriter),nameof(CheckpointWriter.Read));
        Bind(typeof(CheckpointTransfer),nameof(CheckpointTransfer.Submit));
        Bind(typeof(ScriptContext),nameof(ScriptContext.TryRequestCheckpoint));
        Bind(typeof(ScriptContext),"get_Checkpoint");
    }

    private static void Storage()
    {
        Bind(typeof(SaveBuffer),nameof(SaveBuffer.Reserve));
        Bind(typeof(SaveBuilder),nameof(SaveBuilder.BeginPrivate));
        Bind(typeof(SaveBuilder),nameof(SaveBuilder.AppendState));
        Bind(typeof(SaveBuilder),nameof(SaveBuilder.AppendLevel));
        Bind(typeof(LevelPosition),nameof(LevelPosition.Write));
        Bind(typeof(SaveKey),nameof(SaveKey.CompareTo));
        Bind(typeof(SaveBuilder),nameof(SaveBuilder.CommitPrivate));
        Bind(typeof(GameSaveSlot),nameof(GameSaveSlot.CommitPrivate));
        Bind(typeof(SaveNative),nameof(SaveNative.Commit));
        foreach (var m in typeof(StateWriter).GetMethods(Methods))
            if (m.Name is nameof(StateWriter.Write) or nameof(StateWriter.WriteBytes))
                RuntimeHelpers.PrepareMethod(m.MethodHandle);
    }
}
