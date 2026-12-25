using System.Linq.Expressions;
using System.Reflection;
using System.Runtime.CompilerServices;

namespace Cosmic;

internal sealed unsafe partial class Dispatcher
{
    // One lazy factory per registration, shared by simultaneous loads of
    // this assembly. No process-wide Type cache can pin a reloaded game.
    private sealed record Registration(Type Type, Group? Observed, int PoolSize, uint PoolSizeField, int Index, UpdateKind Update)
    {
        internal readonly Lazy<Func<Behaviour>> Constructor = new(()=>Compile(Type));

        private static Func<Behaviour> Compile(Type type)
        {
            var factory=Expression.Lambda<Func<Behaviour>>(Expression.New(type)).Compile();
            RuntimeHelpers.PrepareDelegate(factory);
            return factory;
        }
    }

    private Func<Behaviour>?[]? initializers;

    // Pay compilation cost only for a frequently repeated type. This stays
    // on the loader, even if the scene also contains many uncommon types.
    // The delegate itself is invoked only on the owning thread in the
    // original attachment order. AOT and small loads keep the normal path.
    private void PrepareConstructors(in Native.LevelInputs input,CancellationToken cancel)
    {
        const int threshold=256;
        bool accelerated=instances.Length>=threshold && RuntimeFeature.IsDynamicCodeCompiled;
        if (!accelerated && watched==null) return;
        int[]? counts=null;
        if (accelerated)
        {
            counts=new int[types.Count];
            for (int i=0;i<instances.Length;++i)
            {
                if ((i&255)==0) cancel.ThrowIfCancellationRequested();
                ++counts[types[input.Bindings[i].Script].Index];
            }
        }
        for (int i=0;i<instances.Length;++i)
        {
            if ((i&255)==0) cancel.ThrowIfCancellationRequested();
            ref readonly var link=ref input.Bindings[i];
            var registration=types[link.Script];
            if (counts!=null && counts[registration.Index]>=threshold)
            {
                initializers ??= new Func<Behaviour>?[instances.Length];
                initializers[i]=registration.Constructor.Value;
            }
            registration.Observed?.AddSlot(input.Rows[link.Row].Id,i);
        }
    }

    // Keep exception attribution identical to Activator.CreateInstance.
    // A component may deliberately throw a TargetInvocationException.
    private static Behaviour Construct(Func<Behaviour> factory)
    {
        try { return factory(); }
        catch (Exception error) { throw new TargetInvocationException(error); }
    }

    private static class LevelCode
    {
        private const BindingFlags Flags=BindingFlags.Instance | BindingFlags.NonPublic;
        private static bool Bind(Type type,params string[] names)
        {
            if (RuntimeFeature.IsDynamicCodeCompiled)
                foreach (string name in names)
                    RuntimeHelpers.PrepareMethod(type.GetMethod(name,Flags)!.MethodHandle);
            return true;
        }

        private static readonly Lazy<bool> Physics = new(()=>Bind(typeof(PhysicsWorld),
            nameof(PhysicsWorld.Start),nameof(PhysicsWorld.Matches),nameof(PhysicsWorld.PrepareHandlers)));
        private static readonly Lazy<bool> Pool = new(()=>Bind(typeof(SpawnBook),
            nameof(SpawnBook.CaptureChildren),nameof(SpawnBook.Track)));
        private static readonly Lazy<bool> Host = new(()=>Bind(typeof(PlayScope),nameof(PlayScope.Close)));

        internal static void Prepare(PlayScope scope)
        {
            _=Host.Value;
            if (scope.Physics!=null) _=Physics.Value;
            if (scope.Spawns!=null) _=Pool.Value;
        }
    }
}
