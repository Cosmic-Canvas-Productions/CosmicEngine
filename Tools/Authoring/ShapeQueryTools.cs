using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Numerics;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record RayRequest(float[] Origin, float[] Displacement,
    string Ignore="0", uint Mask=255, bool IncludeSensors=false);

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record ShapeRequest(ShapeSpec Collider, float[] Origin, float[]? Displacement=null,
    float[]? Rotation=null, string Ignore="0", uint Mask=255, bool IncludeSensors=false);

internal sealed record RayReading(string Id, bool Hit, bool Sensor, float Fraction, float[] Point, float[] Normal);
internal sealed record RayPage(Snapshot State, RayReading[] Results);
internal sealed record ShapeReading(string Id, bool Sensor, float Fraction, float Depth, float[] Point, float[] Normal);
internal sealed record ShapeList(ShapeReading[] Hits, int? Total, bool? Truncated);
internal sealed record ShapePage(Snapshot State, ShapeList[] Results);

internal sealed partial class SceneTools
{
    private static Vector3 QueryVector(float[]? value) => value is [var x,var y,var z]
        ? new(x,y,z) : throw new McpException("Supply three numbers for each query vector");

    [McpServerTool(Name="play_raycast", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Cast 1..128 finite rays against one completed play step. Origin and displacement are XYZ in world metres. Use a 32-bit layer mask (255 by default for layers 0..7), an optional decimal object ID to ignore and includeSensors to include sensors. Results follow input order. A miss has hit=false and id=0. Suspended bodies are excluded.")]
    public RayPage Raycast(string revision, RayRequest[] rays) => Access(() =>
    {
        var state=Expected(revision);
        if (rays is not { Length:>=1 and <=128 }) throw new McpException("Supply 1 to 128 rays");
        Span<PhysicsRay> queries=stackalloc PhysicsRay[rays.Length];
        Span<PhysicsHit> hits=stackalloc PhysicsHit[rays.Length];
        for (int i=0; i<queries.Length; ++i)
        {
            var r=rays[i] ?? throw new McpException("Each ray requires an origin and displacement");
            queries[i]=new(QueryVector(r.Origin),QueryVector(r.Displacement),Id(r.Ignore),r.Mask,r.IncludeSensors);
        }
        project.Raycast(state.Revision,queries,hits);
        var results=new RayReading[hits.Length];
        for (int i=0; i<hits.Length; ++i)
        {
            ref readonly var h=ref hits[i];
            results[i]=new(Number(h.ObjectId),h.Hit,h.Sensor,h.Fraction,Coordinates(h.Point),Coordinates(h.Normal));
        }
        return new RayPage(Describe(state),results);
    });

    private static ShapeReading ReadHit(in ShapeHit h) =>
        new(Number(h.ObjectId),h.Sensor,h.Fraction,h.Depth,Coordinates(h.Point),Coordinates(h.Normal));

    [McpServerTool(Name="play_query_shapes", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Check 1..64 shapes against one completed play step. Supply a box, sphere or capsule collider, XYZ origin and optional XYZW unit rotation. Omit displacement for overlap or give an XYZ sweep in metres. By default get the closest hit per query. Supply limit 0..64 to count all and return up to that many hits per shape, with at most 16 queries and 128 returned hits in this mode. Results follow query order. Each list sorts by increasing travel fraction, greatest initial depth, then object ID. Suspended bodies are excluded.")]
    public ShapePage QueryShapes(string revision, ShapeRequest[] queries, int? limit=null) => Access(() =>
    {
        var state=Expected(revision);
        if (queries is not { Length:>=1 and <=64 }) throw new McpException("Supply 1 to 64 shapes");
        if (limit is int n && (n is <0 or >64 || queries.Length>16 || n*queries.Length>128))
            throw new McpException("Choose a limit of 0 to 64 for up to 16 shapes and at most 128 returned hits");
        Span<ShapeQuery> input=stackalloc ShapeQuery[queries.Length];
        for (int i=0; i<input.Length; ++i)
        {
            var q=queries[i] ?? throw new McpException("Each query requires a collider and origin");
            var rotation=q.Rotation switch
            {
                null=>Quaternion.Identity,
                [var x,var y,var z,var w]=>new Quaternion(x,y,z,w),
                _=>throw new McpException("Supply four XYZW components for a rotation")
            };
            input[i]=new(ReadCollider(q.Collider),QueryVector(q.Origin),
                q.Displacement==null ? default : QueryVector(q.Displacement),rotation,Id(q.Ignore),q.Mask,q.IncludeSensors);
        }
        var result=new ShapeList[input.Length];
        Span<ShapeHit> hits=stackalloc ShapeHit[limit ?? input.Length];
        if (limit==null)
        {
            project.QueryShapes(state.Revision,input,hits);
            for (int i=0; i<input.Length; ++i)
                result[i]=new(hits[i].Hit ? [ReadHit(in hits[i])] : [],null,null);
        }
        else
        {
            for (int i=0; i<input.Length; ++i)
            {
                var page=project.QueryAll(state.Revision,in input[i],hits);
                var readings=new ShapeReading[page.Count];
                for (int j=0; j<page.Count; ++j) readings[j]=ReadHit(in hits[j]);
                result[i]=new(readings,page.Total,page.Truncated);
            }
        }
        return new ShapePage(Describe(state),result);
    });
}
