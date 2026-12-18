using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    [LibraryImport("user32.dll",EntryPoint="PostMessageW",SetLastError=true)]
    private static partial int PostLocalPointer(nint hwnd,uint message,nuint keys,nint local);

    [LibraryImport("user32.dll",EntryPoint="GetDoubleClickTime")]
    private static partial uint ClickInterval();

    // Drive only this process's window, on the private test desktop. Never
    // switch desktops, move the system cursor or send global input.
    private static async Task ReferenceGesture(StudioWindow host)
    {
        Require(Environment.GetEnvironmentVariable("COSMIC_CHECK_DESKTOP")=="separate","Use the private desktop.");
        var state=host.Session;
        state.Select(13);
        host.ProjectPane.Browse(Shelf.Materials);
        host.ProjectPane.Search.Text="#9";
        await Flush();
        await Until(()=>host.ProjectPane.Matches.Count==1 && host.ProjectPane.Pictures.PendingTiles==0,"Material did not load.");
        var handle=host.TryGetPlatformHandle()?.Handle ?? throw new Exception("Missing window.");
        var folder=state.Options.Check!;
        void Log(string text)=>File.AppendAllText(Path.Combine(folder,"Gesture.log"),text+Environment.NewLine);
        PixelPoint Client(Control c)
        {
            var root=TopLevel.GetTopLevel(c)!;
            var p=c.TranslatePoint(new Point(c.Bounds.Width*.5,c.Bounds.Height*.5),root)!.Value;
            Require(root.InputHitTest(p) is Visual v && (v==c || c.IsVisualAncestorOf(v)),"Drag location is obscured.");
            return PixelPoint.FromPoint(p,root.RenderScaling);
        }
        void Send(uint msg,int keys,PixelPoint p)
        {
            Require(PostLocalPointer(handle,msg,(nuint)keys,(nint)((p.X&65535)|(p.Y<<16)))!=0,"PostMessage failed.");
        }
        var old=state.Project.Find(13).Mesh!.Materials.ToArray();
        var expected=old.ToArray();
        expected[0]=9;
        Require(old[0]!=9,"Bad material trial.");
        state.Feedback+=(message,error)=>Log(message);
        var gap=checked((int)ClickInterval()+75);
        Border Gold()=>host.ProjectPane.Root.GetVisualDescendants().OfType<Border>().Single(x=>x.Tag is BrowserItem {Shelf:Shelf.Materials,Asset.Id:9});
        async Task DoubleClick()
        {
            await Task.Delay(gap);
            var tile=Gold();
            tile.BringIntoView();
            await Flush();
            var a=Client(tile);
            var revision=state.Project.State.Revision;
            Send(0x0200,0,a);
            for (int click=0;click<2;click++)
            {
                Send(0x0201,1,a);
                await Task.Delay(45);
                Require(state.Project.State.Revision==revision,"Asset activated on press or on a single click.");
                Send(0x0202,0,a);
                await Flush();
            }
            Require(state.Project.Find(13).Mesh!.Materials.SequenceEqual(expected),"Two clicks did not assign Gold.");
            host.Invoke("undo");
            Require(state.Project.Find(13).Mesh!.Materials.SequenceEqual(old),"Double-click undo failed.");
            Log("Two completed clicks, one assignment, one Undo.");
        }
        async Task Drag(RefKind kind)
        {
            var target=host.Inspector.Root.GetVisualDescendants().OfType<Border>().First(x=>x.Tag is Slot slot && slot.Kind==kind && slot.Index==0);
            var tile=Gold();
            target.BringIntoView();
            tile.BringIntoView();
            await Flush();
            int over=0,drop=0;
            DragDropEffects accepted=DragDropEffects.None;
            target.AddHandler(DragDrop.DragOverEvent,(_,e)=>{over++;accepted=e.DragEffects;},RoutingStrategies.Bubble,true);
            target.AddHandler(DragDrop.DropEvent,(_,e)=>{drop++;accepted=e.DragEffects;},RoutingStrategies.Bubble,true);
            var a=Client(tile);
            _=Client(target);
            var b=target.PointToScreen(new Point(target.Bounds.Width*.5,target.Bounds.Height*.5));
            var revision=state.Project.State.Revision;
            Send(0x0200,0,a);
            await Task.Delay(30);
            Send(0x0201,1,a);
            await Task.Delay(30);
            // The initial pointer messages are window-local. Once the OLE
            // loop has capture its drag window expects screen coordinates.
            var release=Task.Run(async ()=>
            {
                await Task.Delay(75);
                Send(0x0200,1,b);
                await Task.Delay(120);
                Send(0x0202,0,b);
            });
            Send(0x0200,1,new PixelPoint(a.X+26,a.Y-5));
            await release;
            await Flush();
            Log($"{kind} over {over} drop {drop} effect {accepted} materials {string.Join(",",state.Project.Find(13).Mesh!.Materials)}");
            if (kind==RefKind.Mesh)
            {
                Require(over>0 && accepted==DragDropEffects.None && state.Project.State.Revision==revision,"Incompatible native drag modified the scene or missed its target.");
                return;
            }
            Require(over>0 && drop==1 && accepted==DragDropEffects.Link && state.Project.Find(13).Mesh!.Materials.SequenceEqual(expected),"Native drag did not assign Gold.");
            host.Invoke("undo");
            Require(state.Project.Find(13).Mesh!.Materials.SequenceEqual(old),"Native drag undo failed.");
        }
        foreach(var display in host.Screens.All)
        {
            var area=display.WorkingArea;
            host.Position=new PixelPoint(area.X+32,area.Y+36);
            await Until(()=>host.Screens.ScreenFromWindow(host)==display && Math.Abs(host.RenderScaling-display.Scaling)<.01,"Monitor transfer failed.",5);
            await Task.Delay(gap);
            Log($"{display.DisplayName}, scale {host.RenderScaling}");
            await Drag(RefKind.Mesh);
            await Drag(RefKind.Mesh);
            await Drag(RefKind.Material);
            await DoubleClick();
        }
        if (host.Screens.All.Count>1)
        {
            var other=host.Screens.All.First(x=>x!=host.Screens.ScreenFromWindow(host));
            var area=other.WorkingArea;
            host.Dock.Float("inspector");
            var floating=host.Dock.Windows.Single();
            floating.Position=new PixelPoint(area.X+75,area.Y+65);
            floating.Width=412;
            floating.Height=Math.Min(910,area.Height/other.Scaling-140);
            await Until(()=>host.Screens.ScreenFromWindow(floating)==other && Math.Abs(floating.RenderScaling-other.Scaling)<.01,"Inspector transfer failed.",5);
            await Task.Delay(gap);
            Log($"Floating Inspector, {host.RenderScaling} to {floating.RenderScaling}.");
            await Drag(RefKind.Material);
            host.Dock.Dock("inspector","scene","right");
            Require(!host.Dock.Windows.Any() && TopLevel.GetTopLevel(host.Inspector.Root)==host,"Inspector redock failed.");
            Log("Reattached.");
        }
    }
}
