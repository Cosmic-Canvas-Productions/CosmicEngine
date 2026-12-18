# Project and C# authoring checks

The [project walkthrough](Projects.md) uses the Windows Studio kit. The checks here cover a .NET 10 SDK installation on one Windows x64 development PC. They exercise WPF, the compiler, the native host, local storage and an MCP client in separate processes.

## Reproduce the desk fan

The [guide test](../build/core136/logs/fangame1.log) extracted the Studio kit to a fresh folder and ran the PowerShell example from [the project guide](Projects.md#verify-the-game-without-opening-a-window). Each observation ran a new 94-object scene for 120 fixed ticks. Only the copy had an override for field 1.

| Scene | Expected motor angle | Observed |
| --- | ---: | ---: |
| [Default](../build/core136/FanGuide1/Original.json) | 45° | 45.000004° |
| [Saved speed override](../build/core136/FanGuide1/Updated.json) | 90° | 90.00001° |

The [inspector output](../build/core136/FanGuide1/Change.json) records the override, valid range and scene name. The same test sent the generated MCP configuration to a [client](../Tests/Managed/StudioChecks/ProjectAgent.cs) which edited, built and ran the project. Its three images matched the independently packaged game. The two play captures below are both at tick 120 in the original scene. They differ because the client changed C# code.

| Run | Before the script change | After the script change |
| --- | --- | --- |
| Motor after one second | [45°](../build/core136/FanGuide1/ProjectAgent/Original.png) | [105°](../build/core136/FanGuide1/ProjectAgent/Updated.png) |

The image comparison uses original PNG bytes. Screen resolution, desktop latency and compiler time can differ on another machine. [The Windows run](../build/Windows-136/Verification.md) includes a separate extracted kit. The [21-view comparison](../build/core136/WindowsStudio.csv) covers three project images and six views each of Relay, Orbit and Meridian.

## What a successful build means

1. [GameWorkspace](../Tools/Authoring/Projects/GameWorkspace.cs) validates the manifest and project layout. The templates start in a private directory beside the new destination. A final rename publishes a complete project into an unused name.
2. [ProjectCode](../Tools/Authoring/Projects/ProjectCode.cs) checks the selected file against the current source index. Paths and contents, including the project file and engine reference, contribute to the source digest. A cooperating file lease serializes builds and source changes. Other applications can edit the files independently.
3. [ProjectCompiler](../Tools/Authoring/Projects/ProjectCompiler.cs) runs the SDK with an argument list. A new compile uses a fresh directory under `Library/ScriptBuilds` and separate intermediate files. The process has a three-minute deadline. Each redirected stream has a bounded log. Canceling a build requests termination of its compiler process tree.
4. [ProjectBuild](../Tools/Authoring/Projects/ProjectBuild.cs) compares source identity and scene revision before accepting the result. [Script replacement](ScriptReload.md) checks both the authored world and retained history. A manual build failure keeps the last accepted assembly, document, selection and undo state.
5. [BuildCache](../Tools/Authoring/Projects/BuildCache.cs) writes a reference to the accepted bundle after publication. Managed and native dependencies have independent digests. If writing the receipt fails, the current game remains active and a cache warning is returned. An interrupted or damaged cache can force another compilation.

Studio can reopen a trusted project with the last compatible bundle when a fresh compilation fails. If the scene is incompatible or no bundle is available, repair the scripts and build again. Check the build result and active digest instead of assuming that the latest text is running. Custom project imports trigger SDK work on each build. Changes to native dependencies still require a restart.

## Faults and controls

| Exercise | What was verified |
| --- | --- |
| [Project files](../build/core135/logs/auditproject4.log) | Twelve contending writes, UTF-8 with a byte order mark, stale file versions, damaged input, interruption, a modified build cache and syntax and schema errors. The test rebuilt a changed custom import without editing C# source. An unrelated ancestor build file remained isolated. |
| [SDK output](../Tests/Managed/StudioChecks/ProjectTests.cs) | A successful compiler exit producing a different assembly could not adopt an earlier `Game.dll` from the developer’s output folder. Different valid scripts produced different motion. |
| [Source editor](../build/core135/logs/auditeditor3.log) | A conflicting disk edit was rejected. A compiler error could be opened at its source line. A repaired build turned the fan 75° in one second. A new component could be attached, undone and restored. A direct scene save retained a backup. |
| [Project MCP](../build/core135/logs/auditagentproject4.log) | The client exercised explicit permissions, paged Unicode source, a rejected stale write, a bad build, a corrected build, attachment, undo and playback. A custom `Reverse` binding survived both startup and script replacement. |
| [Kit assembly](../Tools/PackageStudio.ps1) | The packaged launcher was tested offscreen. A second project used the Empty template and a third was imported from glTF. The package checks exercise copy permission separately from authoring permission. |

Inspect the [new project form](../build/core136/Build1/ProjectEditor/NewProject.png), [new script form](../build/core136/Build1/ProjectEditor/NewScript.png), [diagnostic location](../build/core136/Build1/ProjectEditor/Diagnostic.png) and [attached behaviour](../build/core136/Build1/ProjectEditor/Attached.png). These captures use the in-memory window layout during tests.

## Trust and limits

- Project code, MSBuild inputs, native libraries and game scripts can execute arbitrary code as the current user. Grant `-AllowProjectAuthoring` only to a trusted local client. The reduced tool set still operates on a trusted running game. It cannot isolate hostile scripts.
- A content digest detects changes. It does not establish who wrote a file. The file lease coordinates cooperating Cosmic processes. Maintain independent project backups, especially when using external editors or file synchronization.
- The [code editor](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/SourceEditor.xaml.cs) uses [AvalonEdit 6.3.1.120](https://www.nuget.org/packages/AvalonEdit/6.3.1.120), pinned through [NuGet](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/packages.lock.json). The kit includes the [license](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/AvalonEdit.txt) from the [upstream revision](https://github.com/icsharpcode/AvalonEdit/blob/862415d51eddc9eac93f462dbc522ffbf929cd52/LICENSE). The local [package signature check](../build/core135/logs/verifyAvalon.log) used offline revocation checks. The gameplay and native projects do not depend on this control.
- The template and its generated files are small test projects. Large solutions, platform-specific SDK targets, unusual analyzers, collaboration on network drives and crash recovery during every possible storage failure still require further testing. See [editor checks](StudioEvidence.md) for runtime and scene measurements.
