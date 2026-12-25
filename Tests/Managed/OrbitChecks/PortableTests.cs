using System.Diagnostics;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Cosmic.Studio;
using Cosmic.UI;
using Component=Cosmic.UI.Component;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int Portable(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new check directory.");
        Directory.CreateDirectory(output);
        var game=NewMeridian(repo,output);
        var source=Path.Combine(game,"Inventory.cui");
        File.Copy(Path.Combine(repo,"Templates","Inventory.cui"),source);
        var xml=File.ReadAllText(source);
        var document=new UiDocument(xml,source);
        ControlInput(repo,Path.Combine(output,"Controls"));
        byte[] binary=document.Component.Cook(source);
        File.WriteAllBytes(Path.Combine(output,"Inventory.bin"),binary);
        var cooked=Component.Load(binary);
        Require(binary.AsSpan().SequenceEqual(cooked.Cook("Reload")),"Cooked UI changed on round trip.");
        Require(document.Text().Contains("One declaration"),"Comments stripped.");
        Require(cooked.Style(cooked.Index("moon.name")).Text=="Moonstone","Override missing.");
        void Reject(string text)
        {
            try { new UiDocument(text).Component.ValidateGame("Inventory.cui"); }
            catch (InvalidDataException) { return; }
            throw new InvalidOperationException("Bad markup was accepted.");
        }
        Reject("<!DOCTYPE UI SYSTEM 'file:///untrusted'><UI version='1'/>");
        Reject(xml.Replace("version=\"1\"","version=\"2\""));
        Reject(xml.Replace("<Panel id=\"stone\"","<AssetPicker id=\"stone\""));
        Reject(xml.Replace("anchorX=\"1\"","anchorX=\"NaN\""));
        Reject(xml.Replace("target=\"name\"","target=\"unknown\""));
        Reject(xml.Replace("<Panel id=\"stone\"","<Invoke id=\"stone\""));
        File.Copy(typeof(Component).Assembly.Location,Path.Combine(game,"API","Cosmic.UI.dll"));
        string script=Path.Combine(game,"Scripts","Meridian.cs");
        var code=File.ReadAllText(script).ReplaceLineEndings("\n");
        code=code.Replace("class Jewel : Part\n{","class Jewel : Part, IGameUI\n{\n"+
            "    private readonly Cosmic.UI.GameSurface inventory=new(Cosmic.UI.Component.Load(Convert.FromBase64String(\""+
            Convert.ToBase64String(binary)+"\")));\n"+
            "    public void DrawUI(GameUI ui) { inventory.Resize(1280,720,22); inventory.Draw(ui); }\n");
        File.WriteAllText(script,code);
        string folder=Path.Combine(output,"Evidence");
        return Program.Launch(["--project",game,"--trust-project","--raster","--cache",
            Path.Combine(repo,"out","Phase3","Cache"),"--check",folder],w=>Compare(w,cooked,document.Component,folder));
    }

    private static async Task Compare(StudioWindow w,Component cooked,Component source,string folder)
    {
        var native=new GameSurface(cooked);
        var panel=new ComponentPanel(source,22);
        var trials=new List<object>();
        var desk=new Window { Width=1080,Height=550,Content=new Viewbox {Child=panel},
            WindowStartupLocation=WindowStartupLocation.CenterOwner,Title="Portable controls" };
        panel.Width=1280;
        panel.Height=720;
        desk.Show(w);
        await Flush();
        try
        {
            foreach (var (width,height,scale) in new[]{(1280,720,1d),(1680,720,1.5d),(640,360,1.25d),(1280,720,1d)})
            {
                panel.Width=width;
                panel.Height=height;
                desk.UpdateLayout();
                await Flush();
                native.Resize(width,height,22);
                Require(!native.Resize(width,height,22),"Resize invalidated unmodified data.");
                int hot=0;
                for (int i=0;i<source.Count;i++)
                {
                    var r=native[i];
                    var p=panel[i];
                    static bool Near(double a,double b)=>Math.Abs(a-b)<.02;
                    var bounds=panel.Children[i].Bounds;
                    Require(Near(r.Area.X,p.Area.X) && Near(r.Area.Y,p.Area.Y) &&
                        Near(r.Area.Width,p.Area.Width) && Near(r.Area.Height,p.Area.Height) &&
                        Near(bounds.X,p.Area.X) && Near(bounds.Y,p.Area.Y) && Near(bounds.Width,p.Area.Width) &&
                        Near(bounds.Height,p.Area.Height) && Near(r.Clip.X,p.Clip.X) && Near(r.Clip.Y,p.Clip.Y) &&
                        Near(r.Clip.Width,p.Clip.Width) && Near(r.Clip.Height,p.Clip.Height),
                        $"Layout {width} {source.Id(i)} · desktop {p} {bounds} · native {r}");
                    Require(native.Next(i)==panel.Next(i) && native.Next(i,true)==panel.Next(i,true),"Focus order.");
                }
                for (int y=0;y<height;y+=7)
                for (int x=0;x<width;x+=7)
                {
                    int hit=native.Hit(x,y);
                    Require(hit==panel.Hit(x,y),"Hit areas differ.");
                    if (hit>=0) ++hot;
                }
                Require(hot>0,"No active buttons.");
                int first=panel.Next();
                Require(panel.Children[first].Focus(NavigationMethod.Tab),"Cannot focus portable button.");
                KeyPress(panel.Children[first],Key.Tab);
                Require(panel.Children[native.Next(first)].IsFocused,"Routed Tab diverges from native focus.");
                int desktopPass=panel.LayoutPasses,gamePass=native.LayoutPasses;
                var title=source.Index("title");
                var newStyle=source.Style(title) with { Ink=0xf9d792ff,Text="Αποθήκη αστρονομικών οργάνων" };
                panel.Set("title",newStyle);
                native.Set(title,newStyle);
                desk.UpdateLayout();
                Require(panel.LayoutPasses==desktopPass && native.LayoutPasses==gamePass,"Paint invalidated placement.");
                StudioWindow.Capture(panel,Path.Combine(folder,$"Desktop{trials.Count}.png"),scale);
                trials.Add(new{width,height,scale,hot,buttons=new[]{native.Next(),native.Next(native.Next())},native.TargetQueries});
            }
        }
        finally { desk.Close(); }
        var stats=new double[120];
        for (int trial=-20;trial<120;trial++)
        {
            var start=Stopwatch.GetTimestamp();
            for (int k=0;k<256;k++) native.Resize(1280+k%2,720,22);
            if (trial>=0) stats[trial]=Stopwatch.GetElapsedTime(start).TotalMicroseconds/256;
        }
        Array.Sort(stats);
        var s=w.Session;
        w.Invoke("play");
        await Until(()=>s.State.Playing && w.Game.Presentations>3,"Game UI was not rendered.");
        w.Invoke("pause");
        await Until(()=>w.Game.Shown.Stamp==s.Project.State.Revision,"Paused game pending.");
        var revision=s.Project.State.Revision;
        var ui=s.Project.ReadUI(revision);
        Require(ui is {Buttons:2},"Two game actions expected.");
        var samples=new List<object>();
        var commands=new UiElement[ui!.Value.Commands];
        foreach (var (w0,h0) in new[]{(1280,720),(1680,720),(720,1280),(2560,1080),(640,360),(1680,720)})
        {
            float scale=Math.Min(w0/1280f,h0/720f);
            native.Resize(w0/scale,h0/scale,22);
            Require(s.Project.ReadUIElements(revision,w0,h0,0,commands)==commands.Length,"Partial frame.");
            var targets=commands.Select((command,i)=>(command,i)).Where(x=>x.command.Action!=0).ToArray();
            Require(targets.Length==2,"Button count.");
            int j=0;
            foreach (var id in new[]{"sun.equip","moon.equip"})
            {
                var rect=native[cooked.Index(id)].Visible;
                var (command,index)=targets[j++];
                var area=native[cooked.Index(id)].Area;
                Require(command.Element==id && command.Area==new UiRect(area.X,area.Y,area.Width,area.Height),
                    $"Misplaced {id} at {w0} · {command.Area}, expected {area} · visible {rect}");
                float x=(rect.X+6)*scale,y=(rect.Y+6)*scale;
                Require(s.Project.HitTestControl(revision,w0,h0,x,y) is {Action:1} control && control.Element==id,
                    "Runtime hit area differs or template identity was lost.");
                var page=s.Tools.GameInterface(s.Tools.Status().Revision,index,1,w0,h0,x,y);
                Require(page.Commands[0].X==rect.X && page.Hit!=null && page.Control?.Element==id &&
                        page.Commands[0].Element==id,"MCP geometry or element mismatch.");
                samples.Add(new{w0,h0,id,rect,page.Hit});
            }
            Require(s.Project.HitTestUI(revision,w0,h0,0,0)==0,"False positive outside the safe area.");
        }
        using (var file=File.Create(Path.Combine(folder,"Game.png"))) w.Game.SaveImage(file);
        w.Invoke("play");
        var result=new {cooked.Count,trials,samples,native.LayoutBytes,native.LayoutPasses,medianUs=stats[60],
            p99Us=stats[118],worstUs=stats[^1],ui};
        File.WriteAllText(Path.Combine(folder,"Portable.json"),JsonSerializer.Serialize(result,Json));
        Console.WriteLine(JsonSerializer.Serialize(result));
    }
}
