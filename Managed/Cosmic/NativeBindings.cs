using System.Diagnostics.CodeAnalysis;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Cosmic;

public static class NativeBindings
{
    // Do not keep a script assembly alive after its owning host unloads.
    private static readonly ConditionalWeakTable<Type,object> Prepared = new();

    // Opt in once for a class of required native imports after checking
    // the module version. Source-generated LibraryImport wrappers put the
    // actual P/Invoke on private methods. Resolve those before tick one.
    public static void Prepare(
        [DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.PublicMethods |
                                    DynamicallyAccessedMemberTypes.NonPublicMethods)] Type bindings)
    {
        ArgumentNullException.ThrowIfNull(bindings);
        if (!RuntimeFeature.IsDynamicCodeCompiled || Prepared.TryGetValue(bindings,out _)) return;
        const BindingFlags methods = BindingFlags.Public | BindingFlags.NonPublic |
                                     BindingFlags.Static | BindingFlags.DeclaredOnly;
        foreach (var method in bindings.GetMethods(methods))
            if ((method.Attributes & MethodAttributes.PinvokeImpl) != 0)
                Marshal.Prelink(method);
            else if (!method.ContainsGenericParameters && method.IsDefined(typeof(LibraryImportAttribute),false))
                // Source-generated wrappers can contain managed marshalling
                // code. Compile it before the first tick without invoking it.
                RuntimeHelpers.PrepareMethod(method.MethodHandle);
        // A concurrent first open can also perform the idempotent lookup.
        // Never hold a global lock across a module's user-supplied resolver.
        Prepared.AddOrUpdate(bindings,new object());
    }
}
