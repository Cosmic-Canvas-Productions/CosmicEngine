# Lightwell for Windows x64

This is a local test build of a small game made with Cosmic. Extract the entire archive into a writable folder and run **CosmicLightwell.exe**. Keep the Assets and licenses folders beside it. The game expects a Windows x64 PC with a Vulkan 1.3 graphics driver and compatible features.

## Play

Roll the blue marble through the rings in order with **W A S D** or the arrow keys. Press **C** to change cameras, **Tab** to open the second view and **Shift + Tab** to change its angle. **Space** pauses or resumes. Press **F6** while paused to run one 120 Hz tick. **R** reloads the level. **F8** recreates the renderer from game data. **Esc** exits.

## Edit a board

Press **F2** to start editing. Click a ring, post or marble in either camera and click an empty spot to move it. **T** and **B** place a new ring or post. Right-click cancels placement. **Delete** removes the selection. **Page Up** and **Page Down** change the ring order. Press **Ctrl + Z** to undo and **Ctrl + Y** to redo.

**Ctrl + S** saves a numbered copy beside the original. **Enter** plays the edited board and returns to the editor. Press **F1** to see the controls. To open a saved level, run `./CosmicLightwell.exe --level Assets/Gallery-edit-1.level` from the extracted folder.

## Check another GPU

Open PowerShell in the extracted folder. These commands exercise the installed game without build tools, a shader compiler or the Vulkan validation layer. The checks run in a hidden window and create temporary files for a saved level and image comparisons. Keep the supplied Gallery.level unchanged.

```powershell
./CosmicLightwell.exe --runtime-check 4 --capture check.png
./CosmicLightwell.exe --runtime-check 4 --raster --capture raster.png
```

Look for **Runtime check passed 4 cycles** and an exit code of zero. The first command uses automatic graphics settings. The second explicitly disables ray tracing. A separate `--software` option requests GPU compute traversal. This can take considerably longer. Adding `--validation` explicitly requests the Vulkan validation layer when it is installed.

For a separate frame-time measurement, run

```powershell
./CosmicLightwell.exe --benchmark-csv play.csv --size 1920x1080 --frames 360 --present fifo --present-timing
```

Record the adapter, driver, active ray backend, image size and frame-time percentiles alongside the archive version. The CSV can lack optional timestamps. No results are sent anywhere. A successful test covers this game and driver. Large levels and long sessions need separate testing.

This build is for local evaluation. Keep the bundled credits with it.
