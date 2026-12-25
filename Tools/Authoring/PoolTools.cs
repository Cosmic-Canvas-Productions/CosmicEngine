using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Tools;

internal sealed record PoolView(string Template,int Capacity,int Available,int Queued,int Active,int Retiring,
                                string Exhaustions,string LastExhaustionTick);
internal sealed record InstanceView(string Template,string Root,int Ordinal,string Status,string Serial,string AgeTicks,
                                    uint Tag,float[] StartPosition,float[] StartRotation);
internal sealed record PoolPage(Snapshot State,int Offset,int Total,int Next,PoolView[] Pools,InstanceView[] Instances);

internal sealed partial class SceneTools
{
    private static PoolView Describe(in SpawnStats stats) =>
        new(Number(stats.TemplateId),stats.Capacity,stats.Available,stats.Queued,stats.Active,stats.Retiring,
            Number(stats.Exhaustions),Number(stats.LastExhaustionTick));

    private static InstanceView Describe(in SpawnInstance item)
    {
        var p=item.StartPosition;
        var q=item.StartRotation;
        string status=item.Status switch
        {
            SpawnStatus.Queued=>"queued",SpawnStatus.Active=>"active",SpawnStatus.Retiring=>"retiring",
            SpawnStatus.Dormant=>"dormant",_=>throw new InvalidOperationException("Bad spawn status")
        };
        return new(Number(item.TemplateId),Number(item.RootId),item.Ordinal,status,Number(item.Serial),
                   Number(item.AgeTicks),item.Tag,[p.X,p.Y,p.Z],[q.X,q.Y,q.Z,q.W]);
    }

    [McpServerTool(Name="play_pools",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect reusable branches in Play without running a tick. Omit both IDs for pool counts by template. Supply template to page its instances, or objectId to locate a root or descendant in one instance. IDs are decimal strings. Read up to 64 at once. Stop when next reaches total. A dormant slot has no current serial.")]
    public PoolPage Pools(string revision,string? template=null,string? objectId=null,int offset=0,int limit=32) =>
        Access(() =>
        {
            var current=Expected(revision);
            if (!current.Playing) throw new McpException("Start play before reading pools");
            if (limit is <1 or >64 || offset<0)
                throw new McpException("Expected a nonnegative offset and a limit between 1 and 64");
            var snapshot=Describe(current);
            if (objectId!=null)
            {
                if (template!=null || offset!=0) throw new McpException("Supply only objectId with offset zero");
                if (project.TryReadSpawn(current.Revision,Id(objectId),out var instance,out var group))
                    return new PoolPage(snapshot,0,1,1,[Describe(in group)],[Describe(in instance)]);
                return new PoolPage(snapshot,0,0,0,[],[]);
            }
            if (template!=null)
            {
                Span<SpawnInstance> items=stackalloc SpawnInstance[limit];
                var page=project.ReadSpawnInstances(current.Revision,Id(template),offset,items,out var pool);
                var result=new InstanceView[page.Count];
                for (int i=0;i<result.Length;++i) result[i]=Describe(in items[i]);
                return new PoolPage(snapshot,offset,page.Total,offset+result.Length,[Describe(in pool)],result);
            }
            Span<SpawnStats> groups=stackalloc SpawnStats[limit];
            var summary=project.ReadSpawnPools(current.Revision,offset,groups);
            var results=new PoolView[summary.Count];
            for (int i=0;i<results.Length;++i) results[i]=Describe(in groups[i]);
            return new PoolPage(snapshot,offset,summary.Total,offset+results.Length,results,[]);
        });
}
