using Cosmic;
using System.Diagnostics;
using System.Globalization;
using static Checks.Program;

namespace Checks;

[Script(8140)]
public sealed class GameBoard : Behaviour,ISaveState,IGameUI
{
    private uint coins;
    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)=>writer.Write(coins);
    public void ReadState(ref StateReader reader,uint version,ulong tick)=>coins=reader.ReadUInt32();

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Buttons.Pressed(1)) ++coins;
        if (item.Buttons.Pressed(64)) coins+=10;
    }

    public void DrawUI(GameUI ui)
    {
        Span<char> label=stackalloc char[32];
        Check(coins.TryFormat(label,out int end,provider:CultureInfo.InvariantCulture),"Number capacity");
        var white=UiColor.White;
        var dark=UiColor.Rgb(0x102033,232);
        ui.Panel(new(20,20,280,72),dark,12,2,white.WithAlpha(80),UiColor.Black);
        ui.Arc(new(24,22,68,68),(ui.GameTick%49)/48f,6,white);
        ui.Label(new(96,20,200,72),label[..end],32,white,UiFont.Mono,UiAlign.Right);
        label.Fill('X');
        ui.Label(new(-12,10,320,44,UiAnchor.TopRight),"Ήλιος 🌤\tسلام\n東京",18,white,UiFont.Bold,
                 UiAlign.Right,true,true);
        ui.Button(new(0,0,320,100,UiAnchor.Center),1,"Jump",20,white,dark);
        ui.PushClip(new(0,0,160,50,UiAnchor.Center));
        ui.PushClip(new(0,0,80,100,UiAnchor.Center));
        ui.Button(new(0,0,320,100,UiAnchor.Center),64,"Use",20,white,dark);
        ui.PopClip();
        ui.PopClip();
        ui.Button(new(-30,-20,130,50,UiAnchor.BottomRight),1,"Again",20,white,dark);
    }
}

[Script(8141)]
public sealed class UiLimits : Behaviour,IGameUI
{
    internal static int Mode;
    private static readonly string Long=new('x',GameUI.LabelLimit+1);
    public void DrawUI(GameUI ui)
    {
        var box=new UiRect(0,0,62,70);
        var ink=UiColor.White;
        if (ui.GameTick==0 && Mode!=1) return;
        switch (Mode)
        {
            case 1: ui.PushClip(box); break;
            case 2: ui.PopClip(); break;
            case 3: for (int i=0;i<17;++i) ui.PushClip(box); break;
            case 4: ui.Arc(box,float.NaN,2,ink); break;
            case 5: ui.Arc(box,1.01f,2,ink); break;
            case 6: ui.Arc(box,.5f,0,ink); break;
            case 7: ui.Panel(box with { X=float.NegativeInfinity },ink); break;
            case 8: ui.Panel(box with { Anchor=(UiAnchor)9 },ink); break;
            case 9: ui.Label(box,"\ud801",18,ink); break;
            case 10: ui.Label(box,"\udfff",18,ink); break;
            case 11: ui.Label(box,"a\u0085",18,ink); break;
            case 12: ui.Label(box,"abc",20,ink,(UiFont)4); break;
            case 13: ui.Label(box,"abc",0,ink); break;
            case 14: ui.Label(box,Long,12,ink); break;
            case 15: for (int i=0;i<9;++i) ui.Label(box,Long.AsSpan(1),12,ink); break;
            case 16: for (int i=0;i<=GameUI.CommandLimit;++i) ui.Panel(box,ink); break;
            case 17: ui.Button(box,2,"Missing",20,ink,ink); break;
            case 18: ui.Button(box,65,"Move",20,ink,ink); break;
            case 19: ui.Button(box,1," \n\t",20,ink,ink); break;
            case 20: ui.Button(box,1,"Jump",20,default,ink); break;
            case 21: ui.Panel(box,ink,-1); break;
            case 22: ui.Label(box,"abc",12,ink,align:(UiAlign)3); break;
            case 23: ui.Panel(box with { Width=-1 },ink); break;
            case 24:
                ui.Panel(box,ink);
                throw new InvalidOperationException("Interrupted drawing");
            case 25:
                for (int i=0;i<GameUI.ClipLimit;++i) ui.PushClip(box);
                for (int i=0;i<GameUI.ClipLimit;++i) ui.PopClip();
                for (int i=0;i<8;++i) ui.Label(box,Long.AsSpan(1),12,ink);
                for (int i=40;i<GameUI.CommandLimit-1;++i) ui.Panel(box,ink);
                try { ui.Button(box,1,"Jump",12,ink,ink); throw new Exception("Button overrun"); }
                catch (InvalidOperationException) { }
                ui.Arc(box,1,1,ink);
                break;
            case 26:
                var data=new byte[4096];
                ui.Panel(box,ink);
                GC.KeepAlive(data);
                break;
            case 27: ui.Counter(box,"1e2",18,ink); break;
            case 28: ui.Counter(box,"",18,ink); break;
            case 29: ui.Counter(box,new string('0',65),18,ink); break;
            case 30:
            case 31:
                Span<char> sequence=stackalloc char[64];
                sequence.Fill('1');
                for (int i=0;i<32;++i) ui.Counter(box,sequence,20,ink);
                if (Mode==30) ui.Panel(box,ink);
                break;
            case 32:
                ui.Counter(box,long.MinValue,20,ink);
                ui.Counter(box,"0 1-+.,:/%°",20,ink,UiAlign.Center);
                ui.Counter(box,(long)ui.GameTick,18,ink);
                break;
        }
    }
}

[Script(8142)]
public sealed class UiTravel : Behaviour,IGameUI
{
    private uint level;
    public override void OnStart(ScriptContext item)
    {
        level=item.Levels.Current;
        if (level==2) item.Local.M41=float.NaN;
    }
    public override void FixedUpdate(ScriptContext item)
    {
        switch (item.GameTick)
        {
            case 3: Check(item.Levels.TryEnter(2),"Invalid arrival request"); break;
            case 5: Check(item.Levels.TryPrepare(1),"Overlay prefetch"); break;
            case 8: Check(item.Levels.TryEnter(1),"Overlay switch"); break;
            case 13: Check(item.Levels.TryEnter(0),"Overlay home"); break;
            case 16: Check(item.Levels.TryEnter(3),"Overlay shutdown"); break;
        }
    }
    public void DrawUI(GameUI ui)
    {
        ui.Label(new(0,0,130,42),level switch { 0=>"Home",1=>"Arrival",_=>"Damaged" },22,UiColor.White);
    }
}

[Script(8143,PoolSize=128)]
public sealed class UiDormant : Behaviour,IGameUI
{
    public void DrawUI(GameUI ui)=>throw new Exception("An inactive object drew a button");
}

internal static class UserInterfaceChecks
{
    private static readonly Guid Game=Guid.Parse("2d11b993-c91d-4659-9e4c-c474ea29614f");
    private static Project Open(string sceneFile,uint workers=1)=>new(Game,sceneFile,typeof(GameBoard).Assembly,true,workers);
    private static void Reject(Action operation)
    {
        try { operation(); }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException) { return; }
        throw new Exception("Expected a UI failure");
    }

    internal static void Run(string output)
    {
        var dir=Directory.CreateDirectory(Path.Combine(output,"GameUI-"+Guid.NewGuid().ToString("N"))).FullName;
        var empty=Path.Combine(dir,"Empty.json");
        var file=Path.Combine(dir,"Board.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        using var main=Open(empty);
        Reject(()=>main.ReadUI(main.State.Revision));
        main.Play(main.State.Revision);
        Check(main.ReadUI(main.State.Revision)==null,"Unattached script registered a UI");
        main.Stop(main.State.Revision);
        main.CreateBatch(main.State.Revision,[new("Board",Scripts:[8140])]);
        main.SaveNew(main.State.Revision,file);
        main.ReloadScripts(main.State.Revision,typeof(GameBoard).Assembly);
        main.Play(main.State.Revision);
        var stamp=main.State.Revision;
        Inspect(main,stamp);
        Continue(main,file);
        Reject(()=>main.ReadUI(stamp));
        main.Stop(main.State.Revision);
        Reject(()=>main.ReadUI(main.State.Revision));
        main.SetScripts(main.State.Revision,1,[]);
        main.Undo(main.State.Revision);
        Timed(main);
        Failures(main);
        Travel(empty,dir);
    }

    private static void Inspect(Project game,Revision stamp)
    {
        Check(game.ReadUI(stamp) is { Commands:14,Buttons:3,Tick:0 },"Incorrect UI startup");
        var page=new UiElement[15];
        Check(game.ReadUIElements(stamp,0,page.AsSpan(0,4))==4 &&
              game.ReadUIElements(stamp,4,page.AsSpan(4))==10 && game.ReadUIElements(stamp,14,page)==0,
              "UI paging");
        Check(page[0] is { ObjectId:1,ScriptId:8140,Top.Rgba:0x102033e8,Edge.Rgba:0xffffff50,
              Bottom.Rgba:255,Radius:12,Stroke:2 } &&
              page[2] is { Text:"0",Font:UiFont.Mono,Align:UiAlign.Right } &&
              page[3] is { Text:"Ήλιος 🌤\tسلام\n東京",Font:UiFont.Bold,Area.Anchor:UiAnchor.TopRight,
                           Align:UiAlign.Right,Wrap:true,RightToLeft:true } &&
              page[9] is { Action:64,Text:"Use" },"Corrupt UI command");
        Reject(()=>game.ReadUIElements(stamp,15,page));
        Reject(()=>game.ReadUIElements(stamp,-1,page));
        Reject(()=>game.HitTestUI(stamp,0,720,1,2));
        Reject(()=>game.HitTestUI(stamp,1280,720,float.NaN,2));
        foreach (var (w,h) in new[]{ (1280,720),(3440,1440),(640,480),(800,1280),(3840,2160),(517,291) })
        {
            float scale=Math.Min(w/1280f,h/720f);
            int Hit(float x,float y)=>game.HitTestUI(stamp,w,h,w*.5f+x*scale,h*.5f+y*scale);
            Check(Hit(0,0)==64 && Hit(-39,24)==64 && Hit(-41,24)==1 && Hit(39,26)==1 &&
                  Hit(-159,48)==1 && Hit(161,0)==0 && Hit(0,51)==0,"Nested clip or overlapping controls");
            Check(game.HitTestUI(stamp,w,h,w-31*scale,h-21*scale)==1 &&
                  game.HitTestUI(stamp,w,h,w-29*scale,h-21*scale)==0 &&
                  game.HitTestUI(stamp,w,h,w,h)==0,"Corner anchoring and outside input");
        }
        Check(game.HitTestUI(stamp,1280,720,600,335)==64 &&
              game.HitTestUI(stamp,1280,720,680,360)==1,"Incorrect half-open edge");
    }

    private static void Continue(Project game,string file)
    {
        const int steps=48;
        var snapshots=new SaveSnapshot[steps+1];
        var frames=new UiSummary[steps+1];
        var row=new UiElement[1];
        int coins=0,pairs=0;
        static ButtonInput Input(int i)=>new(0,i%5==1 ? 1UL<<63 : i%2==0 ? 1UL : 0);
        for (int i=0;i<=steps;++i)
        {
            if (i!=0)
            {
                game.Advance(game.State.Revision,1,default,Input(i));
                coins+=i%5==1 ? 10 : i%2==0 ? 1 : 0;
            }
            var stamp=game.State.Revision;
            frames[i]=game.ReadUI(stamp)!.Value;
            Check(frames[i].Tick==(ulong)i && game.ReadUIElements(stamp,2,row)==1 &&
                  row[0].Text==coins.ToString(CultureInfo.InvariantCulture),"Stale board");
            snapshots[i]=game.CaptureState(stamp);
        }
        Check(game.ScriptAllocatedBytes==0,"Drawing allocated in a fixed update");
        using var other=Open(file,4);
        for (int i=0;i<=steps;++i)
        {
            other.Play(other.State.Revision,snapshots[i]);
            for (int t=i;t<=steps;++t)
            {
                if (t!=i) other.Advance(other.State.Revision,1,default,Input(t));
                Check(other.ReadUI(other.State.Revision)==frames[t],"UI changed on resume");
                ++pairs;
            }
            other.Stop(other.State.Revision);
        }
        Console.WriteLine($"UI passed 6 display sizes, {steps+1} restarts, {pairs} frames, {coins} coins, hash {frames[^1].Hash:x16}");
    }

    private static void Timed(Project game)
    {
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,4096);
        long started=Stopwatch.GetTimestamp();
        long bytes=GC.GetAllocatedBytesForCurrentThread();
        var stamp=game.State.Revision;
        for (int i=0;i<16384;++i)
        {
            game.Advance(stamp,1);
            stamp=game.State.Revision;
            if (game.ReadUI(stamp)?.Tick!=stamp.Tick || game.HitTestUI(stamp,1280,720,640,360)!=64)
                throw new Exception("UI drift");
        }
        bytes=GC.GetAllocatedBytesForCurrentThread()-bytes;
        var elapsed=Stopwatch.GetElapsedTime(started);
        Console.WriteLine($"16384 committed UI steps, hashes and pointer tests took {elapsed.TotalMilliseconds:F3} ms, {bytes} managed bytes");
        Check(bytes==0 && game.ScriptAllocatedBytes==0,"UI steps allocated");
        game.Stop(game.State.Revision);
    }

    private static void Failures(Project game)
    {
        game.SetScripts(game.State.Revision,1,[8141]);
        var logs=new DiagnosticEntry[Project.MaxDiagnosticPage];
        for (int i=1;i<=30;++i)
        {
            if (i is 25 or 26) continue;
            UiLimits.Mode=i;
            var mark=game.ReadDiagnostics(0,[]).Latest;
            if (i==1) Reject(()=>game.Play(game.State.Revision));
            else
            {
                game.Play(game.State.Revision);
                Reject(()=>game.Advance(game.State.Revision,1));
            }
            var entries=game.ReadDiagnostics(mark,logs);
            Check(!game.State.Playing && logs.AsSpan(0,(int)entries.Count).ToArray().Any(item=>
                item.Failed && item.Phase==LogPhase.GameUI && item.ObjectId==1 && item.Script==8141),
                $"UI error lost its origin at case {i}");
        }
        UiLimits.Mode=25;
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,1);
        Check(game.ReadUI(game.State.Revision) is { Commands:GameUI.CommandLimit,TextUnits:GameUI.TextLimit,Buttons:0 },
              "Exact capacity, partial button or recovery failure");
        game.Stop(game.State.Revision);
        UiLimits.Mode=31;
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,1);
        Check(game.ReadUI(game.State.Revision) is { Commands:32,TextUnits:2048 },"Exact counter capacity");
        game.Stop(game.State.Revision);
        UiLimits.Mode=32;
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,2048);
        var values=new UiElement[3];
        Check(game.ReadUIElements(game.State.Revision,0,values)==3 &&
              values[0] is { Shape:UiShape.Counter,Text:"-9223372036854775808",Font:UiFont.Mono,Align:UiAlign.Right } &&
              values[1] is { Text:"0 1-+.,:/%°",Align:UiAlign.Center } && values[2].Text=="2048",
              "Integer counter, symbols or committed clock");
        Check(game.ScriptAllocatedBytes==0,"Integer counter allocated during a tick");
        game.Stop(game.State.Revision);
        UiLimits.Mode=26;
        game.SetProfile(game.State.Revision,game.ReadProfile(0,[]).Version,ProfileMode.Scripts,true);
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,4);
        var profile=new TickSample[8];
        var window=game.ReadRecentProfile(profile);
        Check(window.Count==4 && profile[3].Callbacks is
              { HeapPhase:LogPhase.GameUI,HeapScript:8141,HeapObject:1,HeapBytes:>=4096 },
              "UI allocation lost its profile entry");
        game.Stop(game.State.Revision);
        game.SetProfile(game.State.Revision,game.ReadProfile(0,[]).Version,ProfileMode.Off,true);
        game.SetScripts(game.State.Revision,1,[8140]);
        game.CreateBatch(game.State.Revision,[new("Inactive",Scripts:[8143])]);
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,16);
        Check(game.ReadUI(game.State.Revision) is { Commands:14,Tick:16 },"Dormant scripts changed UI");
        game.Stop(game.State.Revision);
        Console.WriteLine("UI passed 28 invalid inputs, 2048 counter updates, full capacity, allocation diagnostics and 128 dormant slots");
    }

    private static void Travel(string empty,string dir)
    {
        string root=Directory.CreateDirectory(Path.Combine(dir,"Travel")).FullName;
        string folder=Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName;
        string home=Path.Combine(root,"Game.scene.json");
        using (var edit=Open(empty))
        {
            edit.CreateBatch(edit.State.Revision,[new("Camera",Camera:new(1.05f),Scripts:[8142]),
                new("Board",Scripts:[8140])]);
            edit.SaveNew(edit.State.Revision,home);
            edit.SetScripts(edit.State.Revision,2,[]);
            edit.SaveNew(edit.State.Revision,Path.Combine(folder,"1.scene.json"));
            edit.SaveNew(edit.State.Revision,Path.Combine(folder,"2.scene.json"));
            edit.SetScripts(edit.State.Revision,1,[]);
            edit.SaveNew(edit.State.Revision,Path.Combine(folder,"3.scene.json"));
        }
        File.WriteAllText(Path.Combine(root,"Game.levels.json"),"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"Arrival"},{"id":2,"name":"Damaged"},{"id":3,"name":"Still"}]}
            """);
        using var game=Open(home,4);
        game.Play(game.State.Revision);
        var rows=new UiElement[15];
        for (int i=0;i<20;++i)
        {
            if (i!=0) game.Advance(game.State.Revision,1);
            var stamp=game.State.Revision;
            var frame=game.ReadUI(stamp);
            int count=game.ReadUIElements(stamp,0,rows);
            if (i==3) Check(game.LastLevelVisit?.Result==LevelResult.StartupFailed,"Invalid UI arrival accepted");
            if (i>=16)
                Check(frame==null && count==0 && game.HitTestUI(stamp,1280,720,640,360)==0,"Old overlay persisted");
            else
            {
                bool away=i>=8 && i<13;
                Check(frame?.Tick==(ulong)i && count==(away ? 1 : 15) && rows[0].Text==(away ? "Arrival" : "Home") &&
                      game.HitTestUI(stamp,1280,720,640,360)==(away ? 0 : 64),"Level UI or clock mismatch");
            }
        }
        game.Stop(game.State.Revision);
        Console.WriteLine("UI passed failed activation, prefetch, arrival, return and removal");
    }
}
