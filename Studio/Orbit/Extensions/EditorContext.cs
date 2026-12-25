using System.Numerics;
using Avalonia.Interactivity;
using Cosmic.Editor.UI;
using Cosmic.UI;

namespace Cosmic.Studio;

internal sealed partial class EditorContext(Session session,CancellationToken lifetime,bool inspection=false) : IEditorContext,ISceneEditor
{
    internal bool Published {get;set;}
    public CancellationToken Lifetime=>lifetime;
    private void Check()
    {
        Dispatch.UIThread.VerifyAccess();
        lifetime.ThrowIfCancellationRequested();
        if (session.Closed) throw new ObjectDisposedException("Studio");
    }
    private void Check(Selection expected)
    {
        VerifySnapshot(expected);
        if (inspection || !Published || !session.Ready || expected.Playing || session.Project.State.Playing)
            throw new InvalidOperationException("The extension can edit only in a live, stopped workspace.");
    }
    private void VerifySnapshot(Selection expected)
    {
        Check();
        ArgumentNullException.ThrowIfNull(expected);
        if (expected.Revision!=session.Tools.Status().Revision || expected.Session!=session.Project.State.Revision.Generation ||
            !expected.Objects.Select(x=>x.Id).SequenceEqual(session.Selection))
            throw new InvalidOperationException("The selection or document changed. Capture again.");
    }
    public Selection Capture()
    {
        lock (session.Tools.Commands)
        {
            Check();
            var state=session.Project.State;
            var items=session.Selection.Select(session.Project.Find)
                .Select(o=>new Target(o.Id,o.Name,o.Local.Translation)
                    {Parent=o.Parent,Local=o.Local,MaterialSlots=o.Mesh?.Materials.Length ?? 0}).ToArray();
            return new(session.Tools.Status().Revision,state.Revision.Generation,state.Playing,Array.AsReadOnly(items));
        }
    }
    public void Position(Selection expected,ulong id,Vector3 position)
    {
        lock (session.Tools.Commands)
        {
            Check(expected);
            if (!session.Selection.Contains(id)) throw new InvalidOperationException("Choose a selected object.");
            session.Tools.Position(expected.Revision,id.ToString(),position.X,position.Y,position.Z);
        }
        session.Refresh();
    }
    public void SetTransforms(Selection expected,IReadOnlyList<ObjectTransform> changes)
    {
        Check();
        ArgumentNullException.ThrowIfNull(changes);
        int count=changes.Count;
        if (count is <1 or >Project.MaximumSceneObjects) throw new ArgumentOutOfRangeException(nameof(changes));
        // Snapshot caller-owned lists before validating under the document
        // lock. Never take a parent or a list of eligible IDs on trust.
        var copy=new ObjectTransform[count];
        for (int i=0;i<count;i++) copy[i]=changes[i];
        lock (session.Tools.Commands)
        {
            Check(expected);
            var available=session.Selection.ToHashSet();
            var updates=new Cosmic.Tools.Placement[count];
            for (int i=0;i<count;i++)
            {
                var change=copy[i];
                if (!available.Remove(change.Id)) throw new InvalidOperationException("Use each selected object at most once.");
                var item=session.Project.Find(change.Id);
                updates[i]=new(item.Id.ToString(),item.Parent.ToString(),EditService.Matrix(change.Local));
            }
            session.Tools.TransformBatch(expected.Revision,updates);
        }
        session.Refresh();
    }
    public void AssignMaterial(Selection expected,ulong id,int slot,AssetInfo material)
    {
        ArgumentNullException.ThrowIfNull(material);
        lock (session.Tools.Commands)
        {
            Check(expected);
            if (!session.Selection.Contains(id)) throw new InvalidOperationException("Choose a selected object.");
            if (material.Kind!=AssetKind.Material || !session.Assets.Contains(material))
                throw new InvalidOperationException("Choose a current material from this project.");
            if ((uint)slot>=(session.Project.Find(id).Mesh?.Materials.Length ?? 0))
                throw new ArgumentOutOfRangeException(nameof(slot),"Choose an existing material slot.");
            session.Edits.Assign(new(id,expected.Revision,RefKind.Material,slot),
                new(RefKind.Material,material.Id,material.Name));
        }
    }
    public void Select(Selection expected,ulong id)
    {
        lock (session.Tools.Commands)
        {
            Check(expected);
            session.Tools.Select(expected.Revision,id.ToString());
        }
        session.Refresh();
    }
    public Component ReadScreen(string name)
    {
        Check();
        var files=session.Game?.ReadScreen(name) ?? throw new InvalidOperationException("Open a project.");
        return new UiDocument(files.Layout.Text ?? throw new FileNotFoundException(files.Layout.Relative),
            files.Layout.Relative,files.Styles.Text,files.Theme.Text).Component;
    }
    public void PickAsset(Selection expected,AssetKind kind,Action<AssetInfo> selected)
    {
        Check(expected);
        var owner=session.Extensions?.ActiveOwner ?? throw new InvalidOperationException("No active Studio window.");
        var chooser=new Picker<AssetInfo>("Choose "+kind,()=>session.Assets.Where(x=>x.Kind==kind)
            .Select(x=>new Choice<AssetInfo>(x.Name,x.Id.ToString(),x,kind switch
                {AssetKind.Mesh=>"cube",AssetKind.Material=>"material",_=>"script"})),asset=>session.Try(()=>
            {
                Check(expected);
                if (!session.Assets.Contains(asset)) throw new InvalidOperationException("This asset changed.");
                selected(asset);
            }));
        var registration=lifetime.Register(()=>Dispatch.UIThread.Post(()=>{if (chooser.IsVisible) chooser.Close();}));
        chooser.Closed+=(_,_)=>registration.Dispose();
        chooser.Show(owner);
    }
    public void Report(string message)
    {
        Check();
        if (inspection) return;
        session.Report(message);
        session.Activity.Record("Extension","Tool message",message,combine:true);
    }
}

internal sealed class ToolView(Session session,string id,ToolDrafts drafts,CancellationToken token,Action? refresh=null) : IView
{
    private readonly StackPanel root=Column();
    private readonly HashSet<string> entries=new(StringComparer.Ordinal);
    public void Refresh()
    {
        Dispatch.UIThread.VerifyAccess();
        token.ThrowIfCancellationRequested();
        refresh?.Invoke();
    }
    internal Control Finish()
    {
        root.Margin=new(16);
        root.Spacing=12;
        return Ui.Scroll(root);
    }
    private void Add(Control control)
    {
        if (root.Children.Count>=256) throw new InvalidOperationException("Too many tool controls.");
        root.Children.Add(control);
    }
    public void Label(string text,bool heading=false)
    {
        var label=Ui.Label(text,heading ? 17 : 13,heading ? Fore : Muted,heading);
        label.TextWrapping=TextWrapping.Wrap;
        Add(label);
    }
    public void Button(string caption,Action run)=>Add(ActionButton(caption,()=>session.Try(()=>
    {
        token.ThrowIfCancellationRequested();
        run();
    })));
    public void Text(string key,string label,string initial,Action<string> commit)
    {
        if (string.IsNullOrWhiteSpace(key) || key.Length>128 || !entries.Add(key))
            throw new InvalidDataException("A tool input needs a unique stable ID.");
        var field=id+"/"+key;
        var box=Entry(initial);
        drafts.Bind(field,label,initial,box);
        box.Hint(label+" · Enter to apply · Esc to reset");
        void Mark()=>box.BorderBrush=drafts.Pending(field) ? Warn : Rule;
        Mark();
        box.PropertyChanged+=(_,e)=>
        {
            if (e.Property==TextBox.TextProperty && !token.IsCancellationRequested)
            {
                drafts.Propose(field,label,initial,box);
                Mark();
            }
        };
        box.AddHandler(InputElement.KeyDownEvent,(_,e)=>
        {
            if (e.Key is not (Key.Enter or Key.Escape)) return;
            e.Handled=true;
            session.Try(()=>
            {
                token.ThrowIfCancellationRequested();
                if (e.Key==Key.Enter)
                {
                    var value=box.Text ?? "";
                    commit(value);
                    initial=value;
                }
                else box.Text=initial;
                drafts.Remove(field);
                Mark();
            });
        },RoutingStrategies.Tunnel);
        Add(Down("Auto,Auto",Ui.Label(label),box));
    }
    public void Component(Component component,Action<string,int> activated,double height)
    {
        if (!(height>0 && height<=32768)) throw new ArgumentOutOfRangeException(nameof(height));
        var portable=new ComponentPanel(component){Height=height};
        portable.Activate+=(target,action)=>session.Try(()=>
        {
            token.ThrowIfCancellationRequested();
            activated(target,action);
        });
        Add(portable);
    }
}
