using ModelContextProtocol;
using ModelContextProtocol.Protocol;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Cosmic.Tools;

// The server never accepts a path or command from the client. A separate
// offscreen process owns Vulkan, runs no gameplay code and returns only a
// bounded PNG. The project is locked just long enough to freeze its inputs.
internal sealed class ScenePreview
{
    private readonly string player;
    private readonly string? pipelineDirectory;
    private int rendering;
    // At most three validated 4 MiB PNGs. Single render ownership also
    // serializes these entries. Never retain a native snapshot or project.
    private const int Capacity = 3;
    private readonly List<(SnapshotKey Key, byte[] Png)> recent = new(Capacity);

    internal ScenePreview(string? pipelineDirectory)
    {
        this.pipelineDirectory = pipelineDirectory;
        player = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "..",
                                               "Cosmic.Player", GameWorkspace.HostConfiguration, "Cosmic.Player.exe"));
        if (!File.Exists(player)) throw new FileNotFoundException("Build the bundled player before enabling previews");
    }

    internal async Task<CallToolResult> Render(Func<(Snapshot State, FrozenScene Data)> freeze,
                                               bool imported, CancellationToken cancel)
    {
        if (Interlocked.Exchange(ref rendering, 1) != 0) throw new McpException("A preview is already running");
        try
        {
            cancel.ThrowIfCancellationRequested();
            DirectoryInfo? scratch = null;
            try
            {
                var (state, data) = freeze();
                SnapshotKey key;
                string scene, assets;
                using (data)
                {
                    key = await Task.Run(data.GetKey, cancel);
                    cancel.ThrowIfCancellationRequested();
                    // A successful installation invalidates all prior art.
                    // A failed one leaves the accepted revision untouched.
                    if (recent.Count > 0 && recent[0].Key.Assets != key.Assets) recent.Clear();
                    for (int i = 0; i < recent.Count; ++i)
                    {
                        if (recent[i].Key != key) continue;
                        var entry = recent[i];
                        recent.RemoveAt(i);
                        recent.Insert(0, entry);
                        return Result(state, entry.Png, true);
                    }

                    scratch = Directory.CreateTempSubdirectory("Cosmic-");
                    scene = Path.Combine(scratch.FullName, "Preview.scene.json");
                    assets = Path.Combine(scratch.FullName, imported ? "Preview.cpack" : "Preview.assets.json");
                    await Task.Run(() => data.Write(scene, assets), cancel);
                }
                string image = Path.Combine(scratch.FullName, "Preview.png");
                await Capture(scratch.FullName, scene, assets, imported, image, cancel);
                if (new FileInfo(image).Length is < 24 or > 4 * 1024 * 1024)
                    throw new McpException("Invalid preview size");
                byte[] png = await File.ReadAllBytesAsync(image, cancel);
                if (!png.AsSpan(0, 8).SequenceEqual(new byte[] { 137, 80, 78, 71, 13, 10, 26, 10 }) ||
                    BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(16)) != 640 ||
                    BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(20)) != 360)
                    throw new McpException("Invalid preview image");
                cancel.ThrowIfCancellationRequested();
                if (recent.Count == Capacity) recent.RemoveAt(Capacity - 1);
                recent.Insert(0, (key, png));
                return Result(state, png, false);
            }
            finally
            {
                // A cancelled player can leave a sibling staging file.
                // This directory was created exclusively for this call.
                scratch?.Delete(recursive: true);
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidOperationException
                                            or System.ComponentModel.Win32Exception)
        {
            throw new McpException("Cannot stage or render a local preview", error);
        }
        finally { Volatile.Write(ref rendering, 0); }
    }

    // Selection, revision and tick always come from this request.
    private static CallToolResult Result(Snapshot state, byte[] png, bool reused) => new()
    {
        Meta = new JsonObject { ["cosmic/previewCacheHit"] = reused },
        Content = [
            new TextContentBlock { Text = JsonSerializer.Serialize(state, JsonSerializerOptions.Web) },
            ImageContentBlock.FromBytes(png, "image/png")
        ]
    };

    private async Task Capture(string folder, string scene, string assets, bool imported,
                               string image, CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancel);
        timeout.CancelAfter(TimeSpan.FromSeconds(60));
        var settings = new ProcessStartInfo(player)
        {
            UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = folder,
            RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true,
            ArgumentList = { "--snapshot", "--scene", scene, imported ? "--library" : "--catalog", assets, "--frames", "8",
                             "--size", "640x360", "--capture", image }
        };
        // Only the operator's launch arguments can opt into a persistent
        // pipeline cache. No accepted asset bytes or PNGs go there.
        if (pipelineDirectory != null)
        {
            settings.ArgumentList.Add("--pipeline-cache");
            settings.ArgumentList.Add(pipelineDirectory);
        }
        using var child = Process.Start(settings) ?? throw new McpException("Could not start the preview player");
        child.StandardInput.Close();
        var output = child.StandardOutput.BaseStream.CopyToAsync(Stream.Null);
        var errors = child.StandardError.BaseStream.CopyToAsync(Stream.Null);
        try { await child.WaitForExitAsync(timeout.Token); }
        catch (OperationCanceledException)
        {
            try { if (!child.HasExited) child.Kill(); }
            catch (InvalidOperationException) when (child.HasExited) { }
            await child.WaitForExitAsync();
            cancel.ThrowIfCancellationRequested();
            throw new McpException("The preview player exceeded the 60 second time limit");
        }
        finally { await Task.WhenAll(output, errors); }
        if (child.ExitCode != 0) throw new McpException("Preview failed. Check the first camera and the selected assets.");
    }
}
