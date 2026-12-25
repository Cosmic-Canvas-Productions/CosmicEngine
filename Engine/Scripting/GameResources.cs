namespace Cosmic;

// Exported data lives beside the game assets. A destination cannot become
// a scene, code, a host file or a level. The source project and installed
// player use the same path grammar, including on non-Windows build hosts.
internal sealed record ScreenActions(string Screen,int[] Actions);

internal sealed record GameResources(string[] Data,ScreenActions[] Screens)
{
    internal const string Descriptor="Game.data.json";
    internal static string Sky(ulong id)=>FormattableString.Invariant($"Skies/{id}.cibl");
    internal static string FramePass(ulong id)=>FormattableString.Invariant($"Passes/{id}.cfx");
    internal const int MaximumFiles=2048;
    internal const long MaximumBytes=8L<<30;
    private static readonly string[] Reserved=[
        BuiltGame.Scene,BuiltGame.Pack,BuiltGame.Index,BuiltGame.Registry,BuiltGame.Catalog,
        BuiltGame.Motion,BuiltGame.Bank,"Assets/Display.clut","Assets/"+LevelLibrary.Folder,
        "Assets/"+Descriptor
    ];

    internal static string[] Parts(string path)
    {
        if (string.IsNullOrEmpty(path) || path.Length>2048)
            throw new InvalidDataException("Game data needs a relative path within Assets");
        var pieces=path.Split('/');
        if (pieces.Length>64) throw new InvalidDataException("Game data path is too deep");
        foreach (var piece in pieces)
        {
            if (piece.Length is 0 or >255 || piece[^1] is ' ' or '.' ||
                piece.Any(c=>char.IsControl(c) || "<>:\"|?*\\".Contains(c)) || Device(piece))
                throw new InvalidDataException("Invalid game data path "+path);
        }
        return pieces;

        static bool Device(string part)
        {
            int dot=part.IndexOf('.');
            string stem=(dot<0 ? part : part[..dot]).TrimEnd(' ').ToUpperInvariant();
            return stem is "CON" or "NUL" or "PRN" or "AUX" or "CONIN$" or "CONOUT$" ||
                (stem.Length==4 && stem[..3] is "COM" or "LPT" && "0123456789¹²³".Contains(stem[3]));
        }
    }

    internal static void ValidateTargets(string[] targets)
    {
        if (targets==null || targets.Length>MaximumFiles)
            throw new InvalidDataException($"Use at most {MaximumFiles} game data files");
        var files=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var folders=new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase);
        foreach (string target in targets)
        {
            var parts=Parts(target);
            if (Reserved.Contains("Assets/"+parts[0],StringComparer.OrdinalIgnoreCase))
                throw new InvalidDataException("Reserved game path Assets/"+target);
            string current="";
            for (int i=0;i<parts.Length-1;++i)
            {
                current=current.Length==0 ? parts[i] : current+"/"+parts[i];
                if (files.Contains(current) || (folders.TryGetValue(current,out var prior) && prior!=current))
                    throw new InvalidDataException("Conflicting game data folder "+current);
                folders[current]=current;
            }
            if (folders.ContainsKey(target) || !files.Add(target))
                throw new InvalidDataException("Conflicting game data target "+target);
        }
    }

    internal static string Resolve(string assets,string relative,bool create=false)
    {
        static void Folder(string path)
        {
            if ((File.GetAttributes(path)&(FileAttributes.ReparsePoint|FileAttributes.Directory))!=FileAttributes.Directory)
                throw new InvalidDataException("Game data requires a regular directory. "+path);
        }
        var pieces=Parts(relative);
        Folder(assets);
        for (int i=0;i<pieces.Length-1;++i)
        {
            assets=Path.Combine(assets,pieces[i]);
            if (create) Directory.CreateDirectory(assets);
            Folder(assets);
        }
        return Path.Combine(assets,pieces[^1]);
    }

    internal void Include(string root,List<string> expected)
    {
        ValidateTargets(Data);
        if (Screens==null || Screens.Length>1024 || (Data.Length==0 && Screens.Length==0))
            throw new InvalidDataException("Invalid exported game resources");
        var names=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var requirement in Screens)
            if (requirement==null || string.IsNullOrWhiteSpace(requirement.Screen) ||
                requirement.Screen.Length>128 || requirement.Screen.Any(char.IsControl) ||
                !names.Add(requirement.Screen) || requirement.Actions is not {Length:>0 and <=GameActions.MaximumId} ||
                requirement.Actions.Any(id=>id is <1 or >GameActions.MaximumId) ||
                requirement.Actions.Distinct().Count()!=requirement.Actions.Length)
                throw new InvalidDataException("Invalid screen action requirements");
        foreach (string relative in Data)
        {
            Resolve(Path.Combine(root,"Assets"),relative);
            expected.Add("Assets/"+relative);
        }
    }

    internal void CheckActions(GameActions map)
    {
        foreach (var required in Screens)
            foreach (int action in required.Actions)
                if (!map.Buttons.Any(b=>b.Id==action))
                    throw new InvalidDataException($"Screen {required.Screen} requires game action {action}. "+
                        "Declare it in the game assembly or update and publish the screen.");
    }
}
