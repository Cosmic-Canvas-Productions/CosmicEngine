using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    internal static void Require(bool value, string message)
    {
        if (!value) throw new InvalidOperationException(message);
    }

    private static void Reject(Action operation, string message)
    {
        try { operation(); }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or ModelContextProtocol.McpException)
        {
            if (e.Message.Contains(message,StringComparison.OrdinalIgnoreCase)) return;
            throw new InvalidOperationException($"Expected '{message}' and got '{e.Message}'", e);
        }
        throw new InvalidOperationException($"Expected rejection for '{message}'");
    }

    [STAThread]
    public static int Main(string[] args)=>Cosmic.TestAssets.CheckDesktop.Run(()=>Check(args));
    private static int Check(string[] args)
    {
        try
        {
            if (args is ["--pair",..var pairArgs]) return Pair(pairArgs);
            if (args is ["--foundation-clocks",var clockRoot,var clockBin,var clockOutput,var clockCycles])
            {
                FoundationClocks(Path.GetFullPath(clockRoot),Path.GetFullPath(clockBin),Path.GetFullPath(clockOutput),
                    int.Parse(clockCycles,System.Globalization.CultureInfo.InvariantCulture));
                return 0;
            }
            if (args is ["--cancel-startup",var cancelOutput,var cancelCache])
            {
                CloseDuringStartup(Path.GetFullPath(cancelOutput),Path.GetFullPath(cancelCache));
                return 0;
            }
            if (args is ["--startup",var launchRoot,var launchBin,var launchOutput,
                "shared" or "isolated" or "faults"])
            {
                Startup(Path.GetFullPath(launchRoot),Path.GetFullPath(launchBin),Path.GetFullPath(launchOutput),
                    args[4]=="isolated",args[4]=="faults").GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--roundtrip" or "--transport-races",var kitRoot,var kitBin,var studioHost,var folderPath,var trials])
            {
                Transport(Path.GetFullPath(kitRoot),Path.GetFullPath(kitBin),Path.GetFullPath(studioHost),
                    Path.GetFullPath(folderPath),int.Parse(trials,System.Globalization.CultureInfo.InvariantCulture),
                    args[0]=="--transport-races")
                    .GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--readers",var sourceRoot,var outputBin])
            {
                ReaderTest(Path.GetFullPath(sourceRoot),Path.GetFullPath(outputBin));
                return 0;
            }
            if (args is ["--draft-host",var hostRoot,var hostBin,var hostOutput])
                return DraftHost(hostRoot,hostBin,hostOutput);
            if (args is ["--drafts",var draftRoot,var draftBin,var draftOutput])
            {
                TestDrafts(Path.GetFullPath(draftRoot),Path.GetFullPath(draftBin),Path.GetFullPath(draftOutput))
                    .GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--timing-studio" or "--timing-host",var timeRoot,var timeBin,var timeOutput,var timeCache])
            {
                if (args[0]=="--timing-host") return TimingHost(timeRoot,timeBin,timeOutput,timeCache);
                TimingStudio(Path.GetFullPath(timeRoot),Path.GetFullPath(timeBin),
                    Path.GetFullPath(timeOutput),Path.GetFullPath(timeCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--route-kit",var routeReader,var routeWriter,var routeKitOutput])
            {
                RouteAgent(null,Path.GetFullPath(routeKitOutput),null,Path.GetFullPath(routeReader),
                    Path.GetFullPath(routeWriter)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--level-project-kit",var levelReader,var levelWriter,var levelKitOutput])
            {
                ProjectLevelAgent(null,Path.GetFullPath(levelKitOutput),null,Path.GetFullPath(levelReader),
                    Path.GetFullPath(levelWriter)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--level-project-agent",var levelEntry,var agentLevelsOutput,var agentLevelsCache])
            {
                ProjectLevelAgent(Path.GetFullPath(levelEntry),Path.GetFullPath(agentLevelsOutput),
                    Path.GetFullPath(agentLevelsCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--workspace-levels",var workspaceLevels])
            {
                TestLevelWorkspace(Path.GetFullPath(workspaceLevels)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--route-agent",var routeEntry,var routeOutput,var routeCache])
            {
                RouteAgent(Path.GetFullPath(routeEntry),Path.GetFullPath(routeOutput),
                    Path.GetFullPath(routeCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--game-progress-editor",var progressOutput,var progressCache])
            {
                EditorTest(Path.GetFullPath(progressOutput),Path.GetFullPath(progressCache),progress:true);
                return 0;
            }
            if (args is ["--level-editor",var levelEditOutput,var levelEditCache])
            {
                EditorTest(Path.GetFullPath(levelEditOutput),Path.GetFullPath(levelEditCache),levels:true);
                return 0;
            }
            if (args is ["--level-panel",var levelOutput,var levelCache])
            {
                LevelPanel(Path.GetFullPath(levelOutput),Path.GetFullPath(levelCache));
                return 0;
            }
            if (args is ["--display-panel" or "--pool-panel",var visibilityOutput,var visibilityCache])
            {
                DisplayPanel(Path.GetFullPath(visibilityOutput),Path.GetFullPath(visibilityCache),args[0]=="--pool-panel");
                return 0;
            }
            if (args is ["--query-panel" or "--path-panel",var queryRoot,var queryBin,var queryOutput,var queryCache])
            {
                ProbePanel(Path.GetFullPath(queryRoot),Path.GetFullPath(queryBin),
                    Path.GetFullPath(queryOutput),Path.GetFullPath(queryCache),args[0]=="--path-panel");
                return 0;
            }
            if (args is ["--body-editor",var bodyRoot,var bodyOutput,var bodyCache])
            {
                BodyEditorTest(Path.GetFullPath(bodyRoot),Path.GetFullPath(bodyOutput),Path.GetFullPath(bodyCache));
                return 0;
            }
            if (args is ["--inspector",var inspectRoot,var inspectBin])
            {
                InspectValues(Path.GetFullPath(inspectRoot),Path.GetFullPath(inspectBin));
                return 0;
            }
            if (args is ["--png"]) { PngTest(); return 0; }
            if (args is ["--compare-png",var earlier,var later])
            {
                CompareViewport(earlier,later);
                return 0;
            }
            if (args is ["--handles"]) { HandlesTest(); return 0; }
            if (args is ["--launch-feedback",var feedbackFolder]) { LaunchFeedback(Path.GetFullPath(feedbackFolder)); return 0; }
            if (args is ["--bursts" or "--burst-view" or "--burst-arrival",var burstRoot, var runFolder, var extras, var cycles])
            {
                BurstStudy(burstRoot,runFolder,int.Parse(extras),int.Parse(cycles),args[0]!="--bursts",args[0]=="--burst-arrival");
                return 0;
            }
            if (args is ["--membership",var branchOutput,var objects,var triesPerScene])
            {
                StructureStudy(Path.GetFullPath(branchOutput),
                    int.Parse(objects,System.Globalization.CultureInfo.InvariantCulture),
                    int.Parse(triesPerScene,System.Globalization.CultureInfo.InvariantCulture));
                return 0;
            }
            if (args is ["--highline",var highlineTool,var highlineFolder,var highlineCache])
            {
                HighlineAgent(Path.GetFullPath(highlineFolder),Path.GetFullPath(highlineTool),
                    Path.GetFullPath(highlineCache),null).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--highline-kit",var highlineConfig,var kitHighline])
            {
                HighlineAgent(Path.GetFullPath(kitHighline),null,null,Path.GetFullPath(highlineConfig)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--moonwake",var moonwakeTool,var moonwakeFolder,var moonwakeCache])
            {
                MoonwakeAgent(Path.GetFullPath(moonwakeFolder),Path.GetFullPath(moonwakeTool),
                    Path.GetFullPath(moonwakeCache),null).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--moonwake-kit",var moonwakeConfig,var kitMoonwake])
            {
                MoonwakeAgent(Path.GetFullPath(kitMoonwake),null,null,Path.GetFullPath(moonwakeConfig)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--balance",var balanceTool,var balanceFolder,var balanceCache])
            {
                BalanceAgent(Path.GetFullPath(balanceFolder),Path.GetFullPath(balanceTool),
                    Path.GetFullPath(balanceCache),null).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--balance-kit",var balanceConfig,var kitBalance])
            {
                BalanceAgent(Path.GetFullPath(kitBalance),null,null,Path.GetFullPath(balanceConfig)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--checkpoint-agent",var saveTool,var saveOutput,var saveCache])
            {
                CheckpointAgent(Path.GetFullPath(saveOutput),Path.GetFullPath(saveTool),
                    Path.GetFullPath(saveCache),null,null).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--checkpoint-kit",var writeConfig,var readConfig,var saveFolder])
            {
                CheckpointAgent(Path.GetFullPath(saveFolder),null,null,Path.GetFullPath(writeConfig),
                    Path.GetFullPath(readConfig)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--model-agent",var modelFixture,var modelEntry,var modelOutput,var modelCache])
            {
                ModelAgent(Path.GetFullPath(modelFixture),Path.GetFullPath(modelOutput),Path.GetFullPath(modelEntry),
                    Path.GetFullPath(modelCache),null,null,null).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--model-kit",var importFixture,var importConfig,var listConfig,var modelExportConfig,var modelFolder])
            {
                ModelAgent(Path.GetFullPath(importFixture),Path.GetFullPath(modelFolder),null,null,
                    Path.GetFullPath(importConfig),Path.GetFullPath(listConfig),
                    Path.GetFullPath(modelExportConfig)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--prefab-agent",var libraryTool,var libraryOutput,var libraryCache])
            {
                PrefabAgent(Path.GetFullPath(libraryOutput),Path.GetFullPath(libraryTool),
                    Path.GetFullPath(libraryCache),null,null).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--prefab-kit",var libraryConfig,var browseConfig,var libraryFolder])
            {
                PrefabAgent(Path.GetFullPath(libraryFolder),null,null,Path.GetFullPath(libraryConfig),
                    Path.GetFullPath(browseConfig)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--character-route",var stageRoot])
            {
                StageRoute(Path.GetFullPath(stageRoot)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--ui-agent",var uiEntry,var deckProject,var deckRoot,var deckCache])
            {
                UiAgent(Path.GetFullPath(deckRoot),Path.GetFullPath(uiEntry),Path.GetFullPath(deckProject),
                    Path.GetFullPath(deckCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--ui-kit",var readPanel,var publishPanel,var panelKit])
            {
                UiAgent(Path.GetFullPath(panelKit),config:readPanel,exportConfig:publishPanel).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--ui-editor",var panelProject,var panelOutput,var uiTestCache])
            {
                UiEditor(Path.GetFullPath(panelProject),Path.GetFullPath(panelOutput),Path.GetFullPath(uiTestCache));
                return 0;
            }
            if (args is ["--audio-agent",var soundEntry,var soundProject,var audioRoot,var audioCache])
            {
                AudioAgent(Path.GetFullPath(audioRoot),Path.GetFullPath(soundEntry),Path.GetFullPath(soundProject),
                    Path.GetFullPath(audioCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--audio-kit",var readSound,var publishSound,var audioKit])
            {
                AudioAgent(Path.GetFullPath(audioKit),config:readSound,exportConfig:publishSound).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--audio-device",var deviceProject])
            {
                AudioDevice(Path.GetFullPath(deviceProject));
                return 0;
            }
            if (args is ["--audio-editor",var soundsProject,var audioOutput])
            {
                AudioEditor(Path.GetFullPath(soundsProject),Path.GetFullPath(audioOutput));
                return 0;
            }
            if (args is ["--character-dialog",var dialogRoot])
            {
                CharacterEditor(Path.GetFullPath(dialogRoot),null);
                return 0;
            }
            if (args is ["--character-editor",var actorRoot,var actorDirectory])
            {
                CharacterEditor(Path.GetFullPath(actorRoot),Path.GetFullPath(actorDirectory));
                return 0;
            }
            if (args is ["--scenery-dialog",var propRoot])
            {
                CharacterEditor(Path.GetFullPath(propRoot),null,scenery:true);
                return 0;
            }
            if (args is ["--scenery-editor",var mixedRoot,var mixedCache])
            {
                CharacterEditor(Path.GetFullPath(mixedRoot),Path.GetFullPath(mixedCache),scenery:true);
                return 0;
            }
            if (args is ["--mica-dialog",var micaFile,var micaRoot])
            {
                CharacterEditor(Path.GetFullPath(micaRoot),null,Path.GetFullPath(micaFile));
                return 0;
            }
            if (args is ["--mica-editor",var courierFile,var courierRoot,var courierCache])
            {
                CharacterEditor(Path.GetFullPath(courierRoot),Path.GetFullPath(courierCache),Path.GetFullPath(courierFile));
                return 0;
            }
            if (args is ["--character-fixture" or "--scenery-fixture",var characterFolder])
            {
                Require(!Path.Exists(characterFolder),"Choose a new fixture folder");
                Console.WriteLine(Cosmic.TestAssets.CharacterFixture.Write(Path.GetFullPath(characterFolder),args[0]=="--scenery-fixture"));
                return 0;
            }
            if (args is ["--character-agent",var actorTool,var actorOutput,var actorCache])
            {
                CharacterAgent(Path.GetFullPath(actorTool),Path.GetFullPath(actorOutput),
                    Path.GetFullPath(actorCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--character-kit",var actorRead,var actorWrite,var actorFolder])
            {
                CharacterAgent(null,Path.GetFullPath(actorFolder),null,Path.GetFullPath(actorRead),
                    Path.GetFullPath(actorWrite)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--scenery-agent",var harborTool,var harborOutput,var harborCache])
            {
                SceneryAgent(Path.GetFullPath(harborTool),Path.GetFullPath(harborOutput),
                    Path.GetFullPath(harborCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--scenery-kit",var harborRead,var harborWrite,var harborFolder])
            {
                SceneryAgent(null,Path.GetFullPath(harborFolder),null,Path.GetFullPath(harborRead),
                    Path.GetFullPath(harborWrite)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--streaming-editor",var streamRoot,var streamCache])
            {
                StreamingEditor(Path.GetFullPath(streamRoot),Path.GetFullPath(streamCache));
                return 0;
            }
            if (args is ["--streaming-agent",var streamTool,var streamOutput,var streamAgentCache])
            {
                StreamAgent(Path.GetFullPath(streamTool),Path.GetFullPath(streamOutput),
                    Path.GetFullPath(streamAgentCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--streaming-kit",var streamRead,var streamWrite,var streamFolder])
            {
                StreamAgent(null,Path.GetFullPath(streamFolder),null,Path.GetFullPath(streamRead),
                    Path.GetFullPath(streamWrite)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--export-agent",var exportTool,var exportFolder,var exportCache])
            {
                ExportAgent(Path.GetFullPath(exportFolder),Path.GetFullPath(exportTool),
                    Path.GetFullPath(exportCache),null).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--export-kit",var exportConfig,var exportRoot])
            {
                ExportAgent(Path.GetFullPath(exportRoot),null,null,Path.GetFullPath(exportConfig)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--export-tests",var exports])
            {
                TestExport(Path.GetFullPath(exports)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--balance-play",var playFolder])
            {
                BalancePilot(Path.GetFullPath(playFolder)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--project-kit",var projectConfig,var kitOutput,var kitCache])
            {
                KitProject(Path.GetFullPath(projectConfig),Path.GetFullPath(kitOutput),
                    Path.GetFullPath(kitCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--project-agent",var tool,var agentFolder,var agentCache])
            {
                ProjectAgent(Path.GetFullPath(tool),Path.GetFullPath(agentFolder),
                    Path.GetFullPath(agentCache)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--project-editor",var editorFolder,var cacheFolder])
            {
                EditorTest(Path.GetFullPath(editorFolder),Path.GetFullPath(cacheFolder));
                return 0;
            }
            if (args is ["--prefab-editor",var panelFolder,var panelCache])
            {
                EditorTest(Path.GetFullPath(panelFolder),Path.GetFullPath(panelCache),prefabs:true);
                return 0;
            }
            if (args is ["--prefab-costs",var studyPath,var samples] && int.TryParse(samples,out int placements))
            {
                PrefabStudy(Path.GetFullPath(studyPath),placements).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--model-library",var libraryArt,var libraryTarget,var libraryCacheDir])
            {
                ModelEditor(Path.GetFullPath(libraryArt),Path.GetFullPath(libraryTarget),Path.GetFullPath(libraryCacheDir),library:true);
                return 0;
            }
            if (args is ["--model-editor",var inputModel,var createdFolder,var createdCache])
            {
                ModelEditor(Path.GetFullPath(inputModel),Path.GetFullPath(createdFolder),Path.GetFullPath(createdCache));
                return 0;
            }
            if (args is ["--model-project",var art,var destination])
            {
                TestModelProject(Path.GetFullPath(art),Path.GetFullPath(destination)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--prefab-project",var prefabFolder])
            {
                PrefabProject(Path.GetFullPath(prefabFolder)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--projects",var projectFolder])
            {
                ProjectTest(Path.GetFullPath(projectFolder)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--storage",var directory]) { StorageTest(directory); return 0; }
            if (args is ["--recovery-child",var recoveryRoot]) { RecoveryChild(recoveryRoot); return 1; }
            if (args is ["--recovery",var recoveryBin,var recoveryTest])
            {
                RecoveryTest(Path.GetFullPath(recoveryBin),Path.GetFullPath(recoveryTest));
                return 0;
            }
            if (args is ["--frames",var basePath,var binaries,var folder,var projectName,var frames])
            {
                StudyFrames(Path.GetFullPath(basePath),Path.GetFullPath(binaries),Path.GetFullPath(folder),
                    projectName,int.Parse(frames,System.Globalization.CultureInfo.InvariantCulture));
                return 0;
            }
            if (args is ["--poll",var scene,var rounds])
            {
                PollingTest(scene,int.Parse(rounds,System.Globalization.CultureInfo.InvariantCulture));
                return 0;
            }
            if (args is ["--close-child",var a,var b,var c])
                return CloseChild(a,b,c);
            if (args is ["--shutdown",var code,var runtime,var probe])
            {
                Shutdown(Path.GetFullPath(code),Path.GetFullPath(runtime),Path.GetFullPath(probe)).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--ranges",var changes]) { RangeChecks(changes); return 0; }
            if (args is ["--id-index" or "--id-index-reverse",var idOutput,var idCount])
            {
                CheckIndex(idOutput,int.Parse(idCount,System.Globalization.CultureInfo.InvariantCulture),
                           args[0]=="--id-index-reverse");
                return 0;
            }
            if (args is ["--outline-changes",var changed]) { OutlineChanges(changed); return 0; }
            if (args is ["--outline",var dest,var nodes])
            {
                OutlineStudy(Path.GetFullPath(dest),int.Parse(nodes,System.Globalization.CultureInfo.InvariantCulture));
                return 0;
            }
            if (args is ["--agent",var home,var host,var scratch,var game])
            {
                Agent(Path.GetFullPath(home),Path.GetFullPath(host),Path.GetFullPath(scratch),game).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--kit",var config,var review,var title])
            {
                AgentKit(Path.GetFullPath(config),Path.GetFullPath(review),title).GetAwaiter().GetResult();
                return 0;
            }
            if (args is ["--tree-costs",var treeSource,var costDir,var tries])
            {
                TreeStudy(Path.GetFullPath(treeSource),Path.GetFullPath(costDir),
                    int.Parse(tries,System.Globalization.CultureInfo.InvariantCulture));
                return 0;
            }
            if (args is ["--document-costs",var site,var sourceFile,var report,var repeats])
            {
                DocumentStudy(Path.GetFullPath(site),Path.GetFullPath(sourceFile),Path.GetFullPath(report),
                    int.Parse(repeats,System.Globalization.CultureInfo.InvariantCulture));
                return 0;
            }
            if (args is ["--documents",var filesRoot,var filesBin,var filesOutput])
            {
                Documents(Path.GetFullPath(filesRoot),Path.GetFullPath(filesBin),Path.GetFullPath(filesOutput));
                return 0;
            }
            if (args is ["--shell",var work,var app,var path])
            {
                ShellTest(Path.GetFullPath(work),Path.GetFullPath(app),Path.GetFullPath(path));
                return 0;
            }
            if (args is ["--view",var root,var bin,var output])
            {
                View(Path.GetFullPath(root),Path.GetFullPath(bin),Path.GetFullPath(output));
                return 0;
            }
            if (args.Length != 3 || args[0] != "--clock") throw new ArgumentException("Supply --clock followed by project and bin directories");
            Clock(Path.GetFullPath(args[1]),Path.GetFullPath(args[2]));
            return 0;
        }
        catch (Exception error)
        {
            Console.Error.WriteLine(error);
            return 1;
        }
    }

    // Keep the 100,000-call loop in one compiled method. A tier change between
    // iterations can charge runtime setup to this thread inside the byte count.
    [MethodImpl(MethodImplOptions.NoInlining | MethodImplOptions.AggressiveOptimization)]
    private static void MeasurePlayClock(PlayClock clock)
    {
        const int count = 100_000;
        ulong ticks = 0;
        long bytes = GC.GetAllocatedBytesForCurrentThread();
        for (int i = 0; i < count; ++i)
        {
            clock.Key(4,(i & 1) != 0);
            ticks += clock.Plan(15_000_000).Count;
        }
        bytes = GC.GetAllocatedBytesForCurrentThread()-bytes;
        Console.WriteLine($"Studio clock ticks={ticks} calls={count} managedBytes={bytes}");
        Require(ticks == 180_000 && bytes == 0,"Clock phase drift or allocation");
    }

    private static void Clock(string root, string bin)
    {
        var notices=new NoticeList();
        int changes=0, messages=0;
        notices.CollectionChanged+=(_,_)=>++changes;
        foreach (var size in new[]{0,1,2,63,255,1,256,257,65,2,0,512})
        {
            changes=0;
            var group=new Notice[size];
            for (int i=0;i<size;i++) group[i]=new Notice("Script",(++messages).ToString(),"",1);
            notices.Append(group);
            Require(notices.Count==Math.Min(messages,256) && changes<=(size>1 ? 1 : size*2),"Console updates were not batched");
            for (int i=0;i<notices.Count;i++)
                Require(notices[i].Summary==(messages-notices.Count+i+1).ToString(),"Lost the order of the console history");
        }
        Console.WriteLine($"Studio console retained the newest 256 of {messages} messages");
        var path = Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        using var source = new ScriptSource(path);
        string scene = Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        var catalog = Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        using var project = source.Open(scene,catalog,null);
        var tools = new SceneTools(project,null,null,project.Actions,null,source);
        var actions = tools.Controls;
        using (var changed = new AutoResetEvent(false))
        foreach (var request in new[] { true, false })
        {
            using var deadline=new PlayDeadline(changed,request);
            for (int i=0;i<32;++i) { changed.Set(); deadline.Wait(1_000_000); }
            long beforeInterrupts=GC.GetAllocatedBytesForCurrentThread();
            for (int i=0;i<2000;++i) { changed.Set(); deadline.Wait(1_000_000); }
            long used=GC.GetAllocatedBytesForCurrentThread()-beforeInterrupts;
            Require(!changed.WaitOne(0),"Missed clock control");
            deadline.Wait(250_000);
            Console.WriteLine($"Studio timed wake requested={request} highResolution={deadline.HighResolution} interruptBytes={used}");
            Require(used==0,"Clock interrupt allocated");
        }
        using (var clock = new PlayClock(actions))
        {
            Reject(() => clock.Plan(-1),"elapsed");
            clock.Key(44,true);
            clock.Key(512,true);
            clock.Key(44,false);
            clock.Key(7,true);
            Require(clock.Plan(0)==new Batch(0,0,8_333_334,default),"First deadline was too early");
            Require(clock.Plan(8_333_333)==new Batch(0,0,1,default),"Rounded up the 120 Hz boundary");
            var next = clock.Plan(1);
            Require(next.Count == 1 && next.WaitNanoseconds==8_333_333 &&
                next.Sample == new TickInput(Vector2.UnitX,new(1)),"Overlapping holds or next deadline");
            clock.Key(512,false);
            clock.Key(21,true);
            clock.Key(21,false);
            clock.Key(4,true);
            next = clock.Plan(25_000_000);
            Require(next.Count == 3 && next.Sample == new TickInput(default,new(0,2)),"Between-frame tap or opposed keys");
            clock.Key(44,true);
            clock.Key(44,false);
            clock.Cancel();
            next = clock.Plan(1_000_000_000);
            Require(next.Count == 12 && next.Dropped == 108 && next.Sample == default,"Bound or focus cancellation");
            MeasurePlayClock(clock);
        }

        using var stream = new PlayStream(project,tools);
        var before = tools.Status();
        var play = tools.Play(before.Revision);
        Require(!stream.Running && play.Tick == "0","Agent unexpectedly started real-time simulation");
        Reject(() => stream.Resume(before.Revision),"Play changed");
        stream.Resume(play.Revision);
        stream.Key(7,true);
        stream.Advance(100_000_000);
        stream.Pause();
        var first = project.State.Revision;
        var digest = project.WorldDigest(first);
        Require(first.Tick == 12,"Studio did not advance 12 ticks");
        stream.Advance(100_000_000);
        Require(project.State.Revision == first,"Pause applied late");
        var step = tools.Step(tools.Status().Revision);
        stream.Resume(step.Revision);
        var stepped = tools.Step(step.Revision,2);
        stream.Advance(100_000_000);
        Require(!stream.Running && tools.Status() == stepped && stepped.Tick == "15","Studio raced an agent step");
        stream.Resume(stepped.Revision);
        var start = tools.Play(tools.Stop(stepped.Revision).Revision);
        stream.Advance(100_000_000);
        Require(!stream.Running && tools.Status() == start,"Old stream advanced an unrelated play session");
        var second = tools.Step(start.Revision,12,1);
        Require(project.WorldDigest(project.State.Revision) == digest,"Agent and human reached different poses");
        var restored = tools.Stop(second.Revision);
        Require(!restored.Playing && restored.Tick == "0" && restored.Selection == before.Selection,"Play did not restore the editor");

        using var player = new RealTimePlayer(project,tools,error => Console.Error.WriteLine(error));
        for (int i = 0; i < 32; ++i)
        {
            var state = tools.Play(tools.Status().Revision);
            player.Resume(state.Revision);
            player.Stream.Key(7,true);
            Require(SpinWait.SpinUntil(() => project.State.Revision.Tick >= 2,5000),"Studio clock thread stalled");
            lock (tools.Commands)
            {
                var old = tools.Status();
                tools.Step(old.Revision);
                Reject(() => tools.Stop(old.Revision),"Stale");
            }
            Require(SpinWait.SpinUntil(() => !player.Stream.Running,5000),"Agent step lost a race");
            tools.Stop(tools.Status().Revision);
        }
        Console.WriteLine($"Studio play and agent clocks agree, world={digest:x16} contestedPlays=32");
    }
}
