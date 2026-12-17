using Cosmic.Tools;
using Microsoft.Win32;
using System.Globalization;
using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace Cosmic.Studio;

// Take a snapshot only on request. The tick chart and render loop need
// neither a polling timer nor a formatter for this more detailed view.
internal partial class EngineTraceForm : UserControl
{
    private static readonly CultureInfo Inv=CultureInfo.InvariantCulture;
    private const string Shared="Shared with diagnostic clients. Refresh for new events. Recording adds timing and memory overhead.";
    private readonly SceneTools tools;
    private EngineTracePage? page;
    private bool saving;
    private sealed record Row(string Sequence,string Name,string Frame,string Tick,string Amount);

    internal EngineTracePage Displayed=>page ?? throw new InvalidOperationException("No trace available");
    internal TraceEvent? Selected=>Events.SelectedIndex<0 ? null : Displayed.Capture.Events[Events.SelectedIndex];

    internal EngineTraceForm(SceneTools tools)
    {
        this.tools=tools;
        InitializeComponent();
        Refresh.Click+=(_,_)=>ReadLatest();
        Latest.Click+=(_,_)=>ReadLatest();
        First.Click+=(_,_)=>Update(()=>tools.ReadTrace(limit:64));
        Previous.Click+=(_,_)=>Update(()=>tools.TraceWindow(Displayed.Version,Id(Displayed.Capture.Events[0].Sequence)));
        Next.Click+=(_,_)=>Update(()=>tools.ReadTrace(Displayed.Next,64));
        Toggle.Click+=(_,_)=>Change(!Displayed.Capture.Enabled,false);
        Clear.Click+=(_,_)=>Change(Displayed.Capture.Enabled,true);
        Save.Click+=async (_,_)=>await SaveFile();
        Events.SelectionChanged+=(_,_)=>
        {
            if (Selected is not { } sample) return;
            Counters.SelectedIndex=-1;
            Describe(sample);
        };
        Counters.SelectionChanged+=(_,_)=>
        {
            if (Counters.SelectedItem is not TraceCounter counter) return;
            Events.SelectedIndex=-1;
            Describe(counter);
        };
        ReadLatest();
    }

    private static ulong Id(string value)=>ulong.Parse(value,Inv);
    private static string Association(string value)=>value=="0" ? "—" : value;
    private static string Amount(TraceEvent e)
    {
        if (e.Unit=="bytes")
            return e.Value<1048576 ? e.Value.ToString("N0",Inv)+" B" : (e.Value/1048576.0).ToString("N2",Inv)+" MiB";
        ulong ns=e.Unit=="span" ? e.DurationNs : e.Value;
        return ns<1000 ? ns.ToString(Inv)+" ns" : ns<1000000 ? (ns/1000.0).ToString("N2",Inv)+" μs" :
            (ns/1000000.0).ToString("N3",Inv)+" ms";
    }

    private void Describe(TraceCounter counter)
    {
        Detail.Text=$"{counter.Kind}   ·   {counter.Count} samples   ·   {counter.Failures} failures";
        Context.Text=counter.Count=="0" ? "No measurement available for this session." :
            counter.Unit=="span" ? "CPU spans count completed attempts. Select an event to see its duration." :
            $"Last sample   {counter.Last.ToString("N0",Inv)} {counter.Unit}";
        Origin.Text="Counters span this scene session and survive a clear. Detailed GPU and memory values require recording.";
    }

    private void Describe(TraceEvent e)
    {
        string label=e.Label is null ? e.Kind : e.Kind+"  /  "+e.Label;
        string amount=e.Unit=="span" ? e.DurationNs.ToString(Inv)+" ns" : e.Value.ToString(Inv)+" "+e.Unit;
        Detail.Text=$"#{e.Sequence}   {label}   ·   {amount}"+(e.Failed ? "   ·   Failed" : "");
        Context.Text=$"Frame {Association(e.Frame)}    Tick {Association(e.Tick)}    World {Association(e.World)}    "+
                     $"Submission {Association(e.Submission)}    Thread {e.Thread}";
        string stamp=e.Unit=="span" ? "Start" : "Observed";
        Origin.Text=$"{stamp} {e.AtNs} ns   ·   Session {Displayed.Capture.Session}"+
            (e.Unit=="span" && e.Value!=0 ? $"   ·   Detail {e.Value}" : "");
    }

    private void ReadLatest()=>Update(()=>tools.TraceWindow());

    private void DescribeMemory(MemoryReport memory)
    {
        static string Size(ulong n) => n switch
        {
            <1024 => $"{n} B",
            <1048576 => $"{n/1024.0:N1} KiB",
            _ => $"{n/1048576.0:N1} MiB",
        };
        var cpu=memory.Runtime;
        var scratch=memory.Scratch;
        string gpu="GPU awaiting sample";
        string extra="";
        if (memory.Gpu is { } device)
        {
            gpu=$"GPU {Size(device.ActiveBytes)}";
            if (device.LimitBytes is ulong cap) gpu+=$" / {Size(cap)}";
            gpu+=$" ({device.AgeNs/1000000.0:N0} ms ago)";
            extra=$"\nGPU world {device.World} · submission {device.Submission} · {Size(device.ReservedBytes)} reserved"+
                  $" · {device.FrameLeases} display leases";
            if (device.DriverBudgetBytes is ulong budget && device.DriverLocalBytes is ulong local)
                extra+=$"\nDriver local usage {Size(local)} / {Size(budget)}";
        }
        MemoryInfo.Text=$"Tracked CPU {Size(cpu.Bytes)}   ·   Undo {Size(memory.HistoryBytes)} / {Size(memory.HistoryLimitBytes)}"+
            $"   ·   Assets {Size(memory.AssetPayloadBytes)}   ·   {gpu}";
        MemoryInfo.ToolTip=$"World {memory.World} · {memory.Objects:N0} objects · memory categories can overlap"+
            $"\nRuntime peak {Size(cpu.PeakBytes)} · {cpu.Blocks:N0} active blocks · {cpu.Failures:N0} failures"+
            $"\nCommand scratch {Size(scratch.ReservedBytes)} reserved · peak {Size(scratch.PeakBytes)} / {Size(scratch.LimitBytes)}"+
            $"\n{scratch.Requests:N0} requests · {scratch.Allocations:N0} upstream allocations · {scratch.Failures:N0} failures"+
            $"\nTrace ring {Size(memory.TraceBytes)}"+extra;
    }

    private void Change(bool enabled,bool clear)=>Update(()=>
    {
        tools.SetTrace(Displayed.Version,enabled,clear);
        return tools.TraceWindow();
    });

    private void Update(Func<EngineTracePage> read)
    {
        try
        {
            var next=read();
            var data=next.Capture;
            Events.SelectedIndex=-1;
            Counters.SelectedIndex=-1;
            page=next;
            DescribeMemory(next.Memory);
            Mode.Text=data.Enabled ? "Recording" : "Stopped";
            Toggle.Content=data.Enabled ? "Stop recording" : "Start recording";
            Toggle.IsEnabled=true;
            Clear.IsEnabled=data.Retained>0;
            Save.IsEnabled=!saving && !data.Enabled && data.Retained>0;
            Counters.ItemsSource=data.Counters;
            Events.ItemsSource=data.Events.Select(e=>new Row(e.Sequence,(e.Failed ? "Failed · " : "")+(e.Label ?? e.Kind),
                Association(e.Frame),Association(e.Tick),Amount(e))).ToArray();
            ulong lost=Id(data.Latest)-(ulong)data.Retained;
            string section=data.Events.Length==0 ? "No events" : $"Events {data.Events[0].Sequence}–{data.Next}";
            Range.Text=$"{section}   ·   {data.Retained:N0} of {data.Capacity:N0} retained   ·   {lost:N0} expired or cleared";
            First.IsEnabled=Previous.IsEnabled=data.Events.Length>0 && Id(data.Events[0].Sequence)>lost+1;
            Next.IsEnabled=next.More;
            Latest.IsEnabled=true;
            Empty.Visibility=data.Events.Length==0 ? Visibility.Visible : Visibility.Collapsed;
            Empty.Text=data.Enabled ? "Run or step the game, then refresh to see recorded work." :
                "Start recording to inspect CPU work, GPU passes and memory samples.";
            if (data.Events.Length>0)
            {
                Events.SelectedIndex=0;
                Events.ScrollIntoView(Events.SelectedItem);
            }
            else Counters.SelectedIndex=0;
            Status.Text=Shared;
            Status.Foreground=(Brush)FindResource("Soft");
        }
        catch (Exception error)
        {
            Toggle.IsEnabled=Clear.IsEnabled=Save.IsEnabled=Next.IsEnabled=Previous.IsEnabled=false;
            MemoryInfo.Text="";
            MemoryInfo.ToolTip=null;
            Mode.Text="Refresh required";
            Warn(error.Message);
        }
    }

    private void Warn(string message)
    {
        Status.Foreground=Brushes.SandyBrown;
        Status.Text=message;
    }

    internal Task SaveNew(string path)
    {
        string version=Displayed.Version;
        return Task.Run(()=>
        {
            var snapshot=tools.CopyStoppedTrace(version);
            using var stream=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
            JsonSerializer.Serialize(stream,snapshot,JsonSerializerOptions.Web);
        });
    }

    private async Task SaveFile()
    {
        var dialog=new SaveFileDialog { Filter="Cosmic engine trace (*.json)|*.json",DefaultExt=".json",
            AddExtension=true,FileName="Engine trace.json",OverwritePrompt=false,Title="Save a new engine trace" };
        if (dialog.ShowDialog(Window.GetWindow(this))!=true) return;
        saving=true;
        Save.IsEnabled=false;
        try
        {
            await SaveNew(dialog.FileName);
            Status.Text="Saved "+Path.GetFileName(dialog.FileName);
            Status.Foreground=(Brush)FindResource("Mint");
        }
        catch (Exception error) { Warn(error.Message); }
        finally
        {
            saving=false;
            Save.IsEnabled=Toggle.IsEnabled && page?.Capture is { Enabled:false,Retained:>0 };
        }
    }
}
