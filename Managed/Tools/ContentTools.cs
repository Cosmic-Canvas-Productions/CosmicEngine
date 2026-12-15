using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Tools;

[AttributeUsage(AttributeTargets.Method)]
internal sealed class LibraryToolAttribute : Attribute;

internal sealed record SourcePage(Snapshot State, LibraryInfo Library, SourceFile[] Files, uint Next);
internal sealed record WarningPage(Snapshot State, string[] Warnings, uint Next);
internal sealed record Consumers(Snapshot State, Asset[] Assets, uint Next);
internal sealed record Shape(uint Vertices, uint Triangles, uint ChartTexels, float[] Lower, float[] Upper);
internal sealed record Details(Snapshot State, string Inputs, uint[] Files, uint NextFile,
                                string[] Materials, uint NextMaterial, ulong CookedBytes,
                                Shape? Mesh, MaterialMetrics? Material, string StorageOwner);

internal sealed partial class SceneTools
{
    private static Asset Describe(AssetInfo asset) =>
        new(asset.Kind == AssetKind.Mesh ? "mesh" : "material", Number(asset.Id),
            asset.Name, asset.Source, asset.Slots);

    private static (int Count, uint Next) Slice(uint total, int offset, int limit)
    {
        if (offset < 0 || offset > total || limit is < 1 or > 128)
            throw new McpException("Invalid offset or limit");
        int count = Math.Min(checked((int)total) - offset, limit);
        uint next = (uint)(offset + count);
        return (count, next == total ? 0 : next);
    }

    [LibraryTool, McpServerTool(Name = "scene_asset_sources", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect the accepted library, source fingerprint and import statistics. Cache describes the accepted revision. Source and disposable cache bytes are counted separately. List project-relative files, sizes and BLAKE3 hashes. File zero is the recipe. Use next as offset while nonzero and the revision stays current.")]
    public SourcePage Sources(int offset = 0, int limit = 32) => Access(() =>
    {
        var info = project.Library;
        var (count, next) = Slice(info.Files, offset, limit);
        var files = new SourceFile[count];
        for (int i = 0; i < count; ++i) files[i] = project.SourceAt((uint)(offset + i));
        return new SourcePage(Describe(project.State), info, files, next);
    });

    [LibraryTool, McpServerTool(Name = "scene_import_warnings", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("List accepted import approximations, including omitted attributes. Use next as offset while nonzero and the revision stays current.")]
    public WarningPage Warnings(int offset = 0, int limit = 32) => Access(() =>
    {
        var (count, next) = Slice(project.Library.Warnings, offset, limit);
        var messages = new string[count];
        for (int i = 0; i < count; ++i) messages[i] = project.LibraryWarning((uint)(offset + i));
        return new WarningPage(Describe(project.State), messages, next);
    });

    [LibraryTool, McpServerTool(Name = "scene_source_users", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("List assets directly using a file index from scene_asset_sources. Use scene_asset_users for objects using each asset. Use next as offset while nonzero and the revision stays current.")]
    public Consumers SourceUsers(uint file, int offset = 0, int limit = 32) => Access(() =>
    {
        if (offset < 0 || limit is < 1 or > 128) throw new McpException("Invalid offset or limit");
        Span<uint> entries = stackalloc uint[limit];
        var page = project.SourceUsers(file, (uint)offset, entries);
        var assets = new Asset[page.Count];
        for (int i = 0; i < assets.Length; ++i) assets[i] = Describe(project.AssetAt(entries[i]));
        return new Consumers(Describe(project.State), assets, page.Next);
    });

    [LibraryTool, McpServerTool(Name = "scene_asset_details", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Get the input digest, cooked bytes and source indices for a mesh or material. StorageOwner identifies the first same-kind asset sharing this data. Meshes include bounds, counts and default material IDs in slot order. Materials include surface mode and alpha cutoff. Page independently with nextFile and nextMaterial at the same revision.")]
    public Details AssetDetails(string kind, string id, int fileOffset = 0, int materialOffset = 0, int limit = 32) =>
        Access(() =>
        {
            if (fileOffset < 0 || materialOffset < 0 || limit is < 1 or > 128)
                throw new McpException("Invalid offset or limit");
            var origin = project.Origin(kind switch
            {
                "mesh" => AssetKind.Mesh,
                "material" => AssetKind.Material,
                _ => throw new McpException("Use mesh or material")
            }, Id(id), (uint)fileOffset, (uint)materialOffset, limit);
            var defaults = new string[origin.Materials.Length];
            for (int i = 0; i < defaults.Length; ++i) defaults[i] = Number(origin.Materials[i]);
            Shape? shape = origin.Mesh is { } m ? new(m.Vertices, m.Triangles, m.ChartTexels,
                [m.Lower.X, m.Lower.Y, m.Lower.Z], [m.Upper.X, m.Upper.Y, m.Upper.Z]) : null;
            return new Details(Describe(project.State), origin.Inputs, origin.Files, origin.NextFile,
                               defaults, origin.NextMaterial, origin.CookedBytes, shape, origin.Material,
                               Number(origin.StorageOwner));
        });
}

