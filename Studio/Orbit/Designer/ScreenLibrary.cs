using Cosmic.Tools;
using Cosmic.UI;
using System.Buffers.Binary;
using System.Globalization;
using System.Text;
using System.Security.Cryptography;
using System.Text.Json;
using Component=Cosmic.UI.Component;

namespace Cosmic.Studio;

internal sealed record ScreenOutput(string Type,ulong Id,string Source,string Digest,int Bytes,string? Previous,string Input);

internal sealed class ScreenLibrary(Session s)
{
    internal GameWorkspace Game=>s.Game!=null && s.Extensions?.Safe!=true && !s.Options.Safe && s.Ready ? s.Game :
        throw new InvalidOperationException("Open a trusted project to work on UI files.");
    private static string Resource(string name)
    {
        using var stream=typeof(ScreenLibrary).Assembly.GetManifestResourceStream("Cosmic."+name) ??
            throw new InvalidOperationException("Missing UI template.");
        using var reader=new StreamReader(stream);
        return reader.ReadToEnd().ReplaceLineEndings("\n");
    }
    internal static string Starter(bool inventory)=>inventory ? Resource("Inventory") :
        "<UI version=\"1\">\n  <Panel id=\"screen\" />\n</UI>\n";
    internal ScreenFiles New(string name,string source)
    {
        var screen=Game.ReadScreen(name);
        if (screen.Layout.Text!=null || screen.Styles.Text!=null || screen.Theme.Text!=null)
            throw new IOException("That UI layout or a companion file already exists.");
        _=new UiDocument(source,screen.Layout.Relative);
        return Game.SaveScreen(screen,ScreenPart.Layout,source,s.Token,()=>{});
    }
    internal static int[] Validate(Component component,string path,GameActions actions)
    {
        var buttons=new SortedSet<int>();
        component.ValidateGame(path);
        for (int i=0;i<component.Count;i++)
        {
            if (component.Control(i)!=Kind.Button) continue;
            int id=component.Style(i).Action;
            if (!actions.Buttons.Any(b=>b.Id==id))
                throw new InvalidDataException($"{path} · {component.Id(i)} · Declare game action {id} and build the scripts first.");
            buttons.Add(id);
        }
        return buttons.ToArray();
    }
    internal ScreenOutput Review(ScreenFiles screen,CancellationToken cancel)
    {
        var game=Game;
        if (game.ReadScreen(screen.Name)!=screen || screen.Layout.Text==null)
            throw new IOException("Read the current layout and companion files again.");
        var doc=new UiDocument(screen.Layout.Text,screen.Layout.Relative,screen.Styles.Text,screen.Theme.Text);
        var actions=s.Project.Actions;
        var buttons=Validate(doc.Component,doc.Source,actions);
        var input=new StringBuilder("Buttons target their own controls. Only the frontmost screen handles shortcuts.");
        foreach (int button in buttons)
        {
            var actual=actions.Buttons.Single(b=>b.Id==button).Name;
            input.Append($"\n{button} · {actual}");
            foreach (var shortcut in Enumerable.Range(0,doc.Component.Count).Select(doc.Component.Style)
                         .Where(v=>v.Action==button && v.Shortcut.Length>0).Select(v=>v.Shortcut).Distinct())
                input.Append(shortcut==actual ? " · shortcut enabled" : $" · {shortcut} shortcut disabled (name conflict)");
        }
        var data=doc.Component.Cook(doc.Source);
        var hash=SHA256.HashData(Encoding.UTF8.GetBytes($"{game.Id:N}/{screen.Type}"));
        ulong id=BinaryPrimitives.ReadUInt64LittleEndian(hash)|1UL<<63;
        var body=Resource("Screen").Replace("__Path__","Assets/UI/"+screen.Name+".cui").Replace("__Script__",id.ToString(CultureInfo.InvariantCulture))
            .Replace("__Type__",screen.Type).Replace("__Data__",Convert.ToBase64String(data));
        string code=screen.Seal(body);
        if (Encoding.UTF8.GetByteCount(code)>GameWorkspace.MaximumCodeBytes)
            throw new InvalidDataException("This screen exceeds 1 MiB of generated code. Split into smaller components.");
        var index=game.Capture(cancel);
        string? previous=null;
        if (index.Files.Any(f=>f.Path==screen.Script))
        {
            var script=game.ReadScript(screen.Script,cancel);
            ScreenFiles.Check(screen.Script,script.Text);
            previous=script.Digest;
        }
        return new(screen.Type,id,code,ScreenFiles.Digest(code),data.Length,previous,input.ToString());
    }
    internal ScriptSave Publish(ScreenFiles screen,ScreenOutput reviewed,string revision,CancellationToken cancel,Action? recheck=null)
    {
        var game=Game;
        void Check()
        {
            s.Tools.RequireEditing(revision);
            cancel.ThrowIfCancellationRequested();
            if (game.ReadScreen(screen.Name)!=screen) throw new IOException("Screen changed during publication.");
            recheck?.Invoke();
        }
        if (s.Compiling || Review(screen,cancel)!=reviewed)
            throw new InvalidOperationException("Wait for compilation or review changes before publishing.");
        Check();
        game.EnsureScreenApi(typeof(Component).Assembly.Location,cancel,Check);
        return game.Generate(screen.Type,reviewed.Previous,reviewed.Source,cancel,Check);
    }
    internal void Attach(ScreenFiles files,ulong actor,string revision)
    {
        var game=Game;
        var published=Review(files,s.Token);
        if (published.Previous==null || game.AcceptedSources!=game.Capture(s.Token).Digest ||
            game.ReadScript(files.Script,s.Token).Text.ReplaceLineEndings("\n")!=published.Source ||
            !s.Project.ScriptTypes.Any(t=>t.Id==published.Id))
            throw new InvalidOperationException("Publish and build this revision before attaching.");
        lock (s.Tools.Commands)
        {
            s.Tools.RequireEditing(revision);
            var prior=s.Project.Find(actor).Scripts;
            if (prior.Contains(published.Id)) return;
            s.Tools.Scripts(revision,actor.ToString(),prior.Append(published.Id).Select(x=>x.ToString()).ToArray());
        }
    }
    internal ScriptSave AddAction(int id,string name,string[] inputs,string revision)
    {
        var game=Game;
        GameWorkspace.CheckName(name);
        if (id is <1 or >GameActions.MaximumId || name.Length>48 || s.Project.Actions.Buttons.Any(b=>b.Id==id ||
            b.Name.Equals(name,StringComparison.OrdinalIgnoreCase))) throw new ArgumentException($"Choose a free ID (1–{GameActions.MaximumId}) and a unique name.");
        if (inputs.Length>GameActions.PhysicalControls.Count || inputs.Distinct().Count()!=inputs.Length ||
            inputs.Any(value=>!GameActions.PhysicalControls.Contains(value)))
            throw new ArgumentException("Expected distinct, supported input controls.");
        string code="using Cosmic;\n\n[assembly: GameAction("+id+", "+JsonSerializer.Serialize(name)+
            string.Concat(inputs.Select(value=>", "+JsonSerializer.Serialize(value)))+")]\n";
        string index=game.Capture(s.Token).Digest;
        return game.Generate("Input_"+name,null,code,s.Token,()=>
        {
            s.Tools.RequireEditing(revision);
            if (game.Capture(s.Token).Digest!=index) throw new IOException("Game scripts changed.");
        });
    }
}
