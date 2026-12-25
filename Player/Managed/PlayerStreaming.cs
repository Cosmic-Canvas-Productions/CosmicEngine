using Cosmic;
using System.Runtime.InteropServices;

internal static unsafe partial class Program
{
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    private static partial int cosmic_player_open_routed_level(string scene,string file,string index,ulong payload,
        ulong upload,ulong gpu,ulong preload,uint workers,uint ordinal,uint trace,byte* routes,uint length,out nint runtime);
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    private static partial int cosmic_player_open_indexed_character(string scene,string file,string index,ulong payload,
        ulong upload,ulong gpu,ulong preload,uint workers,uint ordinal,uint trace,byte* routes,uint length,
        string motion,ulong motionLimit,uint slots,out nint runtime);

    private sealed class StreamOptions
    {
        internal string? Index;
        internal uint? Payload,Upload,Device,Preload;
        internal string? MotionFile;
        internal uint MotionLimit,Slots;
        internal bool TraceFirstOpen;
        private uint ordinal;
        private LevelLibrary? library;

        internal void Use(GameStreaming settings)
        {
            Index=Path.Combine(AppContext.BaseDirectory,BuiltGame.Index);
            (Payload,Upload,Device,Preload)=(settings.AssetMiB,settings.UploadMiB,settings.GpuMiB,settings.PreloadMiB);
        }

        internal Project.PlayerLibraryOpener? Select(LevelLibrary? levels,bool imported,string path,uint? resume=null)
        {
            if (Index==null)
            {
                if (Payload!=null || Upload!=null || Device!=null || Preload!=null)
                    throw new ArgumentException("Asset limits require --stream-index");
                return null;
            }
            if (!imported || !Path.GetExtension(path).Equals(".cpack",StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("Use --stream-index with --library and a cooked pack");
            ordinal=0;
            library=levels;
            if (resume is >0)
            {
                if (levels==null) throw new InvalidDataException("Saved level is missing from this game");
                for (int i=0;i<levels.Levels.Count;++i)
                    if (levels.Levels[i].Id==resume) { ordinal=(uint)i+1; break; }
                if (ordinal==0) throw new InvalidDataException("Saved level is missing from this game");
            }
            return Open;
        }

        private int Open(string scene,string file,uint workers,out nint runtime)
        {
            ulong payload=(ulong)(Payload ?? GameStreaming.Default.AssetMiB)<<20;
            ulong upload=(ulong)(Upload ?? GameStreaming.Default.UploadMiB)<<20;
            ulong gpu=(ulong)(Device ?? GameStreaming.Default.GpuMiB)<<20;
            ulong preload=(ulong)(Preload ?? GameStreaming.Default.PreloadMiB)<<20;
            // --verify opens an independent headless world after play.
            uint trace=TraceFirstOpen ? 1u : 0u;
            TraceFirstOpen=false;
            ReadOnlySpan<byte> routes=library==null ? default : library.Edges;
            fixed (byte* matrix=routes)
            {
                if (MotionFile!=null)
                    return cosmic_player_open_indexed_character(scene,file,Index!,payload,upload,gpu,preload,workers,ordinal,
                        trace,matrix,(uint)routes.Length,MotionFile,(ulong)MotionLimit<<20,Slots,out runtime);
                return cosmic_player_open_routed_level(scene,file,Index!,payload,upload,gpu,preload,workers,ordinal,
                    trace,matrix,(uint)routes.Length,out runtime);
            }
        }
    }
}
