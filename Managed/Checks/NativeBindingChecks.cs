using Cosmic;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using static Checks.Program;

namespace Checks;

internal static class NativeBindingChecks
{
    internal static class Module
    {
        [DllImport("CosmicNative", ExactSpelling = true)]
        [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
        internal static extern uint cosmic_version();
    }

    private static class Incomplete
    {
        [DllImport("CosmicNative", ExactSpelling = true)]
        [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
        private static extern void cosmic_missing_test_symbol();
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference OpenAndRelease()
    {
        var context = new AssemblyLoadContext("Play module", isCollectible:true);
        try
        {
            var other = context.LoadFromAssemblyPath(typeof(Module).Assembly.Location);
            var bindings = other.GetType(typeof(Module).FullName!,throwOnError:true)!;
            Check(bindings != typeof(Module), "Did not load an isolated binding class");
            NativeBindings.Prepare(bindings);
            NativeBindings.Prepare(bindings);
            return new WeakReference(context);
        }
        finally { context.Unload(); }
    }

    internal static void Run()
    {
        try
        {
            NativeBindings.Prepare(null!);
            throw new Exception("Accepted a null binding type");
        }
        catch (ArgumentNullException) {}
        if (!RuntimeFeature.IsDynamicCodeCompiled) return;
        // A failed import must not enter the cache. Private DllImports
        // generated under a LibraryImport wrapper need the same checks.
        for (int attempt=0; attempt<2; ++attempt)
        {
            try
            {
                NativeBindings.Prepare(typeof(Incomplete));
                throw new Exception("Accepted a missing native entry point");
            }
            catch (EntryPointNotFoundException) {}
        }
        Parallel.For(0,128,_ =>
        {
            NativeBindings.Prepare(typeof(Module));
            Check(Module.cosmic_version() != 0,"Invalid module version");
        });
        var weak = OpenAndRelease();
        for (int i=0; i<10 && weak.IsAlive; ++i)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
        Check(!weak.IsAlive, "Binding preparation retained an unloaded assembly");
        Console.WriteLine("C# binding checks passed for missing imports, 128 concurrent calls and collectible assembly release");
    }
}
