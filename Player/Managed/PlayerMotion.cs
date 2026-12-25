using Cosmic;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

internal static unsafe partial class Program
{
    // One callback for the entire presentation. Keep simulation and
    // display rates separate. Never sample a new pose on a render retry.
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct MotionSettings(nint File,nint Types,nint Read,uint TypeCount,uint Slots,
        uint MotionMiB,uint SolverMiB,uint UploadMiB,uint GpuMiB);

    private sealed class MotionOptions
    {
        internal string? File;
        internal bool Source;
        internal bool Enabled=>Source || File!=null;
        private bool discoverSource;
        internal bool NeedsProject=>Enabled || discoverSource;
        internal uint? Slots,Motion,Solver;
        private GameAnimation? limits;
        private bool indexed;
        internal byte[]? PathBytes { get; private set; }

        internal void Use(GameAnimation settings)
        {
            File=HostPath.File(AppContext.BaseDirectory,BuiltGame.Motion);
            limits=settings;
        }

        internal void Resolve(StreamOptions stream,bool imported,string catalog,bool snapshot,bool levels,bool loose=false)
        {
            // A source library can acquire animation on any model import.
            // Let the project inspect the loaded recipe once. Explicit limits
            // need the character opener so they apply during that same load.
            discoverSource=loose && !Enabled && imported && !snapshot && stream.Index==null &&
                Path.GetExtension(catalog).Equals(".json",StringComparison.OrdinalIgnoreCase);
            if (discoverSource && (Slots!=null || Motion!=null || Solver!=null || stream.Upload!=null || stream.Device!=null))
                Source=true;
            if (!Enabled)
            {
                if (Slots!=null || Motion!=null || Solver!=null)
                    throw new ArgumentException("Animation limits require --motion or --character-source");
                return;
            }
            if (!imported || !Path.GetExtension(catalog).Equals(Source ? ".json" : ".cpack",StringComparison.OrdinalIgnoreCase) ||
                (Source ? stream.Index!=null : !Path.GetExtension(File!).Equals(".crig",StringComparison.OrdinalIgnoreCase)) ||
                (stream.Index==null && (stream.Payload!=null || stream.Preload!=null)) || snapshot)
                throw new ArgumentException("Use --character-source with --library Game.library.json or --motion FILE.crig with --library MODEL.cpack");
            var defaults=GameAnimation.Default;
            limits??=new(Slots ?? 0,Motion ?? defaults.MotionMiB,Solver ?? defaults.SolverMiB,
                         stream.Upload ?? defaults.UploadMiB,stream.Device ?? defaults.GpuMiB);
            indexed=stream.Index!=null;
            limits.Validate(levels && indexed);
            if (indexed)
            {
                stream.MotionFile=File;
                stream.MotionLimit=limits.MotionMiB;
                stream.Slots=limits.Slots;
                if (limits.UploadMiB is {} upload) stream.Upload=Math.Min(upload,stream.Upload ?? upload);
                if (limits.GpuMiB is {} gpu) stream.Device=Math.Min(gpu,stream.Device ?? gpu);
            }
            else stream.Upload=stream.Device=null;
            PathBytes=Encoding.UTF8.GetBytes((File ?? catalog)+'\0');
        }

        internal void BindSource(Project? game,string catalog)
        {
            if (!discoverSource || Enabled || game?.Character==null) return;
            Source=true;
            limits=GameAnimation.Default;
            PathBytes=Encoding.UTF8.GetBytes(catalog+'\0');
        }

        internal Project.PlayerLibraryOpener? Opener => !Enabled || indexed ? null :
            Project.CharacterOpener(File,(ulong)limits!.MotionMiB<<20,limits.Slots);

        internal MotionSettings Describe(byte* file,ulong* types,int count,bool inspect,Project? game)
        {
            nint read=inspect || file==null ? 0 :
                (nint)(delegate* unmanaged[Cdecl]<nint,CharacterFrame*,uint,int>)&PlayerDriver.ReadCharacters;
            uint capacity=file==null ? 0u : game!.CharacterSlots(game.State.Revision);
            // Direct authoring launches can omit a reservation. Resolve the
            // peak of the registered levels before allocating player geometry.
            if (file!=null && !indexed && limits!.Slots==0 && game!.RegisteredLevels is {} levels)
            {
                using var measure=game.MeasureModels(game.State.Revision,default);
                measure.Edited();
                foreach (var level in levels.Levels)
                {
                    using var input=System.IO.File.OpenRead(levels.FileName(level.Id));
                    var hash=measure.Saved(input);
                    if (levels.Get(level.Id).Sha256 is {} expected && !hash.Equals(expected,StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException($"Level {level.Id} changed during character capacity checks");
                }
                capacity=measure.Capacity(out _).Slots;
            }
            return new((nint)file,(nint)types,read,(uint)count,capacity,limits?.MotionMiB ?? 0,
                       limits?.SolverMiB ?? 0,limits?.UploadMiB ?? 0,limits?.GpuMiB ?? 0);
        }
    }

    private sealed partial class PlayerDriver
    {
        private int Sample(Span<CharacterFrame> rows) => game.ReadFrames(stamp,rows);

        [UnmanagedCallersOnly(CallConvs=[typeof(CallConvCdecl)])]
        internal static int ReadCharacters(nint context,CharacterFrame* rows,uint count)
        {
            PlayerDriver? driver=null;
            try
            {
                driver=GCHandle.FromIntPtr(context).Target as PlayerDriver;
                if (driver==null || rows==null || count is 0 or >4096) return -1;
                return driver.Sample(new Span<CharacterFrame>(rows,(int)count));
            }
            catch (Exception error)
            {
                if (driver!=null) driver.Failure??=error;
                return -1;
            }
        }
    }
}
