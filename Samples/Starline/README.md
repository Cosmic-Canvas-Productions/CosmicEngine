# Starline

Guide Mica across Aster Station. Collect at least 24 of 36 stars, jump the low bars and change lanes to avoid the tall gates. A third impact ends the run. Space or Enter starts, jumps and resumes. Use A and D or the arrow keys to change lanes, P to pause, R to retry, H to return to the station and M to toggle sound. The game also accepts a gamepad and the buttons in the game view.

## Open a prepared project

Use the matching Windows x64 Studio kit and .NET 10 SDK. Extract the editable ZIP and Studio kit into separate writable folders. From the extracted Starline directory, set the kit path and open the trusted project in PowerShell.

```powershell
$kit = (Get-Item '..\..\Studio').FullName
& "$kit\Project.ps1" -Studio -TrustedProject $PWD
```

Use the game camera to play. Stop before editing. Save a change, reopen the project and choose **File → Export game** to create a fresh Windows build. Keep the entire export together. The game ID is fcaa6573-d445-4a5f-8d02-441d3355e19f. Ordinary play can use existing Starline progress. For isolated tests use --no-checkpoints or a private --checkpoint-directory.

To connect a local MCP client, generate the launch configuration from the same directory. It uses this project's trusted game code. Enable saving or export only when needed. The game exposes play_ui, play_step, play_observe and play_audio through the same simulation the editor uses.

```powershell
& "$kit\Project.ps1" -Studio -TrustedProject $PWD -McpConfig
```

## Build from versioned source

A source checkout contains the scene, scripts, reference replay, art and score generators. It omits generated packs, sound files, API assemblies, builds and caches. Use PowerShell 7, Python 3.11 or newer, the .NET 10 SDK and the extracted Studio kit. From this directory, choose a new output folder.

```powershell
$kit = (Get-Item 'D:\Kits\Studio').FullName
$work = Join-Path $PWD 'Generated'
.\Prepare.ps1 -Runtime $kit -OutputDirectory $work
$game = Join-Path $work 'Starline'
& "$kit\Project.ps1" -Studio -TrustedProject $game
```

Preparation rebuilds the GLB, creates a source-backed character library with scenery, assigns stable route slots, synthesizes the 16 sounds and verifies the 315-object scene and assets against [the reference hashes](Checks/Reference.json). It retains the original scene IDs and uses the selected kit's API. With a development build, pass the managed output as -Runtime and the engine's Tools\CharacterStudy directory as -CharacterTools. For a checkout, -Install also fills the ignored generated inputs here. It refuses to overwrite different files. Keep the editable ZIP paired with its kit. When switching builds, prepare a fresh project and transfer your authored changes separately.

## Export and record

These commands start from the prepared project directory. Point $kit at the matching extracted Studio kit. Use new destinations and leave room for several GiB of PNGs. The included replay should reach 11,200 points with no impacts and ten jumps.

```powershell
$player = Join-Path $PWD 'Builds\Recorded'
New-Item -ItemType Directory -Force -Path "$PWD\Builds" | Out-Null
& "$kit\ExportGame.ps1" -TrustedProject $PWD -Destination $player
& "$player\Play.exe" --verify-build
& "$player\Play.exe" --replay "$PWD\Starline.creplay" --no-checkpoints --verify --capture "$PWD\Finish.png"
& "$player\Play.exe" --replay "$PWD\Starline.creplay" --no-checkpoints --film "$PWD\Take01" --film-fps 60 --size 1920x1080 --film-images-mib 6144
```

The 53.5-second take contains 3,210 timed PNGs, the replay, 2,568,000 stereo sample frames and Film.json. See OfflineRecording.md in the Studio kit for other rates and budgets.

## Adapt the game

Select the runner's **Transit** component in Studio. Bind **IdleClip**, **SprintClip**, **WaveClip** and **VaultClip** to unique animation names. Blank sprint or wave names use idle and a blank vault uses sprint. Set both ankle names to empty text to disable automatic ground contact. Otherwise the script projects the current ankle poses and the exposed boot dimensions onto the deck. A rig can change its animation timing without a contact table rebuild. Sound IDs are optional. A missing bank or cue stays silent.

Each **Platform** component with **Part** 4 is a collectible. Use 7 for a tall gate and 8 for a low barrier. Move these objects on the track in Studio. The game reads their placements at startup and sorts arrivals independently. Each star needs a distinct **Slot** between 0 and 63. Gates have their own set of 64 slots. Keep slots stable when rearranging objects because saved decisions use them. **PickupSound** selects an optional sound ID on a star. **RequiredStars** sets the win threshold, capped at the available stars.

The sample's rules still define a single runner, three lanes at X = −1.65, 0 and 1.65, a track from Z = 0 to −192 and a speed of four units per second. Keep gameplay objects at scene root in this coordinate system. Objects outside the course do not count toward the goal. The camera, lamps and moving scenery follow the runner after the ordinary fixed updates, independent of object order. Start a fresh run after changing the route. The checked-in replay and contact test target the original course and Mica's boot geometry.

## Verify the sample

For the full local check, add the extracted native SDK, CMake, Visual Studio C++ x64 tools, FFmpeg and Vulkan validation layers. Use a short fresh output path. The default checks include a short capture. Add -Record to include the full 1080p take. Use -CompareReferenceImages only on a matching GPU, driver and font installation. A process restart resets renderer history, so direct and resumed captures each have their own reference.

```powershell
.\Verify.ps1 -Runtime $kit -NativeKit D:\Kits\Native -OutputDirectory D:\Runs\Starline -Record
```

Verification exports twice, compares all files and opens the ZIP in an isolated folder. It compares headless simulation, both MCP hosts, saved games, pose contacts, game UI, replay and audio. The save and undo test edits a disposable copy. The output includes Starline-Editable.zip, Candidate\Starline-Windows-x64.zip, Course.json, Stages.csv and per-stage logs. The heavy recording is separate from both ZIP files.

The managed simulation check uses blocking garbage collection so a background collection cannot change the measured thread allocation count during a callback. It requires zero callback bytes, including after each restore. Studio and the exported player keep their normal runtime settings. Use the player runs for performance comparisons.

Course.json includes cold and warm frame timings. StationFilm.json and the optional Film.json in the results directory report recording duration, peak working set and commit, raw pixel storage and PNG bytes. Those process measurements include the game and renderer. The Film.json inside each take is the playback manifest and contains no machine timings.
