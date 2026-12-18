# Cosmic Studio · Phase 3 review

Extract the entire archive to a writable Windows x64 folder. Use a Vulkan 1.3 graphics driver and the x64 .NET 10 SDK. Keep the Studio folder together. The game in Player only needs the x64 .NET 10 runtime and a compatible graphics driver.

## Play Bellwater

Double-click **Play Bellwater.cmd**. The game runs directly from **Player**. To move it to another computer, copy that whole folder or extract the separate Bellwater ZIP. Run `Play.exe --raster` in that folder.

Start with **Space** or the on-screen button. Hold **A** or **D** to move to an outside lane and release to return to center. Hold **Space** to boost. The bells are in the center, left, right, right, left and center lanes. Try for all six before chasing a faster time.

## Edit the game

Use **Inspect Bellwater.cmd** to review the project without running its code. Choose **Open trusted project** after review. Building scripts executes project code. Select **Skipper**, change Cruise or Boost and press **F5**. Stop Play before saving the scene. The six Bell scripts also let you change the route by moving the bells to different lanes. Keep their Z positions distinct.

To inspect **Skipper**, select it in the Hierarchy and press **F**. Hold **Alt** and left-drag to orbit it. In Perspective, right-drag to turn in place. Keep the right button held and use **WASD** to fly, **Q** or **E** to descend or rise and the wheel to adjust speed. Middle-drag to pan. **Home** resets the view.

Open [the interface](Bellwater/Assets/UI/Voyage.cui) in the UI Designer. [Skipper.cs](Bellwater/Scripts/Skipper.cs) contains gameplay and the handwritten part of the controller. Leave generated screen code in its own file. See [the editor guide](Studio/OrbitStudio.md) for recording, export and MCP permissions.

**Open Studio.cmd** opens the project chooser. **Studio\OpenStudio.cmd** opens the original WPF sample workflow. Keep projects pinned to their matching installation. Always work on a copy when trying an upgrade.

## Reproduce the crossing

Double-click **Watch crossing.cmd** to see a winning run in real time. For an offscreen consistency check, use PowerShell in this folder. The first recording supplies 1,200 fixed ticks. The other was captured through the Game view keyboard controls. Run either command with the entire Player folder present.

```powershell
.\Player\Play.exe --raster --replay .\Replays\Crossing.creplay --verify --no-checkpoints
.\Player\Play.exe --raster --replay .\Replays\Keyboard.creplay --verify --no-checkpoints
```

## Credits

The lantern model comes from [Khronos glTF Sample Assets](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/main/Models/Lantern/README.md), Microsoft and sbtron (2017), Frank Galligan (2018, Draco compression), [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/). The imported material omits the original emission channel. The nine game sounds are original synthesized recordings. See [Studio licenses](Studio/licenses/) and [player licenses](Player/licenses/).
