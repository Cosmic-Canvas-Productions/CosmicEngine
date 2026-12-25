using System.Text.Json;

namespace Cosmic.Studio;

internal sealed record Command(string Id,string Group,string Title,Action Run,KeyGesture? Gesture=null,
    Func<bool>? Available=null,string Owner="Studio",string Scope="Global",string? Help=null)
{
    internal string Key=>Owner+"|"+Id;
    internal bool Enabled=>Available?.Invoke() ?? true;
    internal bool IsView=>Scope=="Scene";
    internal bool Protected=>Owner=="Studio" && Id is "play" or "step" or "pause" or "reset" or "return" or "extensions" or "show.packages";
    internal string Reason=>Enabled ? "" : Help ?? (Id switch
    {
        "undo" or "redo"=>"Stop Play and check the undo history.",
        "edit.pending"=>"No pending inspector fields or tool input.",
        "delete" or "duplicate" or "child"=>"Select an object in Edit mode.",
        "pause" or "step"=>"Start Play first.",
        "restore"=>"No previous recovery file is available.",
        "export" or "compile"=>"Open a trusted game and finish any active build.",
        _=>"Unavailable in this mode or selection."
    });
}
internal sealed record CommandLink(string Key,string? Panel=null,string? Section=null);
internal sealed record Pins(List<CommandLink> Left,List<CommandLink> Right,Dictionary<string,List<CommandLink>> Menus);
internal sealed record ShortcutsFile(int Version,string Name,Dictionary<string,string[]> Keys);
internal sealed record Keymap(int Version,string Active,Dictionary<string,Dictionary<string,string[]>> Profiles);
internal readonly record struct KeyChord(Key Key,KeyModifiers Modifiers);
internal sealed record CommandTarget(string Revision,ulong Generation,bool Playing,ulong[] Objects,string? Panel);
internal sealed record Invocation(Command Definition,CommandTarget Target);

internal sealed class CommandProfiles
{
    internal static readonly string[] Standard=["File","Edit","Assets","Create","Tools","Build","Window","Help"];
    private readonly StudioWindow host;
    private readonly Session s;
    private string ShortcutFile=>Path.Combine(s.Profile.Root,"Shortcuts.json");
    private string MenuFile=>Path.Combine(s.Profile.Workspace,"Commands.json");
    private readonly Dictionary<KeyChord,List<Command>> keys=[];
    private readonly Dictionary<string,Command> installed=new(StringComparer.Ordinal);
    private readonly Dictionary<string,KeyGesture[]> effective=[];
    private IndexedCommand[] search=[];
    private readonly List<string> recent=[];
    internal Keymap Bindings {get;private set;}
    internal Pins Items {get;private set;}
    internal int IndexGeneration {get;private set;}
    internal event Action? Changed;
    private static Keymap Initial()=>new(1,"Studio",new(){["Studio"]=new()});
    private static Pins Blank()=>new([],[],new());
    internal CommandProfiles(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        void Report(string issue)=>s.Report(issue,true);
        Bindings=StudioProfile.Recover(ShortcutFile,Initial,Validate,Report,out _);
        Items=StudioProfile.Recover(MenuFile,Blank,Validate,Report,out _);
    }

    private static void CheckKey(string? id)
    {
        if (id==null || id.Length>450 || id.Split('|') is not [var owner,var name] || !SavedLayout.ValidId(name) ||
            string.IsNullOrEmpty(owner) || !owner.All(c=>char.IsAsciiLetterOrDigit(c) || c is '/' or '.' or '-' or '_'))
            throw new InvalidDataException("Invalid command identity.");
    }
    private static void Validate(Pins items)
    {
        if (items.Menus is not {Count:<=24} || items.Left is not {Count:<=96} || items.Right is not {Count:<=96})
            throw new InvalidDataException("Too many toolbar items or menus.");
        foreach (var (name,entries) in items.Menus)
            if (Standard.Contains(SavedLayout.RequireName(name),StringComparer.OrdinalIgnoreCase) || entries is not {Count:<=128})
                throw new InvalidDataException("Use a personal menu name and no more than 128 commands.");
        foreach (var link in items.Left.Concat(items.Right).Concat(items.Menus.Values.SelectMany(list=>list)))
        {
            CheckKey(link?.Key);
            if (link!.Panel!=null && !SavedLayout.ValidId(link.Panel)) throw new InvalidDataException("Invalid panel identity.");
            if (link.Section!=null) SavedLayout.RequireName(link.Section);
        }
    }
    private static KeyGesture Parse(string key)
    {
        try
        {
            if (string.IsNullOrWhiteSpace(key) || key.Length>64) throw new FormatException();
            var value=KeyGesture.Parse(key);
            if (value.Key is Key.None or Key.LeftAlt or Key.RightAlt or Key.LeftCtrl or Key.RightCtrl or
                Key.LeftShift or Key.RightShift or Key.LWin or Key.RWin ||
                !Enum.IsDefined(value.Key) || value.Key==Key.Escape && value.KeyModifiers==KeyModifiers.Shift)
                throw new FormatException();
            return value;
        }
        catch (Exception e) {throw new InvalidDataException("Choose a key combination such as Ctrl+Alt+L. Shift+Esc releases Game input.",e);}
    }
    private static void Validate(Keymap data)
    {
        if (data.Version!=1 || data.Profiles is not {Count:>=1 and <=32} ||
            !data.Profiles.ContainsKey(SavedLayout.RequireName(data.Active))) throw new InvalidDataException("Invalid shortcut profile.");
        foreach (var (name,profile) in data.Profiles)
        {
            SavedLayout.RequireName(name);
            if (profile is not {Count:<=4096}) throw new InvalidDataException("Too many bindings.");
            foreach (var (key,values) in profile)
            {
                CheckKey(key);
                if (values is not {Length:<=6}) throw new InvalidDataException("Too many shortcuts.");
                foreach (var gesture in values) Parse(gesture);
            }
        }
    }
    internal Command? Resolve(string key)=>installed.GetValueOrDefault(key);
    internal KeyGesture[] Gestures(Command c)=>effective.GetValueOrDefault(c.Key) ?? [];
    private static KeyChord Chord(KeyGesture key)=>new(key.Key,key.KeyModifiers);
    private static bool Overlap(string a,string b)=>a==b || a=="Global" || b=="Global";
    internal static string Context(string? panel)=>panel?.Split('.')[0] switch
    {
        "scene"=>"Scene","game"=>"Game","hierarchy"=>"Hierarchy","project"=>"Project","inspector"=>"Inspector",
        _=>"Global"
    };
    internal void Reindex()
    {
        keys.Clear();
        effective.Clear();
        installed.Clear();
        var profile=Bindings.Profiles[Bindings.Active];
        foreach (var command in host.Commands.Values.OrderByDescending(c=>c.Protected).ThenBy(c=>c.Key,StringComparer.Ordinal))
        {
            installed.Add(command.Key,command);
            KeyGesture[] assigned=(!command.Protected && profile.TryGetValue(command.Key,out var personal))
                ? personal.Select(Parse).ToArray() : command.Gesture is { } gesture ? [gesture] : [];
            var accepted=new List<KeyGesture>();
            foreach (var hotkey in assigned)
            {
                var chord=Chord(hotkey);
                if (!keys.TryGetValue(chord,out var occupants)) keys[chord]=occupants=[];
                if (occupants.Any(c=>Overlap(c.Scope,command.Scope)))
                {
                    s.Report($"{hotkey} already belongs to {occupants[0].Title}. Rebind {command.Title} in Preferences.",true);
                    continue;
                }
                occupants.Add(command);
                accepted.Add(hotkey);
            }
            effective.Add(command.Key,accepted.ToArray());
        }
        search=installed.Values.Select(c=>new IndexedCommand(c)).ToArray();
        IndexGeneration++;
        Changed?.Invoke();
    }
    internal Command? Lookup(Key key,KeyModifiers modifiers,string scope)
    {
        if (keys.TryGetValue(new(key,modifiers),out var owners))
            foreach (var command in owners)
                if (command.Scope=="Global" || command.Scope==scope) return command;
        return null;
    }
    internal void Used(Command command)
    {
        recent.Remove(command.Key);
        recent.Insert(0,command.Key);
        if (recent.Count>16) recent.RemoveAt(recent.Count-1);
    }
    internal Command[] Search(string input,string? panel,int limit=80)
    {
        var query=input.Trim().ToUpperInvariant();
        var scope=Context(panel);
        return search.Select(item=>(item.Command,Score:item.Score(query)))
            .Where(item=>item.Score>=0)
            .Select(item=>(item.Command,Score:item.Score+(item.Command.Scope==scope && scope!="Global" ? 14 : 0)+
                (recent.IndexOf(item.Command.Key) is >=0 and var i ? 20-i : 0)))
            .OrderByDescending(item=>item.Score).ThenBy(item=>item.Command.Title,StringComparer.OrdinalIgnoreCase)
            .Take(limit).Select(item=>item.Command).ToArray();
    }
    private sealed class IndexedCommand(Command command)
    {
        private readonly string label=command.Title.ToUpperInvariant();
        private readonly string text=(command.Title+" "+command.Group+" "+command.Owner+" "+command.Id).ToUpperInvariant();
        internal Command Command=>command;
        internal int Score(string query)
        {
            if (query.Length==0) return 0;
            if (query.Length>256) return -1;
            if (label==query) return 150;
            if (label.StartsWith(query,StringComparison.Ordinal)) return 115;
            if (label.Contains(query,StringComparison.Ordinal)) return 90;
            int pos=0,score=0;
            foreach (var c in query)
            {
                if (c==' ') continue;
                int index=text.IndexOf(c,pos);
                if (index<0) return -1;
                if (index==0 || text[index-1] is ' ' or '.') score+=4;
                if (index==pos) score+=2;
                pos=index+1;
            }
            return Math.Min(75,score);
        }
    }

    private void Save(Keymap next)
    {
        Validate(next);
        var used=new Dictionary<KeyChord,List<Command>>();
        var profile=next.Profiles[next.Active];
        foreach (var c in installed.Values)
        {
            if (c.Protected && profile.ContainsKey(c.Key)) throw new InvalidDataException(c.Title+" uses a protected shortcut.");
            KeyGesture[] strokes=profile.TryGetValue(c.Key,out var assigned) ? assigned.Select(Parse).ToArray() :
                c.Gesture is { } key ? [key] : [];
            foreach (var stroke in strokes)
            {
                var chord=Chord(stroke);
                if (!used.TryGetValue(chord,out var existing)) used[chord]=existing=[];
                var conflict=existing.FirstOrDefault(e=>Overlap(e.Scope,c.Scope));
                if (conflict!=null) throw new InvalidOperationException($"{stroke} conflicts with {conflict.Title} and {c.Title}.");
                existing.Add(c);
            }
        }
        StudioProfile.Store(ShortcutFile,next);
        Bindings=next;
        Reindex();
    }
    internal void Assign(Command c,params string[]? shortcuts)
    {
        if (c.Protected) throw new InvalidOperationException("Protected action.");
        var copy=StudioProfile.Copy(Bindings);
        var profile=copy.Profiles[copy.Active];
        if (shortcuts==null) profile.Remove(c.Key);
        else profile[c.Key]=shortcuts;
        Save(copy);
    }
    internal void Reset()
    {
        var copy=StudioProfile.Copy(Bindings);
        copy.Profiles[copy.Active].Clear();
        Save(copy);
    }
    internal void Use(string name)
    {
        if (!Bindings.Profiles.ContainsKey(name)) throw new ArgumentException("Profile no longer available.");
        Save(Bindings with {Active=name});
    }
    internal void Duplicate(string name,Dictionary<string,string[]>? source=null)
    {
        SavedLayout.RequireName(name);
        var copy=StudioProfile.Copy(Bindings);
        if (!copy.Profiles.TryAdd(name,source ?? StudioProfile.Copy(copy.Profiles[copy.Active])))
            throw new InvalidOperationException("Choose another profile name.");
        Save(copy with {Active=name});
    }
    internal void Export(string file)
    {
        if (Path.Exists(file)) throw new IOException("Choose a new shortcut filename.");
        StudioProfile.Store(file,new ShortcutsFile(1,Bindings.Active,Bindings.Profiles[Bindings.Active]));
    }
    internal void Import(string path,string name)
    {
        if (StudioProfile.Read<ShortcutsFile>(path) is not {Version:1,Keys:not null} profile)
            throw new InvalidDataException("Unsupported shortcuts file.");
        Duplicate(name,profile.Keys);
    }

    internal void Customize(Action<Pins> alter)
    {
        var copy=StudioProfile.Copy(Items);
        alter(copy);
        Validate(copy);
        StudioProfile.Store(MenuFile,copy);
        Items=copy;
        Changed?.Invoke();
    }
    internal void Pin(Command command,string? target,bool right)
    {
        if (command.Protected) throw new InvalidOperationException("The host already provides a protected route.");
        if (!command.IsView) target=null;
        if (command.IsView && (Context(target)!="Scene" || host.Dock.Find(target!)==null))
            throw new InvalidOperationException("Select the target Scene tab first.");
        var link=new CommandLink(command.Key,target);
        Customize(items=>
        {
            var list=right ? items.Right : items.Left;
            if (!list.Contains(link)) list.Add(link);
        });
    }
}
