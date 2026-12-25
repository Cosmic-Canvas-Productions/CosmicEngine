using System.Reflection;
using System.Runtime.CompilerServices;

namespace Cosmic.Tools;

internal sealed class ScriptSource : IDisposable
{
    internal sealed class Build : IDisposable
    {
        internal ScriptImage Image { get; }
        internal ScriptImage.Context Context { get; }
        internal Assembly Assembly { get; }

        internal Build(ScriptImage image)
        {
            Image = image;
            Context = new(image);
            try { Assembly = Context.LoadGame(); }
            catch { Retire(); throw; }
        }
        internal bool Retire()
        {
            try { Context.Unload(); return true; }
            catch
            {
                // In .NET 10 a throwing Unloading handler can interrupt
                // teardown after finalization is suppressed. The runtime
                // has detached those handlers. Give it one bounded retry
                // to release the loader, and still report the failure.
                try { Context.Unload(); } catch { }
                return false;
            }
        }
        public void Dispose() => Retire();
    }

    private readonly string path;
    private readonly List<WeakReference> retiring = [];
    private Build? active;
    private int reading, updating, retirementErrors;
    internal ScriptImage? Current => active?.Image;
    // Enumerate data only. Invocation is an explicit action in a trusted
    // project. No Type, MethodInfo or delegate is held after returning.
    private const string ControlPrefix="Cosmic.UI.Control.";
    [MethodImpl(MethodImplOptions.NoInlining)]
    internal string[] ScreenControls()
    {
        if (active?.Assembly is not {} game) return [];
        return game.GetCustomAttributes<AssemblyMetadataAttribute>()
            .Where(item=>item.Key.StartsWith(ControlPrefix,StringComparison.Ordinal))
            .Select(item=>item.Key[ControlPrefix.Length..]).Where(name=>name.Length is >=1 and <=64 &&
                name.All(c=>char.IsAsciiLetterOrDigit(c) || c is '_' or '-')).Distinct().Order().Take(256).ToArray();
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    internal byte[] InstantiateScreen(string name)
    {
        if (active?.Assembly is not {} game || !ScreenControls().Contains(name))
            throw new InvalidOperationException("Rebuild and select a published C# control.");
        var typeName=game.GetCustomAttributes<AssemblyMetadataAttribute>()
            .Single(a=>a.Key==ControlPrefix+name).Value;
        var type=game.GetType(typeName ?? "",true)!;
        var method=type.GetMethod("Compose",BindingFlags.Public|BindingFlags.Static|BindingFlags.DeclaredOnly,Type.EmptyTypes);
        if (method==null || method.ReturnType!=typeof(byte[]) || method.ContainsGenericParameters)
            throw new InvalidOperationException("Provide public static byte[] Compose() on the registered type.");
        byte[] binary=method.CreateDelegate<Func<byte[]>>()();
        return binary is {Length:>0 and <=4194304} ? binary.ToArray() :
            throw new InvalidDataException("A control factory must return a cooked component up to 4 MiB.");
    }
    // Optional API supplied by the approved runtime source package. The
    // host never stores a delegate to the game or its collectible types.
    [MethodImpl(MethodImplOptions.NoInlining)]
    internal bool BindTuning(Func<ulong,ulong,ScriptField,AssetKind,ScriptField> sample)
    {
        if (active?.Assembly is not {} game) return false;
        var metadata=game.GetCustomAttributes<AssemblyMetadataAttribute>()
            .SingleOrDefault(x=>x.Key=="Cosmic.PlayTuning");
        if (metadata==null) return false;
        var type=game.GetType("Cosmic.PlayTuning",true)!;
        const string error="The Play tuning contract changed. Review com.cosmic.tuning.";
        void Bind<T>(string name,T callback) where T:Delegate
        {
            var bind=type.GetMethod(name,BindingFlags.Static|BindingFlags.NonPublic,[typeof(T)])
                ?? throw new InvalidOperationException(error);
            bind.CreateDelegate<Action<T>>()(callback);
        }
        switch (metadata.Value)
        {
            case "2": Bind("BindStudioV2",sample);break;
            case "1":
                Bind<Func<ulong,ulong,ulong,uint,float,float>>("BindStudioV1",
                    (generation,id,script,field,value)=>sample(generation,id,new(script,field,value),0).Number);
                break;
            default: throw new InvalidOperationException(error);
        }
        return true;
    }
    internal int RetirementErrors => Volatile.Read(ref retirementErrors);
    internal int Pending
    {
        get
        {
            retiring.RemoveAll(context => !context.IsAlive);
            return retiring.Count;
        }
    }

    internal ScriptSource(string file,bool deferred=false)
    {
        path = Path.GetFullPath(file);
        if (!deferred) active = new(Capture(default));
    }

    // Keep the entry Assembly out of the server's long-lived async frame.
    [MethodImpl(MethodImplOptions.NoInlining)]
    internal GameActions ReadActions()=>new(active?.Assembly);

    [MethodImpl(MethodImplOptions.NoInlining)]
    internal Project Open(string scene, string? catalog, string? library, Guid game = default,
                          string? contentCache = null,string? motion=null,uint motionMiB=256,uint poseSlots=0,
                          bool characterSource=false)
    {
        if (motion!=null || characterSource) return Project.OpenCharacter(game,scene,library ??
            throw new InvalidDataException("A character requires its model library"),motion,active?.Assembly,
            motionLimitBytes:(ulong)motionMiB<<20,poseSlots:poseSlots);
        if (contentCache == null) return new(game,scene,active?.Assembly,catalogFile:catalog,libraryFile:library);
        if (catalog != null || library == null) throw new ArgumentException("Expected an editable library");
        return Project.OpenEditable(game,scene,library,contentCache,active?.Assembly);
    }

    internal ScriptImage Capture(CancellationToken token, bool inspect = false)
    {
        if (Interlocked.CompareExchange(ref reading,1,0)!=0)
            throw new InvalidOperationException("Another script read is in progress");
        try { return new(path,token,inspect); }
        finally { Volatile.Write(ref reading,0); }
    }

    internal Update Begin(Project project, Revision stamp)
    {
        var next = new Update(this,project,stamp);
        if (Interlocked.CompareExchange(ref updating,1,0) != 0)
            throw new InvalidOperationException("Another script replacement is in progress");
        return next;
    }

    // Only one candidate can consume space and publish at once. Neither
    // building a dispatch table nor unloading the retired code holds the
    // scene lock. A concurrent edit wins if it arrives before publication.
    internal sealed class Update(ScriptSource source, Project project, Revision stamp) : IDisposable
    {
        private Build? build;
        private Project.PreparedScripts? scripts;
        private bool disposed;

        internal GameActions? Prepare(string expected, CancellationToken token,ScriptImage? candidate=null)
        {
            var image = candidate ?? source.Capture(token);
            if (image.Digest != expected)
                throw new InvalidOperationException("The selected build changed. Inspect it again");
            if (source.Current is { } current)
            {
                if (image.Name != current.Name)
                    throw new InvalidOperationException("The game assembly name changed");
                if (image.NativeDigest != current.NativeDigest)
                    throw new InvalidOperationException("Native game libraries changed. Restart the host");
                if (image.Digest == current.Digest) return null;
            }
            token.ThrowIfCancellationRequested();
            build = new Build(image);
            token.ThrowIfCancellationRequested();
            scripts = project.PrepareScripts(stamp,build.Assembly,token);
            return scripts.Actions;
        }

        // Called once under the command gate. Everything after the native
        // validation succeeds is a reference swap or a reserved list write.
        internal void Publish()
        {
            if (scripts == null) return;
            var previous = source.active;
            var retired = previous==null ? null : new WeakReference(previous.Context,trackResurrection:true);
            if (retired!=null) source.retiring.EnsureCapacity(source.retiring.Count+1);
            project.PublishScripts(stamp,scripts);
            source.active = build!;
            build = previous;
            scripts = null;
            if (retired!=null) source.retiring.Add(retired);
        }

        // On rejection we own the candidate. On success we own its
        // predecessor. A throwing game unload handler cannot undo a commit.
        public void Dispose()
        {
            if (disposed) return;
            disposed = true;
            scripts?.Dispose();
            if (build != null && !build.Retire()) Interlocked.Increment(ref source.retirementErrors);
            build = null;
            scripts = null;
            Volatile.Write(ref source.updating,0);
        }
    }

    public void Dispose() => active?.Dispose();
}
