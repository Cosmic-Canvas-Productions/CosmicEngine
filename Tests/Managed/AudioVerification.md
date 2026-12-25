# Audio regression checks

The managed checks use game-clock mixing. Run them after building the matching Windows native and managed projects, including Studio and its check applications. Use a fresh output directory for each run. The optional physics module enables an extra moving-vehicle occlusion test.

```powershell
$managed = & .\Tools\Build\Path.ps1 Managed
$bin = Join-Path $managed 'bin'
$run = Join-Path $managed ('Audio-' + [Guid]::NewGuid().ToString('N'))
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --sound-scale-checks "$run\Storage"
dotnet "$bin\Cosmic.StudioChecks\release\Cosmic.StudioChecks.dll" --audio-bank-checks "$run\Authoring"
dotnet "$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.dll" --audio-project "$run\Desktop"
```

- **Storage** cooks 257 short dialogue entries and 288 MiB of silent stereo PCM, verifies the resident and mapped budgets, travels to a second level with the long clip playing and restores a checkpoint after the loop wraps. Allow about 435 MiB of scratch space.
- **Authoring** checks live installation and replacement, 260 clips, sorted and retired IDs, typed script dependencies, prefab remapping, checkpoint compatibility, concurrent edits, rollback and export freshness.
- **Desktop** runs on an isolated Windows test desktop. It searches a 257-clip review, cancels it, installs a verified package WAVE through the Studio manager, checks the Sounds browser and Inspector, then updates the same project through an independent MCP client. The test stores interface captures and a protocol trace in its output directory.

`Tools/BuildManaged.ps1` runs `--sound-checks` for ownership, sample and checkpoint parity, travel, channel reuse, spatial projection and pooled objects. To rerun it with an existing QA fixture, pass `--sound-checks "$run\Mix" --fixtures "$fixtures"` where `$fixtures` contains the reference `Lead.wav` and `Chimes.wav`. The [sound guide](../../Documentation/AudioGames.md) is exercised by `Tools/TestAudioProject.ps1` with `-Runtime $managed -OutputDirectory "$run\Guide"`. Use the same existing fixture with `-FixtureDirectory $fixtures`.

For the separate game dependency and diagnostics suite, run `Tools/TestRuntimeContracts.ps1` with the matching Tools and Player executables and `-Render`. The test includes a mapped silent bank, a missing sound, loose and exported startup diagnostics, and private dependencies.
