using System.Reflection;
using System.Text.Json;
using Cosmic.Editor.Avalonia;
using Cosmic.Editor.UI;
using Sdk=Cosmic.Editor.UI;

namespace Cosmic.Studio;

internal sealed partial class ExtensionService : IDisposable
{
    private readonly StudioWindow host;
    internal Window ActiveOwner=>host.ActiveWindow();
    private readonly Session s;
    private readonly Dictionary<string,Border> slots=new(StringComparer.Ordinal);
    private readonly List<FileSystemWatcher> watchers=[];
    private Dictionary<string,ToolModule> modules=new(StringComparer.OrdinalIgnoreCase);
    private Dictionary<string,Registration> tools=new(StringComparer.OrdinalIgnoreCase);
    internal IEnumerable<Registration> Tools=>tools.Values;
    internal ToolDrafts Drafts=>s.Edits.Tools;
    internal readonly List<WeakReference> Retired=[];
    internal string? Diagnostics {get;private set;}
    internal bool Busy {get; private set;}
    internal bool Safe {get;private set;}
    internal bool Trusted {get;private set;}
    internal bool Advanced {get;private set;}
    internal int Publications {get;private set;}
    internal string Active=>string.Join(" ",modules.Select(x=>x.Key+"@"+x.Value.Digest[..12]));
    private bool closed;
    private long request;
    private int callbacks;
    private CancellationTokenSource? active;
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(450)};
    private string Marker=>Path.Combine(s.Profile.Workspace,"StartingEditorTools.json");
    private string Grant=>Path.Combine(s.Profile.Workspace,"Security","Editor.json");
    private sealed record Permission(bool Trust,bool Advanced);

    internal ExtensionService(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        timer.Tick+=(_,_)=>{timer.Stop();_=s.TryAsync(()=>Reload());};
        Safe=s.Options.Safe || File.Exists(Marker);
        s.Extensions=this;
        s.Changed+=SelectionChanged;
    }
    internal async Task Start()
    {
        if (Safe) {s.Report("Safe mode · Optional tools disabled. Review permissions under Tools.");return;}
        if (s.Game==null) return;
        var permission=StudioProfile.Read<Permission>(Grant);
        Trusted=s.Options.TrustEditorCode || permission?.Trust==true;
        Advanced=Trusted && (s.Options.Advanced || permission?.Advanced==true);
        await Reload();
    }

    internal async Task Manage()
    {
        if (s.Game==null) throw new InvalidOperationException("Open a trusted game first.");
        if (Safe)
        {
            if (await Ui.Ask(host,"Safe mode","Optional tools are disabled for this session. Clear the startup warning for the next launch?","Keep disabled","Clear warning")==2 && File.Exists(Marker))
                File.Delete(Marker);
            return;
        }
        if (Trusted)
        {
            if (await Ui.Ask(host,"Disable local tools","Revoke trust for "+s.Game.Root+
                "\nRestart Studio to remove any in-process access. Explicit command-line grants apply on each launch.","Cancel","Revoke")!=2) return;
            await SetPermissions(false,false);
            s.Report("Local tools disabled. Restart to end all in-process access.");
            return;
        }
        if (await Ui.Ask(host,"Trust changing editor code?","Every C# file under "+Path.Combine(s.Game.Root,"Editor")+
            " runs with your full operating-system privileges, including future edits. Allow only your own reviewed workspace.","Cancel","Trust this checkout")!=2) return;
        bool advanced=await Ui.Ask(host,"Advanced panels","Include Avalonia 12.2.2 references for editor panels? Both APIs have full process access.","Standard only","Include Avalonia")==2;
        await SetPermissions(true,advanced);
    }

    internal async Task SetPermissions(bool trust,bool advanced)
    {
        if (Safe || s.Game==null || s.State.Playing)
            throw new InvalidOperationException("Reopen in normal mode and stop Play to change permissions.");
        StudioProfile.Store(Grant,new Permission(trust,trust && advanced));
        Trusted=trust;
        Advanced=trust && advanced;
        await Reload();
    }

    internal List<SourceUnit> Packages {get;}=[];
    private SourceUnit[] Inputs()
    {
        List<SourceUnit> units=[];
        if (s.Game!=null && Trusted)
            units.Add(new("local",Path.Combine(s.Game.Root,"Editor"),Advanced));
        units.AddRange(Packages);
        return units.ToArray();
    }
    private void Watch(SourceUnit[] inputs)
    {
        foreach (var old in watchers) old.Dispose();
        watchers.Clear();
        foreach (var input in inputs)
        {
            if (!Directory.Exists(input.Root) || input.Approved!=null) continue;
            var watcher=new FileSystemWatcher(input.Root,"*.cs"){IncludeSubdirectories=true,
                NotifyFilter=NotifyFilters.FileName|NotifyFilters.LastWrite|NotifyFilters.Size};
            void Saved(object? sender,FileSystemEventArgs e)=>Dispatch.UIThread.Post(()=>
            {
                if (closed) return;
                timer.Stop();
                timer.Start();
            });
            watcher.Created+=Saved;watcher.Deleted+=Saved;watcher.Changed+=Saved;watcher.Renamed+=Saved;
            watcher.Error+=(_,_)=>Dispatch.UIThread.Post(()=>s.Report("Editor watcher overflow · reload editor scripts.",true));
            watchers.Add(watcher);
            watcher.EnableRaisingEvents=true;
        }
    }

    internal async Task<bool> Reload(bool force=false,CancellationToken cancel=default)
    {
        if (closed || Safe) return false;
        timer.Stop();
        long ticket=++request;
        active?.Cancel();
        using var job=CancellationTokenSource.CreateLinkedTokenSource(s.Token,cancel);
        active=job;
        var token=job.Token;
        Busy=true;
        var created=new List<ToolModule>();
        bool marked=false;
        try
        {
            var inputs=Inputs();
            // Withdraw a removed or changed grant before compiling anything.
            // A syntax error in a different tool must not keep it registered.
            var authorized=inputs.ToDictionary(x=>x.Id,StringComparer.OrdinalIgnoreCase);
            var retained=modules.Where(pair=>authorized.TryGetValue(pair.Key,out var unit) &&
                (unit.Approved==null || unit.Approved==pair.Value.Digest))
                .ToDictionary(x=>x.Key,x=>x.Value,StringComparer.OrdinalIgnoreCase);
            if (retained.Count!=modules.Count)
                Publish(retained,tools.Values.Where(x=>retained.ContainsKey(x.Origin))
                    .ToDictionary(x=>x.Id,StringComparer.OrdinalIgnoreCase));
            Watch(inputs);
            var prior=modules.ToDictionary(x=>x.Key,x=>x.Value.Digest,StringComparer.OrdinalIgnoreCase);
            var images=modules.Where(x=>x.Value.Image!=null).ToDictionary(x=>x.Key,x=>x.Value.Image!,StringComparer.OrdinalIgnoreCase);
            var compiled=await Task.Run(async ()=>
            {
                var set=new List<EditorBinary>();
                foreach (var unit in inputs)
                {
                    var snap=EditorCompiler.Inspect(unit,token);
                    if (force || snap.Digest!=prior.GetValueOrDefault(unit.Id))
                    {
                        var binary=await EditorCompiler.Compile(snap,images,token).ConfigureAwait(false);
                        if (binary.Image is { } image) images[unit.Id]=image;
                        set.Add(binary);
                    }
                    else set.Add(new(snap,null,"",0));
                }
                foreach (var part in set)
                    if (EditorCompiler.Inspect(part.Input.Unit,token).Digest!=part.Input.Digest)
                        throw new IOException("Editor input changed. Waiting for the latest save.");
                return set;
            },token);
            token.ThrowIfCancellationRequested();
            if (!force && compiled.Count==modules.Count && compiled.All(x=>prior.GetValueOrDefault(x.Input.Unit.Id)==x.Input.Digest))
            { Diagnostics=null;return true; }
            if (s.State.Playing) s.Report("Editor build ready · waiting for Stop.");
            while (callbacks>0 || s.Writing || s.Compiling || s.State.Playing || host.Dock.Dragging)
            {
                do {await Task.Delay(60,token);}
                while (callbacks>0 || s.Writing || s.Compiling || s.State.Playing || host.Dock.Dragging);
                await Task.Run(()=>
                {
                    foreach (var part in compiled)
                        if (EditorCompiler.Inspect(part.Input.Unit,token).Digest!=part.Input.Digest)
                            throw new IOException("Queued editor tools changed before activation. Reload to try again.");
                },token);
            }
            token.ThrowIfCancellationRequested();
            StudioProfile.Store(Marker,new {sources=compiled.Select(x=>x.Input.Digest),started=DateTime.UtcNow});
            marked=true;
            var next=new Dictionary<string,ToolModule>(StringComparer.OrdinalIgnoreCase);
            var entries=new Dictionary<string,Registration>(StringComparer.OrdinalIgnoreCase);
            foreach (var part in compiled)
            {
                var unit=part.Input.Unit;
                if (force || !modules.TryGetValue(unit.Id,out var module) || module.Digest!=part.Input.Digest)
                {
                    module=new(part,next);
                    created.Add(module);
                }
                next.Add(unit.Id,module);
                foreach (var tool in module.Tools)
                    if (!entries.TryAdd(tool.Id,tool))
                        throw new InvalidDataException("Duplicate editor registration "+tool.Id+".");
            }
            Publish(next,entries);
            ++Publications;
            created.Clear();
            Diagnostics=null;
            var ms=compiled.Sum(c=>c.Milliseconds);
            s.Report($"Editor tools active · {entries.Count} registrations · {ms:F0} ms · {Active}");
            return true;
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) {return false;}
        catch (Exception e)
        {
            Diagnostics=e.GetBaseException().Message;
            s.Report("Editor tools · "+Diagnostics+"\nActive "+Active,true);
            return false;
        }
        finally
        {
            foreach (var failed in created.AsEnumerable().Reverse()) failed.Dispose();
            if (ticket==request) { Busy=false;active=null; }
            if (marked)
                try { File.Delete(Marker); } catch (IOException e) {s.Error(e);}
        }
    }

    private static bool IsPanel(Registration tool)=>tool.Provider is IEditorWindow or IAvaloniaPanel;
    internal static string PanelId(string id)=>"extension."+id;
    private readonly HashSet<Control> pendingDraws=[];
    private void SelectionChanged()
    {
        foreach (var entry in tools.Values)
            if (entry.Provider is ISelectionWindow && slots[entry.Id].Child is { } content)
                RequestDraw(entry,content);
    }
    private void RequestDraw(Registration entry,Control content)
    {
        // Never redraw from a document mutation, an input callback or the
        // publication of a new assembly. Ignore stale panels after a reload.
        if (closed || !pendingDraws.Add(content)) return;
        Dispatch.UIThread.Post(()=>
        {
            pendingDraws.Remove(content);
            if (closed || !slots.TryGetValue(entry.Id,out var slot) || slot.Child!=content ||
                host.Dock.Find(PanelId(entry.Id))==null) return;
            ++callbacks;
            try
            {
                var panel=Content(entry,modules[entry.Origin],out var context);
                slot.Child=panel;
                context.Published=true;
            }
            catch (Exception e) {s.Report("Could not refresh "+entry.Title+" · "+e.Message,true);}
            finally {--callbacks;}
        });
    }
    private Control Content(Registration entry,ToolModule module,out EditorContext context)
    {
        context=new(s,module.Lifetime);
        if (entry.Provider is IAvaloniaPanel panel)
        {
            var control=panel.Create(context);
            if (control==null || control.Parent!=null || control is TopLevel)
                throw new InvalidOperationException("An advanced panel must supply unparented content.");
            return control;
        }
        Control? content=null;
        var view=new ToolView(s,entry.Id,Drafts,module.Lifetime,()=>RequestDraw(entry,
            content ?? throw new InvalidOperationException("Request a refresh from a tool callback after Draw.")));
        ((IEditorWindow)entry.Provider).Draw(context,view);
        return content=view.Finish();
    }
    private void Open(string id)
    {
        var entry=tools[id];
        var module=modules[entry.Origin];
        ++callbacks;
        try
        {
            if (IsPanel(entry))
            {
                var slot=slots[id];
                if (slot.Child==null || entry.Provider is ISelectionWindow && host.Dock.Find(PanelId(id))==null)
                {
                    slot.Child=Content(entry,module,out var context);
                    context.Published=true;
                }
                host.Dock.Show(PanelId(id));
            }
            else ((IEditorCommand)entry.Provider).Execute(new EditorContext(s,module.Lifetime){Published=true});
        }
        finally {--callbacks;}
    }

    private void Publish(Dictionary<string,ToolModule> next,Dictionary<string,Registration> entries)
    {
        // Prepare replacement content for open windows before disturbing the
        // working set. Tools not already in a workspace stay undisplayed.
        var content=new Dictionary<string,(Control Panel,EditorContext Context)>();
        foreach (var entry in entries.Values.Where(IsPanel))
        {
            if (host.Dock.Find(PanelId(entry.Id))==null) continue;
            if (tools.TryGetValue(entry.Id,out var current) && ReferenceEquals(current.Provider,entry.Provider)) continue;
            var child=Content(entry,next[entry.Origin],out var context);
            content.Add(entry.Id,(child,context));
        }
        // Updating an unrelated window must leave current text boxes, their
        // caret positions and IME composition in place in every Inspector.
        static bool Inspects(Registration entry)=>entry.Provider is ICustomInspector or IInspectorPanel or IPropertyDrawer;
        bool inspectorChanged=tools.Values.Where(Inspects).Any(old=>!entries.TryGetValue(old.Id,out var nextEntry) ||
            !ReferenceEquals(nextEntry.Provider,old.Provider)) ||
            entries.Values.Where(Inspects).Any(entry=>!tools.TryGetValue(entry.Id,out var old) ||
            !ReferenceEquals(entry.Provider,old.Provider));
        var prior=modules;
        foreach (var entry in tools.Values)
        {
            host.Commands.Remove(PanelId(entry.Id));
            if (IsPanel(entry) && (!entries.TryGetValue(entry.Id,out var newer) || !IsPanel(newer)) &&
                slots.TryGetValue(entry.Id,out var slot))
            {
                slot.Child=Ui.Label("Provider unavailable · "+entry.Title,13,Warn);
                if (host.Dock.Find(PanelId(entry.Id))==null) host.Dock.Unregister(PanelId(entry.Id));
            }
        }
        tools=entries;
        modules=next;
        foreach (var entry in tools.Values)
        {
            bool panel=IsPanel(entry);
            if (!panel && entry.Provider is not IEditorCommand) continue;
            string id=entry.Id;
            if (panel)
            {
                if (!slots.TryGetValue(id,out var slot)) slot=slots[id]=new Border();
                if (content.TryGetValue(id,out var built))
                {
                    slot.Child=built.Panel;
                    built.Context.Published=true;
                }
                else if (host.Dock.Find(PanelId(id))==null) slot.Child=null;
                host.Dock.RegisterExtension(new(PanelId(id),entry.Title,"script",slot));
            }
            host.Commands.Add(PanelId(id),new(PanelId(id),panel ? "Window" : "Tools",entry.Title,()=>Open(id),Owner:entry.Origin));
        }
        host.ApplyExtensions(inspectorChanged);
        foreach (var old in prior.Values.Except(next.Values).Reverse())
        {
            Retired.Add(new(old));
            old.Dispose();
        }
        if (Retired.Count>200) Retired.RemoveRange(0,Retired.Count-200);
    }

    internal Sdk.Section? Describe(ulong script,string name,Cosmic.Tools.Member[] fields,string? choice)
    {
        if (choice=="builtin") return null;
        var candidates=tools.Values.Where(x=>x.Provider is ICustomInspector && (choice==null || choice==x.Key) &&
            ScriptId(x)==script).ToArray();
        if (candidates.Length!=1) return null;
        foreach (var entry in candidates)
        {
            if (entry.Provider is not ICustomInspector provider) continue;
            try
            {
                if (provider.Script!=script) continue;
                var schema=new Schema(script,name,fields.Select(f=>new Sdk.Field(f.Field.ToString(),f.Name,f.Type,f.Minimum,f.Maximum)).ToArray());
                var custom=provider.Describe(schema);
                if (custom==null) continue;
                if (string.IsNullOrWhiteSpace(custom.Title) || custom.Fields.Count!=fields.Length ||
                    custom.Fields.Any(f=>string.IsNullOrWhiteSpace(f.Label)) ||
                    !custom.Fields.Select(f=>f.Id).Order().SequenceEqual(schema.Fields.Select(f=>f.Id).Order()))
                    throw new InvalidDataException("An inspector must bind each field exactly once.");
                return custom;
            }
            catch (Exception e) {s.Report("Using built-in Inspector · "+entry.Id+" · "+e.Message,true);}
        }
        return null;
    }

    public void Dispose()
    {
        if (closed) return;
        closed=true;
        s.Changed-=SelectionChanged;
        timer.Stop();active?.Cancel();
        foreach (var watcher in watchers) watcher.Dispose();
        foreach (var slot in slots.Values) slot.Child=null;
        foreach (var module in modules.Values.Reverse()) module.Dispose();
        tools.Clear();
        modules.Clear();
    }
}
