using System.Runtime.InteropServices;
using System.Text.Json;

namespace Cosmic;

internal static unsafe partial class Native
{
    [LibraryImport(Library)]
    internal static partial int cosmic_plan_mesh_motion(byte* json,uint bytes,PoolRule* pools,uint poolCount,
                                                         ulong* meshes,uint capacity,out uint count);
}

// Reuse slots between mutually exclusive levels. Only the maximum count
// of one asset in any single level needs to be present in the GPU table.
internal sealed record MotionReserve(ulong Mesh,uint Instances)
{
    internal static unsafe MotionReserve[]? Measure(string scene,LevelLibrary? levels,
        Func<Native.PoolRule[]> rules,CancellationToken cancel)
    {
        SortedDictionary<ulong,uint> demand=[];
        Native.PoolRule[]? pools=null;
        foreach (var file in new[]{scene}.Concat(levels?.Levels.Select(item=>levels.FileName(item.Id)) ?? []))
        {
            cancel.ThrowIfCancellationRequested();
            using var input=BuiltGame.Open(file);
            if (input.Length is <1 or >Project.MaximumSceneBytes) throw new InvalidDataException("Invalid motion scene size");
            var buffer=System.Buffers.ArrayPool<byte>.Shared.Rent((int)input.Length);
            try
            {
                var bytes=buffer.AsSpan(0,(int)input.Length);
                input.ReadExactly(bytes);
                if (!HasMotion(bytes)) continue;
                pools??=rules();
                fixed (Native.PoolRule* p=pools)
                fixed (byte* json=bytes)
                {
                    Native.Check(Native.cosmic_plan_mesh_motion(json,(uint)bytes.Length,p,(uint)pools.Length,null,0,out uint count));
                    if (count==0) continue;
                    if (count>262144) throw new InvalidDataException("Too many motion owners in one level");
                    var assets=new ulong[count];
                    fixed (ulong* ids=assets)
                    {
                        Native.Check(Native.cosmic_plan_mesh_motion(json,(uint)bytes.Length,p,(uint)pools.Length,ids,count,out uint used));
                        if (used!=count) throw new InvalidDataException("Motion reservation changed during export");
                    }
                    foreach (var (asset,copies) in assets.CountBy(id=>id))
                        demand[asset]=Math.Max(demand.GetValueOrDefault(asset),(uint)copies);
                }
            }
            finally {System.Buffers.ArrayPool<byte>.Shared.Return(buffer);}
        }
        return demand.Count==0 ? null : demand.Select(p=>new MotionReserve(p.Key,p.Value)).ToArray();
    }

    private static bool HasMotion(ReadOnlySpan<byte> data)
    {
        if (data.IndexOf("\"motion\""u8)<0 && data.IndexOf("\\u"u8)<0) return false;
        var reader=new Utf8JsonReader(data);
        while (reader.Read())
            if (reader.TokenType==JsonTokenType.PropertyName && reader.ValueTextEquals("motion"u8) &&
                reader.Read() && reader.TokenType==JsonTokenType.StartObject) return true;
        return false;
    }

    internal static ulong[] Expand(MotionReserve[]? requests)
    {
        if (requests==null) return [];
        if (requests.Length==0) throw new InvalidDataException("Empty mesh motion table");
        ulong previous=0;
        uint count=0;
        foreach (var item in requests)
        {
            if (item==null || item.Mesh<=previous || item.Instances==0 || item.Instances>262144-count)
                throw new InvalidDataException("Invalid mesh motion reservation table");
            count+=item.Instances;
            previous=item.Mesh;
        }
        var result=new ulong[count];
        int offset=0;
        foreach (var item in requests)
        {
            result.AsSpan(offset,(int)item.Instances).Fill(item.Mesh);
            offset+=(int)item.Instances;
        }
        return result;
    }
}
