using System.Collections.Immutable;
using System.Text.Json;

namespace Cosmic.Studio;

// A launch file is parsed exactly once. Reloading gameplay reapplies the
// reviewed snapshot, never a later, unreviewed version on disk.
internal sealed class ControlOverrides
{
    internal string? FileName {get;private init;}
    private Func<GameActions,GameActions>? file {get;init;}
    private ImmutableDictionary<string,string[]> bindings {get;init;}=ImmutableDictionary<string,string[]>.Empty;
    private AnalogOptions? analog {get;init;}
    private int[]? order {get;init;}
    internal static ControlOverrides Open(string? path)
    {
        if (path==null) return new();
        path=Path.GetFullPath(path);
        return new(){FileName=path,file=GameActions.ReadBindings(path)};
    }
    internal ControlOverrides Bind(string action,string[]? controls)=>new()
    {
        FileName=FileName,file=file,analog=analog,order=order,
        bindings=controls==null ? bindings.Remove(action) : bindings.SetItem(action,controls.ToArray())
    };
    internal ControlOverrides Devices(AnalogOptions? sticks,int[]? players)=>new()
    {
        FileName=FileName,file=file,bindings=bindings,analog=sticks,order=players?.ToArray()
    };
    internal GameActions Resolve(GameActions declared)
    {
        var baseline=file?.Invoke(declared) ?? declared;
        return bindings.Count==0 && analog==null && order==null ? baseline : baseline.WithStudioBindings(bindings,analog,order);
    }

    internal static void SaveNew(GameActions actions,string path)
    {
        var data=JsonSerializer.SerializeToUtf8Bytes(new
        {
            cosmicBindings=2,
            controls=actions.Movement.Concat(actions.Buttons).ToDictionary(a=>a.Name,a=>a.Controls),
            deadZone=actions.Analog.DeadZone,injectLeftStick=actions.Analog.InjectLeftStick,gamepadOrder=actions.GamepadOrder
        });
        if (data.Length>1048576) throw new InvalidDataException("This input map exceeds the 1 MiB bindings file limit.");
        var file=Path.GetFullPath(path);
        string temporary=Path.Combine(Path.GetDirectoryName(file)!,"."+Guid.NewGuid().ToString("N")+".part");
        try
        {
            using (var stream=new FileStream(temporary,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                stream.Write(data);
                stream.Flush(true);
            }
            File.Move(temporary,file,false);
        }
        finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }
}

internal sealed partial class Session
{
    internal ControlOverrides LaunchControls {get;}
    internal ControlOverrides InputControls {get;private set;}
    internal void UpdateControls(GameActions expected,ControlOverrides next)
    {
        lock (Tools.Commands)
        {
            if (!Ready || Closed || Compiling || !Activation.IsCompleted)
                throw new InvalidOperationException("Wait for the gameplay build before editing controls.");
            Tools.SetControlOverrides(expected,next.Resolve);
            InputControls=next;
        }
        Refresh();
        Report("Input settings changed for this session. Use Save controls to keep a copy.");
    }
}
