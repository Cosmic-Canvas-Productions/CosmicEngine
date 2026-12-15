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
        internal uint? Slots,Motion,Solver;
        private GameAnimation? limits;
        internal byte[]? PathBytes { get; private set; }

        internal void Use(GameAnimation settings)
        {
            File=Path.Combine(AppContext.BaseDirectory,BuiltGame.Motion);
            limits=settings;
        }

        internal void Resolve(StreamOptions stream,bool imported,string catalog,bool reload,bool snapshot,bool levels)
        {
            if (File==null)
            {
                if (Slots!=null || Motion!=null || Solver!=null)
                    throw new ArgumentException("Animation limits require --motion");
                return;
            }
            if (!imported || !Path.GetExtension(catalog).Equals(".cpack",StringComparison.OrdinalIgnoreCase) ||
                !Path.GetExtension(File).Equals(".crig",StringComparison.OrdinalIgnoreCase) ||
                stream.Index!=null || stream.Payload!=null || stream.Preload!=null || reload || snapshot)
                throw new ArgumentException("Use --motion with a .crig and one fixed --library .cpack");
            var defaults=GameAnimation.Default;
            limits??=new(Slots ?? 0,Motion ?? defaults.MotionMiB,Solver ?? defaults.SolverMiB,
                         stream.Upload ?? defaults.UploadMiB,stream.Device ?? defaults.GpuMiB);
            limits.Validate(levels);
            stream.Upload=stream.Device=null;
            PathBytes=Encoding.UTF8.GetBytes(File+'\0');
        }

        internal Project.PlayerLibraryOpener? Opener => File==null ? null :
            Project.CharacterOpener(File,(ulong)limits!.MotionMiB<<20,limits.Slots);

        internal MotionSettings Describe(byte* file,ulong* types,int count,bool inspect)
        {
            nint read=inspect || file==null ? 0 :
                (nint)(delegate* unmanaged[Cdecl]<nint,CharacterFrame*,uint,int>)&PlayerDriver.ReadCharacters;
            return new((nint)file,(nint)types,read,(uint)count,limits?.Slots ?? 0,limits?.MotionMiB ?? 0,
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
