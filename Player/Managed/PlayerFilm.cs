using Cosmic;
using System.Buffers.Binary;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

internal static unsafe partial class Program
{
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct FilmSettings(nint Folder,uint Step,uint Workers,ulong ImageLimit,ulong PixelLimit);

    // Offline only. Keep the requested folder absent until the image sequence,
    // input, audio and independent headless verification are complete.
    private sealed class FilmCapture : IDisposable
    {
        private readonly string target,stage,images;
        private readonly uint width,height,frames,step,workers;
        private readonly ulong imageLimit,pixelLimit;
        private bool published;
        internal byte[] Folder { get; }
        internal string Audio => Path.Combine(stage,"Mix.wav");
        private string Controls => Path.Combine(stage,"Controls.creplay");

        internal static uint Step(string? folder,uint? fps,uint? threads,uint? pngMiB,uint? pixelMiB)
        {
            if (folder==null)
            {
                if (fps!=null || threads!=null || pngMiB!=null || pixelMiB!=null)
                    throw new ArgumentException("Use film options with --film NEW_DIRECTORY");
                return 4;
            }
            if (fps is not (null or 24 or 30 or 40 or 60 or 120))
                throw new ArgumentException("Film rates are 24, 30, 40, 60 or 120 fps");
            return InputReplay.Hertz/(fps??60);
        }

        private static bool Inside(string folder,string? other)
        {
            if (other==null) return false;
            var relative=Path.GetRelativePath(folder,other);
            return !Path.IsPathRooted(relative) && relative!=".." &&
                !relative.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal);
        }

        internal FilmCapture(string destination,uint w,uint h,uint count,uint frameTicks,uint? encoders,
                             uint? pngMiB,uint? pixelMiB,string? cache,string? profile)
        {
            width=w;
            height=h;
            frames=count;
            step=frameTicks;
            workers=encoders??2;
            imageLimit=(ulong)(pngMiB??8192)<<20;
            pixelLimit=(ulong)(pixelMiB??128)<<20;
            if (count==0 || count>InputReplay.MaximumTicks || (ulong)w*h*4*(workers+1)>pixelLimit)
                throw new ArgumentException("Check the film length and --film-pixels-mib for the requested workers and size");
            target=Path.TrimEndingDirectorySeparator(Path.GetFullPath(destination));
            string? parent=Path.GetDirectoryName(target);
            if (parent==null || !Directory.Exists(parent) || Path.Exists(target))
                throw new IOException("Use a new film directory under an existing folder");
            if (Inside(target,cache) || Inside(target,profile))
                throw new ArgumentException("Keep the pipeline cache and profile outside the film folder");
            stage=Path.Combine(parent,".cosmic-film-"+Guid.NewGuid().ToString("N"));
            images=Path.Combine(stage,"Frames");
            Folder=new UTF8Encoding(false,true).GetBytes(images+'\0');
            if (Path.Exists(stage)) throw new IOException("Film staging directory collision");
            try { Directory.CreateDirectory(images); }
            catch { Dispose(); throw; }
        }

        internal FilmSettings Settings(byte* folder) => new((nint)folder,step,workers,imageLimit,pixelLimit);

        private static FileStream Open(string path)
        {
            if ((File.GetAttributes(path)&(FileAttributes.ReparsePoint|FileAttributes.Directory))!=0)
                throw new InvalidDataException("A film artifact is not a regular file");
            return new(path,FileMode.Open,FileAccess.Read,FileShare.Read,64<<10,FileOptions.SequentialScan);
        }
        private static string Hash(Stream input) => Convert.ToHexStringLower(SHA256.HashData(input));

        private long Image(Utf8JsonWriter json,uint index,int ticks)
        {
            string name=FormattableString.Invariant($"Frame-{index:000000}.png");
            using var png=Open(Path.Combine(images,name));
            Span<byte> header=stackalloc byte[24];
            png.ReadExactly(header);
            if (png.Length<45 || BinaryPrimitives.ReadUInt64BigEndian(header)!=0x89504e470d0a1a0aUL ||
                BinaryPrimitives.ReadUInt64BigEndian(header[8..])!=0x0000000d49484452UL ||
                BinaryPrimitives.ReadUInt32BigEndian(header[16..])!=width ||
                BinaryPrimitives.ReadUInt32BigEndian(header[20..])!=height)
                throw new InvalidDataException("Wrong PNG signature or size in "+name);
            png.Position=png.Length-12;
            png.ReadExactly(header[..12]);
            if (BinaryPrimitives.ReadUInt32BigEndian(header)!=0 ||
                BinaryPrimitives.ReadUInt64BigEndian(header[4..])!=0x49454e44ae426082UL)
                throw new InvalidDataException("Incomplete PNG in "+name);
            png.Position=0;
            uint begin=(index-1)*step, end=Math.Min(index*step,(uint)ticks);
            json.WriteStartObject();
            json.WriteString("file","Frames/"+name);
            json.WriteNumber("tick",end);
            json.WriteNumber("durationTicks",end-begin);
            json.WriteNumber("bytes",png.Length);
            json.WriteString("sha256",Hash(png));
            json.WriteEndObject();
            return png.Length;
        }

        internal void Publish(InputReplay replay,string game,SoundReport? audio,UiSummary? ui)
        {
            if ((replay.Ticks+step-1)/step!=frames ||
                audio is { } sound && sound.Ticks!=(ulong)replay.Ticks ||
                ui is { } layer && layer.Tick!=(ulong)replay.Ticks)
                throw new InvalidDataException("The film clocks disagree");
            replay.SaveNew(Controls);
            if (Directory.EnumerateFileSystemEntries(images).Count()!=frames)
                throw new InvalidDataException("Incomplete frame sequence");
            ulong total=0;
            using (var file=new FileStream(Path.Combine(stage,"Film.json"),FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                using var json=new Utf8JsonWriter(file,new JsonWriterOptions { Indented=true });
                json.WriteStartObject();
                json.WriteNumber("cosmicFilm",1);
                json.WriteString("game",game);
                json.WriteNumber("width",width);
                json.WriteNumber("height",height);
                json.WriteNumber("fps",InputReplay.Hertz/step);
                json.WriteNumber("hertz",InputReplay.Hertz);
                json.WriteNumber("frameCount",frames);
                json.WriteNumber("ticks",replay.Ticks);
                json.WriteString("world",replay.ExpectedWorld.ToString("x16"));
                if (ui is { } display) json.WriteString("ui",display.Hash.ToString("x16"));
                json.WriteString("controls","Controls.creplay");
                using (var input=Open(Controls)) json.WriteString("controlsSha256",Hash(input));
                if (audio is { } mix)
                {
                    using var track=Open(Audio);
                    if (track.Length!=58L+(long)replay.Ticks*SoundCatalog.SamplesPerTick*sizeof(float))
                        throw new InvalidDataException("Unexpected recording length");
                    json.WriteStartObject("audio");
                    json.WriteString("file","Mix.wav");
                    json.WriteNumber("rate",SoundCatalog.Rate);
                    json.WriteNumber("channels",2);
                    json.WriteNumber("frames",(long)replay.Ticks*SoundCatalog.FramesPerTick);
                    json.WriteString("hash",mix.Hash.ToString("x16"));
                    json.WriteString("sha256",Hash(track));
                    json.WriteEndObject();
                }
                json.WriteStartArray("frames");
                for (uint i=1;i<=frames;i++)
                {
                    total+=checked((ulong)Image(json,i,replay.Ticks));
                    if (total>imageLimit) throw new InvalidDataException("Film image quota mismatch");
                    if (json.BytesPending>=65536) json.Flush();
                }
                json.WriteEndArray();
                json.WriteNumber("imageBytes",total);
                json.WriteEndObject();
                json.Flush();
                file.Flush(true);
            }
            Directory.Move(stage,target);
            published=true;
            Console.WriteLine($"Saved {frames} frames at {InputReplay.Hertz/step} fps and {replay.Ticks} ticks to {target}");
        }

        public void Dispose()
        {
            if (published || !Directory.Exists(stage)) return;
            try
            {
                // A failed worker has already joined. Remove only the known
                // staging files. Never recurse into an unexpected entry.
                if (File.GetAttributes(stage).HasFlag(FileAttributes.ReparsePoint)) return;
                if (Directory.Exists(images))
                {
                    if (File.GetAttributes(images).HasFlag(FileAttributes.ReparsePoint)) return;
                    foreach (var file in Directory.EnumerateFiles(images,"Frame-*.png"))
                    {
                        string name=Path.GetFileName(file);
                        if (name.Length is >=16 and <=18 && name.AsSpan(6,name.Length-10).IndexOfAnyExceptInRange('0','9')<0)
                            File.Delete(file);
                    }
                    Directory.Delete(images);
                }
                File.Delete(Audio);
                File.Delete(Controls);
                File.Delete(Path.Combine(stage,"Film.json"));
                Directory.Delete(stage);
            }
            catch (Exception problem) when (problem is IOException or UnauthorizedAccessException)
            {
                Console.Error.WriteLine($"Unable to clear film staging {stage}. {problem.Message}");
            }
        }
    }
}
