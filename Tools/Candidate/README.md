# Cosmic Engine · Starline review

Local Windows x64 release candidate. The [manifest](Manifest.json) records the engine version, exact Studio content ID, source revision, scripting API hash and archive contents. Keep this folder together in a short, writable path. Use the .NET 10 Desktop Runtime for the game, the .NET 10 SDK for Studio and a Vulkan 1.3 GPU. These files are for internal review. Keep the candidate separate from older installations and exports.

## Play

Run [Play Starline.cmd](Play%20Starline.cmd). This launcher keeps progress in **UserData\Saves** beside this guide. Starting Games\Starline\Play.exe directly can use the normal Starline save location. The project keeps its original identity.

Press Space or Enter to start, jump or resume. Use A and D or the arrow keys to change lanes. Jump low bars, avoid tall gates and collect 24 stars before the third impact. P pauses, R retries, H returns to the station and M toggles sound. Gamepad and on-screen controls also work.

## Edit

Run [Open Starline.cmd](Open%20Starline.cmd) to start Studio with this trusted sample. It compiles and runs the project's C# code. Only use it with code you trust. Play from the game camera. Stop to return to editing. Save, reopen and use **File → Export game** to build your own player. Keep your work in a separate folder before replacing this candidate.

[Project, replay and recording guide](Projects/Starline/README.md) · [Studio](Studio/Studio.md) · [Game UI](Studio/GameUI.md) · [Recording](Studio/OfflineRecording.md)

The [editable project](Projects/Starline/Game.cosmicproject) retains its original game ID. Keep [Game.cosmicversion](Projects/Starline/Game.cosmicversion) with it. The pin selects the exact [Studio installation](Studio/CosmicStudio.json). From this folder, run the following command to verify the association after moving the candidate. Expect an exact match and permission to proceed with a separate trust decision.

~~~powershell
dotnet .\Studio\bin\Cosmic.Tools\release\Cosmic.Tools.dll --check-compatibility .\Projects\Starline --kit .\Studio --operation edit
~~~

## Connect an MCP client

Run this in PowerShell from the folder containing this guide. The command prints a local configuration using the same editable project and Studio. Generate it again after moving the folder. The default configuration grants no file authoring, level writes, checkpoint access or export rights. Choose additional permissions explicitly when you need them.

~~~powershell
.\Studio\Project.ps1 -Studio -TrustedProject .\Projects\Starline -McpConfig
~~~

## Verify or recover

The [seven ZIP files](Archives/) preserve the original tested distributions. [SHA256SUMS.txt](SHA256SUMS.txt) covers the archives and launchers. [Manifest.json](Manifest.json) lists their contents and build provenance. To start over, extract into a **fresh** directory. Keep the Starline editable ZIP together with this Studio version. Preserve any edits or saves separately. Extract the Studio kit into Studio, the editable ZIP into Projects and the player ZIP into Games.

~~~powershell
Get-Content .\SHA256SUMS.txt | ForEach-Object {
    $expected,$file = $_ -split '  ',2
    if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $expected) { throw "Mismatch in $file" }
}
~~~
