using Cosmic;
using System.Runtime.InteropServices;

internal static unsafe partial class Program
{
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    private static partial int cosmic_player_open_indexed_level(string scene,string file,string index,ulong payload,
        ulong upload,ulong gpu,ulong preload,uint workers,uint ordinal,out nint runtime);
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    private static partial int cosmic_player_trace_indexed_level(string scene,string file,string index,ulong payload,
        ulong upload,ulong gpu,ulong preload,uint workers,uint ordinal,out nint runtime);

    private sealed class StreamOptions
    {
        internal string? Index;
        internal uint? Payload,Upload,Device,Preload;
        internal bool TraceFirstOpen;
        private uint ordinal;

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
            if (!imported || levels==null || !Path.GetExtension(path).Equals(".cpack",StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("Use --stream-index with --library, a cooked pack and registered levels");
            if (resume is >0)
            {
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
            if (TraceFirstOpen)
            {
                TraceFirstOpen=false;
                return cosmic_player_trace_indexed_level(scene,file,Index!,payload,upload,gpu,preload,workers,ordinal,out runtime);
            }
            return cosmic_player_open_indexed_level(scene,file,Index!,payload,upload,gpu,preload,workers,ordinal,out runtime);
        }
    }
}
