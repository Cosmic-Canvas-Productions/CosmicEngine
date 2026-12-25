using System.Buffers.Binary;
using System.IO;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task AudioPlayer(string build,string output,string cache,Guid id,string world,
        SortedDictionary<int,string> timeline,string fingerprint,CancellationToken cancel)
    {
        Task<string> Run(string stage,bool ok,params string[] flags)=>RunCourse(build,output,cancel,stage,ok,flags);
        var validation=await Run("Verify",true,"--verify-build");
        Require(validation.Contains("Verified audio clips=2 voices=8 bytes=38400 sha256="+fingerprint),
                "Unknown audio format in saved player");
        // Audio can be combined with profiles, UI data and streaming packs.
        // Validate the active format and the exact declared bank dependency.
        var manifest=JsonSerializer.Deserialize<JsonElement>(File.ReadAllBytes(Path.Combine(build,"Game.cosmicbuild")));
        var bank=manifest.GetProperty("files").EnumerateArray().Single(x=>x.GetProperty("path").GetString()=="Assets/Game.caudio");
        Require(manifest.GetProperty("cosmicBuild").GetInt32()>=5 && manifest.GetProperty("audio").GetBoolean() &&
                bank.GetProperty("sha256").GetString()==fingerprint,
                "Game did not require a sound bank");
        var overrideLog=await Run("Override",false,"--frames","1","--audio","Unknown.caudio");
        Require(overrideLog.Contains("contents of an exported game are fixed"),"Player accepted a different sound bank");
        string recording=Path.Combine(output,"Music.creplay");
        string saves=Directory.CreateDirectory(Path.Combine(output,"Resume")).FullName;
        async Task<byte[]> Play(string name,int frames,int total,params string[] controls)
        {
            string audio=Path.Combine(output,name+".wav"), image=Path.Combine(output,name+".png");
            string log=await Run(name,true,["--verify","--diagnostics","--validation","--size","480x270","--raster",
                "--pipeline-cache",cache,"--audio-out",audio,"--capture",image,..controls]);
            Require(log.Contains($"Audio ticks={total} hash={timeline[total]}") &&
                log.Contains($"Headless audio matched through tick {total} hash={timeline[total]}") &&
                log.Contains("Managed fixed callback bytes=0") && log.Contains("Validation errors: 0") &&
                (total!=160 || log.Contains("world="+world)),"Player differs from the audio review. "+log);
            var file=File.ReadAllBytes(audio);
            Require(file.Length==58+frames*4*3200 && file.AsSpan(0,4).SequenceEqual("RIFF"u8) &&
                BinaryPrimitives.ReadUInt32LittleEndian(file.AsSpan(4))==file.Length-8 &&
                BinaryPrimitives.ReadUInt32LittleEndian(file.AsSpan(20))==0x00020003 &&
                BinaryPrimitives.ReadUInt32LittleEndian(file.AsSpan(24))==48000 &&
                BinaryPrimitives.ReadUInt32LittleEndian(file.AsSpan(46))==frames*1600 &&
                file.AsSpan(50,4).SequenceEqual("data"u8) && BinaryPrimitives.ReadUInt32LittleEndian(file.AsSpan(54))==file.Length-58,
                "Invalid captured stereo WAVE");
            return file[58..];
        }
        byte[] all=await Play("Player",40,160,"--frames","40","--record",recording,"--no-checkpoints");
        const ulong basis=14695981039346656037, prime=1099511628211;
        ulong digest=basis;
        for (int tick=1;tick<=160;++tick)
        {
            ulong block=basis;
            for (int i=0;i<800;++i)
            {
                uint bits=BinaryPrimitives.ReadUInt32LittleEndian(all.AsSpan(((tick-1)*800+i)*4));
                Require(MathF.Abs(BitConverter.UInt32BitsToSingle(bits))<=1,"Invalid audio sample");
                block=unchecked((block^bits)*prime);
            }
            digest=unchecked((digest^block)*prime);
            if (timeline.TryGetValue(tick,out var expected))
                Require(digest.ToString("x16")==expected,"Captured samples differ from a reviewed MCP tick");
        }
        var replay=await Play("Replay",40,160,"--replay",recording,"--no-checkpoints");
        Require(all.AsSpan().SequenceEqual(replay) && File.ReadAllBytes(Path.Combine(output,"Player.png")).AsSpan()
                .SequenceEqual(File.ReadAllBytes(Path.Combine(output,"Replay.png"))),"Player replay changed the image or sound");
        var first=await Play("Before",17,68,"--frames","17","--checkpoint-directory",saves,"--use-save-profile");
        var slot=new GameSaveSlot(saves,id,0);
        Require(slot.Read().Snapshot is { Tick:68, Count:2 },"Missing mid-fade audio checkpoint");
        var second=await Play("After",23,160,"--frames","23","--checkpoint-directory",saves,"--use-save-profile");
        Require(slot.Read().Snapshot is { Tick:160, Count:2 } && all.AsSpan(0,first.Length).SequenceEqual(first) &&
                all.AsSpan(first.Length).SequenceEqual(second),"A checkpoint changed the PCM stream");
        string duplicate=Path.Combine(output,"Player.wav");
        var original=File.ReadAllBytes(duplicate);
        var guard=await Run("Overwrite",false,"--frames","1","--no-checkpoints","--audio-out",duplicate);
        Require(guard.Contains("new WAVE path") && original.AsSpan().SequenceEqual(File.ReadAllBytes(duplicate)),
                "Overwrote an existing recording");
        string file=Path.Combine(build,"Assets","Game.caudio");
        byte[] good=File.ReadAllBytes(file);
        try
        {
            var damaged=good.ToArray();
            damaged[^1]^=1;
            File.WriteAllBytes(file,damaged);
            var bad=await Run("Changed",false,"--frames","1","--no-checkpoints");
            Require(bad.Contains("checksum") || bad.Contains("Game file check failed"),"Damaged audio reached gameplay");
            await Run("Damaged",false,"--verify-build");
        }
        finally { File.WriteAllBytes(file,good); }
        await Run("VerifyAgain",true,"--verify-build");
        Console.WriteLine("Sound export passed, including 64000 stereo frames, independent MCP hashes, replay, mid-fade save and corruption");
    }
}
