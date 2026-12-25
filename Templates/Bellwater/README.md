# Bellwater · The Lantern Run

Roll along the causeway, ring all six bells and try to beat your best time in this session. Start with **Space** or **Start crossing**. Hold **A** or **D** to move to an outside lane and release to return to the center. Hold **Space** for speed. The route runs center, left, right, right, left, center. Start again from the results screen.

## Edit the game

Use the Studio installation that created the project. Open the **Bellwater** project folder, review it and choose **Open trusted project**. Select **Skipper** to tune Cruise and Boost. A fast run leaves less time for crossing both lanes. The six Bell scripts register their positions on startup, so the order follows their placement along negative Z. Leave each bell at a distinct Z. Move one bell to another lane, press F5 and try the new route. Stop before saving. Undo restores the previous placement.

[Voyage.cui](Voyage.cui) is the HUD layout for the UI Designer. [Skipper.cs](Skipper.cs) contains gameplay, the Bell component and the handwritten part of Screen_Voyage. Keep it separate from the generated controller. The follow camera carries the screen. The Launch action is number 1, bound to Key.Space, Pad.South and the on-screen button. The project includes nine original synthesized WAVE sounds.

**Build → Windows build profiles** reviews and exports to a new folder. Keep the entire export together. Start `Play.exe` there. Each export has its own cooked UI, content and runtime.

## Rebuild both projects from a source checkout

Use Windows x64, PowerShell 7, .NET 10 SDK, Vulkan validation and a trusted Studio archive built from the same revision as the Release OrbitChecks driver. Both exercises start with empty editable projects. The harness supplies the design, lane route, camera and placement data. Both exercises use the installed `Skipper.cs` and `Voyage.cui` examples.

The `human` run automates Studio controls and document operations. For the `agent` run the harness first creates the project with `Cosmic.Tools --create-studio-project` and puts the model and nine WAVE files in `Incoming`. Studio’s stdio MCP commands review and import those inputs, write and build scripts, publish the screen, construct the scene and save. An external comment edit checks how Studio handles a stale script revision. A second session inspects the game in Play, replays its actions and exports it.

The one external input is [Lantern.glb](https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/main/Models/Lantern/glTF-Binary/Lantern.glb), from the Khronos glTF Sample Assets collection. [Model credits](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/main/Models/Lantern/README.md) include Microsoft, sbtron (2017), and Frank Galligan (2018, Draco compression), [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/). Place the reviewed file in `out/Phase3/External/Lantern/Lantern.glb`. The script checks SHA-256 `A79458C4B02D695187A952F23A63B8BF278E7BC3D316A3C2A314F2D6974181F1`. Subsequent runs need no network.

From the checkout, set `$archive` to the full path of `Cosmic-Studio-Windows-x64.zip`. Use an unused, short output path. To include a copy upgrade, pass `-UpgradeSource` with the folder of a reviewed older pinned DeskFan game.

Pass `-WaveDirectory` to reuse all nine source files from a previous run’s `Input` folder. This preserves their original names and records their hashes. The separate `-InventoryOnly` check needs no model or WAVs. It opens a new project, reviews editor package permissions and tests each card in Studio and the exported player.

```powershell
.\Tests\Phase3\VerifyCreators.ps1 -Archive $archive -Destination out\Phase3\Crossing01
```

Read `Summary.json`, `Stages.json` and `Match.json`. Both project folders contain `Create/Inputs.json` and `Reopen/LogicalInputs.json`. See `agent/Create/BeforeMcp.json` for the staged files, then `Launch.json` and `Protocol.json` in each agent phase for the grants, calls and expected refusals.

The harness starts each exported player twice with synthetic SDL events. One run launches with Space and one taps the on-screen button. Both steer with the keyboard. Each fresh recording must replay successfully. The Studio recording keeps its project identity. The MCP client reconstructs a legacy recording from the public input pages. Compare their 1,200 logical inputs, world, audio mix and final image across projects. Compare each HUD hash against its own export because screen IDs differ.
