# Cosmic Studio on Windows

[Phase 3 report](../Phase3Report.md) · [Editor guide](../Studio.md) · [Build from Git](../BuildingFromGit.md) · [Test instructions](../OrbitVerification.md)

## Single-editor release

Open [Single.html](Single.html) in a browser from a local checkout. Use the arrow keys to browse seven captures at their original resolution. **Measurements** compares selection and edit latency across the three builds. Select a group of 3,600 frames in the Play chart to inspect its median, 99th percentile and longest interval. The page uses local files only.

The current Windows kit ships one Avalonia application. [Open Meridian](Followups/Meridian.png), [compare two Game views](Followups/GameViews.png), [inspect a C# script](Followups/Code.png) or [check the stereo mix](Followups/AudioMonitor.png). The [measurement record](../Benchmarks/Phase3.Single.json) includes the source revision, kit identity and SHA-256 for each capture.

The new run reproduced the [Bellwater workspace](Images/01-bellwater.png), [installed editor](Images/25-verified-extraction.png) and [standalone winning frame](Images/16-winning-frame.png) byte for byte. The images below link to the same original files.

## Original Phase 3 gallery

These are original captures from the first Windows verification on 18 December 2026. Open [index.html](index.html) from a local checkout for the keyboard-accessible gallery, four historical WPF and Avalonia comparisons, and the 30-minute frame history. Current builds ship only Avalonia. Use the image links below when reading on GitHub.

![Bellwater in the Avalonia editor with Skipper selected](Images/01-bellwater.png)

| Workflow | Captures |
| --- | --- |
| Workspace | [Bellwater](Images/01-bellwater.png) · [Component Stack](Images/02-component-stack.png) · [Inspector at 150%](Images/03-inspector-at-150.png) · [Floating Game at 150%](Images/04-floating-game-at-150.png) · [Floating Game at 100%](Images/05-floating-game-at-100.png) · [Multiple Inspectors](Images/06-multiple-inspectors.png) · [Large hierarchy](Images/07-large-hierarchy.png) · [Draft conflict](Images/08-draft-conflict.png) |
| Create | [Import a lantern](Images/09-import-a-lantern.png) · [Build the causeway](Images/10-build-the-causeway.png) · [Attach a component](Images/11-attach-a-component.png) · [Set up physics](Images/12-set-up-physics.png) · [Design the HUD](Images/13-design-the-hud.png) · [Add sound](Images/14-add-sound.png) · [Play and steer](Images/15-play-and-steer.png) · [Winning frame](Images/16-winning-frame.png) |
| Tools | [Package Manager](Images/17-package-manager.png) · [C# extensions](Images/18-csharp-extensions.png) · [Material graph](Images/19-material-graph.png) · [Animation timeline](Images/20-animation-timeline.png) · [Physics contacts](Images/21-physics-contacts.png) · [Profiler](Images/22-profiler.png) |
| Checks | [MCP session](Images/23-mcp-session.png) · [Recovery](Images/24-recovery.png) · [Verified extraction](Images/25-verified-extraction.png) |

The Studio and MCP exercises each started with an empty project and exported a 349-object game. For the [Bellwater](../../Templates/Bellwater/README.md) inputs, see the external lantern attribution and the [pinned fixture hashes](../OrbitVerification.md#build-and-fixtures). The two exports matched on the winning image, simulation state and stereo audio. Automated input drove the desktop exercise. Human review remains open.

The [measurement snapshot](Verification.json) mirrors the [portable record](../Benchmarks/Phase3.Verification.json) so the gallery can be copied by itself. [SHA-256 checksums](SHA256SUMS.txt) cover the images, HTML and snapshot. Binaries, local recovery data and test output stay on the development machine.

## Repeat the additional Windows checks

[The current test sources](../../Tests/Phase3/Delivery/) target the single-editor kit. They include the separate Windows UI Automation client and the live MCP conflict exercise. The scripts expect a scratch copy below `out/Phase3`. After the [primary checks](../OrbitVerification.md), run this once from the checkout root in PowerShell 7.4 or newer with unused destination names.

```powershell
$work = Join-Path $PWD 'out\Phase3'
$null = [IO.Directory]::CreateDirectory($work)
$parts = 'WindowsAccessibility', 'PreviewMovies', 'GalleryQA.cjs'
foreach ($name in $parts) {
    if (Test-Path -LiteralPath (Join-Path $work $name)) { throw "Existing copy of $name" }
}
foreach ($name in $parts) {
    Copy-Item -LiteralPath ".\Tests\Phase3\Delivery\$name" -Destination $work -Recurse -ErrorAction Stop
}
```

Follow [the supplementary commands](../../Tests/Phase3/Delivery/README.md) using the matching local installation and project copies. To test both galleries from Git, use fresh output directories and the current script from this checkout.

```powershell
if (Test-Path -LiteralPath '.\out\Phase3\GalleryCopy') { throw 'Existing gallery copy' }
Copy-Item -LiteralPath '.\Documentation\StudioReview' -Destination '.\out\Phase3\GalleryCopy' -Recurse -ErrorAction Stop
node .\out\Phase3\GalleryQA.cjs out/Phase3/GalleryCopy out/Phase3/SingleBrowser --single
node .\out\Phase3\GalleryQA.cjs out/Phase3/GalleryCopy out/Phase3/GalleryBrowser
```
