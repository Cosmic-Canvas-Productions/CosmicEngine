using System.Diagnostics;
using System.Numerics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Threading;
using Avalonia.VisualTree;
using Cosmic.Studio;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using Reference=Cosmic.Studio.Reference;
using Dispatch=Avalonia.Threading.Dispatcher;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static readonly JsonSerializerOptions Json=new(JsonSerializerDefaults.Web){WriteIndented=true};
    private static void Require(bool expected,string issue)
    {
        if (!expected) throw new InvalidOperationException(issue);
    }
    private static async Task Until(Func<bool> check,string issue,int seconds=45)
    {
        long start=Stopwatch.GetTimestamp();
        while (!check())
        {
            if (Stopwatch.GetElapsedTime(start).TotalSeconds>seconds) throw new TimeoutException(issue);
            await Task.Delay(20);
        }
    }

    [STAThread]
    public static int Main(string[] args)=>Cosmic.TestAssets.CheckDesktop.Run(()=>Check(args),
        separateByDefault:args is ["--edit-host" or "--audio-project-host" or "--particles",..]);
    private static int Check(string[] args)
    {
        try
        {
            if (args is ["--transport",var native,..var inputs])
            {
                var library=NativeLibrary.Load(Path.GetFullPath(native));
                NativeLibrary.SetDllImportResolver(typeof(Checks).Assembly,(name,_,_)=>name=="CosmicTransportProbe" ? library : 0);
                return Program.Launch(inputs,Transport);
            }
            if (args is ["--health",var scanFolder]) return InspectUntrusted(Path.GetFullPath(scanFolder));
            if (args is ["--start-test",var startFolder]) return NewProjectUI(Path.GetFullPath(startFolder));
            if (args is ["--scene-job-pause",var jobFolder]) return PausedJobs(Path.GetFullPath(jobFolder));
            if (args is ["--public-game",var garden,("flat" or "terraces") and var layout])
                return PublicGame(Path.GetFullPath(garden),layout=="terraces");
            if (args is ["--scene-workflows",var flowRepo,var flowFolder,var flowPhase])
                return SceneWorkflows(Path.GetFullPath(flowRepo),Path.GetFullPath(flowFolder),flowPhase);
            if (args is ["--scene-projection",var sceneInput,var providerFlag,var providerPath,var targetId,var flowOutput])
                return SceneProjection(Path.GetFullPath(sceneInput),providerFlag,Path.GetFullPath(providerPath),
                    ulong.Parse(targetId),Path.GetFullPath(flowOutput));
            if (args is ["--launch-project",var launchFolder,var launchIndex])
                return LaunchProject(Path.GetFullPath(launchFolder),int.Parse(launchIndex));
            if (args is ["--launch-home",var homeFolder])
                return LaunchHome(Path.GetFullPath(homeFolder));
            if (args is ["--creator-human" or "--creator-agent",var fixtureRepo,var fixtureOutput,"create",var waves])
            {
                var job=new Crossing(Path.GetFullPath(fixtureRepo),Path.GetFullPath(fixtureOutput),true,Path.GetFullPath(waves));
                return args[0]=="--creator-human" ? CreateViaStudio(job) : CreateViaMcp(job).GetAwaiter().GetResult();
            }
            if (args is ["--creator-human",var humanRepo,var humanOutput,"create"])
                return CreateViaStudio(new Crossing(Path.GetFullPath(humanRepo),Path.GetFullPath(humanOutput),true));
            if (args is ["--creator-human",var reopenRepo,var reopenOutput,"reopen"])
                return ReopenViaStudio(new Crossing(Path.GetFullPath(reopenRepo),Path.GetFullPath(reopenOutput),false));
            if (args is ["--creator-agent",var agentRepoName,var agentFolderName,"create"])
                return CreateViaMcp(new Crossing(Path.GetFullPath(agentRepoName),Path.GetFullPath(agentFolderName),true)).GetAwaiter().GetResult();
            if (args is ["--creator-agent",var agentResumeRepo,var agentResumeFolder,"reopen"])
                return ReopenViaMcp(new Crossing(Path.GetFullPath(agentResumeRepo),Path.GetFullPath(agentResumeFolder),false)).GetAwaiter().GetResult();
            if (args is ["--creator-inventory",var inventoryFolder,("create" or "reopen") and var inventoryPass])
                return InstalledInventory(Path.GetFullPath(inventoryFolder),inventoryPass=="create");
            if (args is ["--compare-creators",var aRun,var bRun,var comparison])
                return MatchCrossings(Path.GetFullPath(aRun),Path.GetFullPath(bRun),Path.GetFullPath(comparison));
            if (args is ["--compare-frames",var expectedFrames,var actualFrames,var deltas])
                return CompareFrames(Path.GetFullPath(expectedFrames),Path.GetFullPath(actualFrames),Path.GetFullPath(deltas));
            if (args is ["--upgrade-test",var oldGame,var upgradeFolder])
                return CopyUpgradeUI(Path.GetFullPath(oldGame),Path.GetFullPath(upgradeFolder));
            if (args is ["--profiler-test",var profilerRepo,var profilerFolder])
                return ProfilerTrial(Path.GetFullPath(profilerRepo),Path.GetFullPath(profilerFolder)).GetAwaiter().GetResult();
            if (args is ["--profiler-host",var profilerOut,..var profilerOptions])
                return Program.Launch(profilerOptions,w=>WithProfiler(w,profilerOut));
            if (args is ["--audio-project",var audioFolder])
                return AudioProject(Path.GetFullPath(audioFolder)).GetAwaiter().GetResult();
            if (args is ["--audio-project-host",var audioEvidence,..var audioOptions])
                return Program.Launch(audioOptions,w=>WithAudioManager(w,audioEvidence));
            if (args is ["--profiles-test",var profileRepo,var profileFolder])
                return ProfileTests(Path.GetFullPath(profileRepo),Path.GetFullPath(profileFolder)).GetAwaiter().GetResult();
            if (args is ["--profiles-host",var buildOut,..var buildOptions])
                return Program.Launch(buildOptions,w=>WithBuildProfiles(w,buildOut));
            if (args is ["--source-test",var sourceRoot,var sourceFolder])
                return CodeTests(Path.GetFullPath(sourceRoot),Path.GetFullPath(sourceFolder)).GetAwaiter().GetResult();
            if (args is ["--source-host",var codeOut,..var codeOptions])
                return Program.Launch(codeOptions,w=>WithSource(w,codeOut));
            if (args is ["--recovery-test",var recoverRoot,var recoverOutput,var recoverStep])
                return OrbitRecovery(Path.GetFullPath(recoverRoot),Path.GetFullPath(recoverOutput),recoverStep);
            if (args is ["--portability",var gitRepo,var gitOut])
                return CheckoutTests(Path.GetFullPath(gitRepo),Path.GetFullPath(gitOut)).GetAwaiter().GetResult();
            if (args is ["--git-unborn",var gitEmpty])
                return UnbornRepository(Path.GetFullPath(gitEmpty));
            if (args is ["--checkout-host",var checkout,..var checkoutArgs])
                return Program.Launch(checkoutArgs,w=>WithCheckout(w,checkout));
            if (args is ["--feature",var fRepo,var fOut,var fPass])
                return FeatureTests(Path.GetFullPath(fRepo),Path.GetFullPath(fOut),fPass).GetAwaiter().GetResult();
            if (args is ["--feature-host",var fEvidence,var fStage,..var fArgs])
                return Program.Launch(fArgs,w=>WithFeature(w,fEvidence,fStage=="package"));
            if (args is ["--pair",..var pairArgs]) return Program.Launch(pairArgs,Pair);
            if (args is ["--lighting",var lightingRepo,var lightingOutput,var lightingMode])
                return LightingTests(Path.GetFullPath(lightingRepo),Path.GetFullPath(lightingOutput),lightingMode);
            if (args is ["--allocations",..var allocationArgs]) return Program.Launch(allocationArgs,AllocationTrials);
            if (args is ["--allocations-tree",var ar,var ao,var ac])
                return InspectorCheck(Path.GetFullPath(ar),Path.GetFullPath(ao),int.Parse(ac),true);
            if (args is ["--lifetime-qhd",var quality,var transitions,var presentations,..var timingArgs])
            {
                var preset=quality switch
                {
                    "High"=>RenderQuality.High, "Performance"=>RenderQuality.Performance,
                    _=>throw new ArgumentException("Expected High or Performance")
                };
                return Program.Launch(timingArgs,w=>Lifetime(w,int.Parse(transitions),int.Parse(presentations),preset));
            }
            if (args is ["--lifetime",var cycles,var frames,..var lifetimeArgs])
                return Program.Launch(lifetimeArgs,w=>Lifetime(w,int.Parse(cycles),int.Parse(frames)));
            if (args is ["--views",..var viewArgs]) return Program.Launch(viewArgs,Views);
            if (args is ["--scene-navigation",..var navArgs]) return Program.Launch(navArgs,SceneNavigation);
            if (args is ["--scene-range",var focusId,..var rangeArgs] && ulong.TryParse(focusId,out ulong selectionId))
                return Program.Launch(rangeArgs,host=>SceneCameraRange(host,selectionId));
            if (args is ["--viewport-paint",..var paintArgs]) return Program.Launch(paintArgs,ViewportPaint);
            if (args is ["--viewport-play-game",..var playViewArgs])
                return Program.Launch(playViewArgs,ViewportPlayGame,
                    session=>session.Tools.SetTrace(session.Tools.ReadTrace(limit:0).Version,true));
            if (args is ["--viewport-model" or "--viewport-model-game" or "--viewport-reimport-game",var modelSlot,..var viewOptions])
                return Program.Launch(viewOptions,w=>ViewportModel(w,uint.Parse(modelSlot),
                    args[0]!="--viewport-model",args[0]=="--viewport-reimport-game"));
            if (args is ["--preview-cache",var cacheDir]) return PreviewCapacity(Path.GetFullPath(cacheDir));
            if (args is ["--reference-gesture",..var pointerArgs]) return Program.Launch(pointerArgs,ReferenceGesture);
            if (args is ["--cadence",..var rateArgs]) return Program.Launch(rateArgs,Cadence);
            if (args is ["--view-timing",var captureOutput]) return ViewTiming(Path.GetFullPath(captureOutput));
            if (args is ["--guide",..var guideArgs]) return Program.Launch(guideArgs,GuideTrial);
            if (args is ["--inspector",var inspectorRepo,var inspectorOutput,var countText])
                return InspectorCheck(Path.GetFullPath(inspectorRepo),Path.GetFullPath(inspectorOutput),int.Parse(countText));
            if (args is ["--content",var contentRepo,var contentOutput])
                return ContentChecks(Path.GetFullPath(contentRepo),Path.GetFullPath(contentOutput));
            if (args is ["--model-roundtrip" or "--model-roundtrip-raster",var modelTemplate,var testFolder,..var inputsForReview] && inputsForReview.Length>0)
            {
                bool rasterReview=args[0]=="--model-roundtrip-raster";
                if (inputsForReview is ["--source-camera",var cameraName,..var cameraInputs] && cameraInputs.Length>0)
                    return ModelRoundTrip(Path.GetFullPath(testFolder),modelTemplate,cameraInputs,rasterReview,cameraName);
                return ModelRoundTrip(Path.GetFullPath(testFolder),modelTemplate,inputsForReview,rasterReview);
            }
            if (args is ["--model-reopen" or "--model-reopen-raster",var existingFolder,"--trust-project"])
                return ModelRoundTrip(Path.GetFullPath(existingFolder),null,[],args[0]=="--model-reopen-raster");
            if (args is ["--specular-graph",var specularFolder,..var specularInput] && specularInput.Length<=1)
                return SpecularGraph(Path.GetFullPath(specularFolder),specularInput.Length==0 ? null : Path.GetFullPath(specularInput[0]));
            if (args is ["--graph-storage" or "--graph-storage-large",var storageFolder])
                return GraphStorageChecks(Path.GetFullPath(storageFolder),args[0]=="--graph-storage-large");
            if (args is ["--physical-editor",var editorFolder])
                return PhysicalEditorChecks(Path.GetFullPath(editorFolder));
            if (args is ["--large-library-drop",var largeLibraryFolder])
                return LargeLibraryDrop(Path.GetFullPath(largeLibraryFolder));
            if (args is ["--variant-drop",var variantsFolder])
                return VariantDrop(Path.GetFullPath(variantsFolder));
            if (args is ["--texture-codecs",var codecsFolder])
                return CompressedImageChecks(Path.GetFullPath(codecsFolder)).GetAwaiter().GetResult();
            if (args is ["--physical-graph-cpu" or "--physical-graph",var physicalFolder])
                return PhysicalGraphChecks(Path.GetFullPath(physicalFolder),args[0]=="--physical-graph").GetAwaiter().GetResult();
            if (args is ["--source-graph-cpu",var graphSourceFolder,..var graphInput] && graphInput.Length<=1)
                return SourceGraphChecks(Path.GetFullPath(graphSourceFolder),graphInput.Length==0 ? null : Path.GetFullPath(graphInput[0]))
                    .GetAwaiter().GetResult();
            if (args is ["--native-detail-cpu" or "--native-detail-raster" or "--native-detail-interlaced",var detailFolder])
                return NativeDetailChecks(Path.GetFullPath(detailFolder),args[0]!="--native-detail-cpu",
                    args[0]=="--native-detail-interlaced")
                    .GetAwaiter().GetResult();
            if (args is ["--library",var libraryOutput])
                return LibraryChecks(Path.GetFullPath(libraryOutput));
            if (args is ["--library",var modelOutput,var fbx])
                return LibraryChecks(Path.GetFullPath(modelOutput),Path.GetFullPath(fbx));
            if (args is ["--world",var worldRepo,var worldOutput,var step])
                return WorldChecks(Path.GetFullPath(worldRepo),Path.GetFullPath(worldOutput),step);
            if (args is ["--debug",var debugRepo,var debugOutput])
                return DebugChecks(Path.GetFullPath(debugRepo),Path.GetFullPath(debugOutput));
            if (args is ["--typed-tuning",var tuningOutput])
                return TypedTuning(Path.GetFullPath(tuningOutput));
            if (args is ["--shader",var texture,var shaderOutput])
                return ShaderTests(Path.GetFullPath(texture),Path.GetFullPath(shaderOutput)).GetAwaiter().GetResult();
            if (args is ["--graph-scale",var targetFolder,var textureSide])
                return GraphScaleChecks(Path.GetFullPath(targetFolder),int.Parse(textureSide));
            if (args is ["--asset-previews",var previews])
                return AssetPreviews(Path.GetFullPath(previews));
            if (args is ["--materials",var matRepo,var matOutput,var matPass])
                return MaterialTests(Path.GetFullPath(matRepo),Path.GetFullPath(matOutput),matPass);
            if (args is ["--timeline",var animRepo,var animOutput,var animPass])
                return TimelineTests(Path.GetFullPath(animRepo),Path.GetFullPath(animOutput),animPass);
            if (args is ["--timeline-save-checks",var checkpointFolder])
                return TimelineSaveChecks(Path.GetFullPath(checkpointFolder));
            if (args is ["--light-check",var lightFolder,var lightOutput,var expectedLights])
                return LightingCheck(lightFolder,lightOutput,expectedLights);
            if (args is ["--artwork-check",var projectFolder,var revisionFile,var evidenceFolder])
                return ArtworkChecks(projectFolder,revisionFile,evidenceFolder);
            if (args is ["--pooled-timeline",var cueFolder])
                return PooledTimeline(Path.GetFullPath(cueFolder));
            if (args is ["--particles",var particleOutput])
                return ParticleChecks(Path.GetFullPath(particleOutput));
            if (args is ["--graphics-assembly",var graphicsOutput,var backend])
                return GraphicsTests(Path.GetFullPath(graphicsOutput),backend);
            if (args is ["--physics-assembly",var assemblyOutput])
                return PhysicsAssemblyTests(Path.GetFullPath(assemblyOutput));
            if (args is ["--physics",var physRepo,var physOutput,var physPass])
                return PhysicsTests(Path.GetFullPath(physRepo),Path.GetFullPath(physOutput),physPass);
            if (args is ["--designer",var uiRoot,var designOutput,var screenPass])
                return DesignerTests(Path.GetFullPath(uiRoot),Path.GetFullPath(designOutput),screenPass);
            if (args is ["--overlay",var editorPng,var playerPng,var resultFile])
                return CompareScreen(editorPng,playerPng,resultFile);
            if (args is ["--dock",..var dockArgs]) return Program.Launch(dockArgs,DockTrial);
            if (args is ["--ui",var uiRepo,var uiOutput])
                return Portable(Path.GetFullPath(uiRepo),Path.GetFullPath(uiOutput));
            if (args is ["--control-input",var inputRepo,var inputFolder])
                return ControlInput(Path.GetFullPath(inputRepo),Path.GetFullPath(inputFolder));
            if (args is ["--effective-controls",var effectiveFolder])
                return EffectiveControls(Path.GetFullPath(effectiveFolder));
            if (args is ["--workspace",var wsRepo,var wsOutput,var pass])
                return WorkspaceTest(Path.GetFullPath(wsRepo),Path.GetFullPath(wsOutput),pass);
            if (args is ["--tools",var toolRepo,var toolOutput,var stage])
                return EditorLifecycle(Path.GetFullPath(toolRepo),Path.GetFullPath(toolOutput),stage);
            if (args is ["--extensions",var extRepo,var extOutput,var mode])
                return Extensions(Path.GetFullPath(extRepo),Path.GetFullPath(extOutput),mode);
            if (args is ["--editor-authoring",var editorRepo,var editorOutput])
                return EditorAuthoring(Path.GetFullPath(editorRepo),Path.GetFullPath(editorOutput));
            if (args is ["--model-drop",var dropRepo,var dropOutput,var dropObj,..var dropExtra] && dropExtra.Length<=1)
                return ModelDrop(Path.GetFullPath(dropRepo),Path.GetFullPath(dropOutput),Path.GetFullPath(dropObj),
                    dropExtra.Length==0 ? null : Path.GetFullPath(dropExtra[0]));
            if (args is ["--model-reimport",var reimportRepo,var reimportOutput,var reimportObj,var reimportFbx])
                return ModelReimport(Path.GetFullPath(reimportRepo),Path.GetFullPath(reimportOutput),Path.GetFullPath(reimportObj),
                    Path.GetFullPath(reimportFbx));
            if (args is ["--pose-lifetime",var poseLifetime])
                return PoseLifetime(Path.GetFullPath(poseLifetime));
            if (args is ["--morph-drop",var shapeFolder])
                return MorphDrop(Path.GetFullPath(shapeFolder));
            if (args is ["--morph-pose",var morphFolder])
                return MorphPose(Path.GetFullPath(morphFolder));
            if (args is ["--pose-extension",var extendedFolder])
                return ExtendedPose(Path.GetFullPath(extendedFolder));
            if (args is ["--timeline-editor-sources",var editorSourceFolder])
                return TimelineSourceTests.Editor(Path.GetFullPath(editorSourceFolder));
            if (args is ["--timeline-sources",var timelineSourceFolder])
                return TimelineSourceTests.Run(Path.GetFullPath(timelineSourceFolder));
            if (args is ["--controller-models",var controllerFolder])
                return ControllerTests.Run(Path.GetFullPath(controllerFolder));
            if (args is ["--image-light-drop",var imageLightFolder])
                return ImageLightDrop(Path.GetFullPath(imageLightFolder));
            if (args is ["--controller-drop",var controllerDropFolder])
                return ControllerTests.Editor(Path.GetFullPath(controllerDropFolder));
            if (args is ["--animated-drop",var animatedFolder,..var animatedFbx] && animatedFbx.Length<=1)
                return AnimatedDrop(Path.GetFullPath(animatedFolder),animatedFbx.SingleOrDefault());
            if (args is ["--model-decoder",var decoderRepo,var decoderOutput])
                return DecoderBrowser(Path.GetFullPath(decoderRepo),Path.GetFullPath(decoderOutput));
            if (args is ["--selection-edit",var selectionRepo,var selectionOutput])
                return SelectionEdits(Path.GetFullPath(selectionRepo),Path.GetFullPath(selectionOutput));
            if (args is ["--packages",var pkgRepo,var pkgOutput])
                return Packages(Path.GetFullPath(pkgRepo),Path.GetFullPath(pkgOutput)).GetAwaiter().GetResult();
            if (args is ["--isolation",var restricted,var count])
                return IsolationTest(Path.GetFullPath(restricted),int.Parse(count)).GetAwaiter().GetResult();
            if (args is ["--package-studio",var repos,var packageWork])
                return PackageStudio(Path.GetFullPath(repos),Path.GetFullPath(packageWork)).GetAwaiter().GetResult();
            if (args is ["--package-host",var context,..var pkgOptions])
                return Program.Launch(pkgOptions,w=>WithPackages(w,context));
            if (args is ["--agent",var agentRepo,var agentDir])
                return AgentWorkflow(Path.GetFullPath(agentRepo),Path.GetFullPath(agentDir)).GetAwaiter().GetResult();
            if (args is ["--agent-load",var loadRepo,var loadDir])
                return AgentLoad(Path.GetFullPath(loadRepo),Path.GetFullPath(loadDir)).GetAwaiter().GetResult();
            if (args is ["--load-host",var loadPath,..var loadOptions])
                return Program.Launch(loadOptions,w=>WatchAgentLoad(w,loadPath));
            if (args is ["--agent-host",var testPath,..var agentOptions])
                return Program.Launch(agentOptions,w=>WithAgent(w,testPath));
            if (args is ["--agent-limited",..var readOptions]) return Program.Launch(readOptions);
            if (args is ["--edit",var repo,var output])
                return Exercise(Path.GetFullPath(repo),Path.GetFullPath(output)).GetAwaiter().GetResult();
            if (args is ["--edit-host",var folder,..var launch])
                return Program.Launch(launch,w=>Edit(w,folder));
            throw new ArgumentException("Expected --edit REPOSITORY NEW_OUTPUT");
        }
        catch (Exception e) {Console.Error.WriteLine(e);return 1;}
    }

    private static string NewMeridian(string repo,string output)
    {
        string game=Path.Combine(output,"Meridian");
        var source=Path.Combine(repo,"Samples","Games","Meridian");
        foreach (var name in new[]{"Scenes","Scripts","Assets","API","Editor"}) Directory.CreateDirectory(Path.Combine(game,name));
        foreach (var file in Directory.EnumerateFiles(Path.Combine(source,"Assets"),"*",SearchOption.AllDirectories))
        {
            var target=Path.Combine(game,Path.GetRelativePath(source,file));
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            File.Copy(file,target);
        }
        File.Copy(Path.Combine(repo,"Templates","Game.csproj.in"),Path.Combine(game,"Game.csproj"));
        File.Copy(Path.Combine(source,"Meridian.cs"),Path.Combine(game,"Scripts","Meridian.cs"));
        File.Copy(typeof(Project).Assembly.Location,Path.Combine(game,"API","Cosmic.dll"));
        File.WriteAllText(Path.Combine(game,"Game.cosmicproject"),JsonSerializer.Serialize(new
            {cosmicProject=1,id=Guid.NewGuid(),name="Meridian",content="library"},Json));
        return game;
    }

    private static async Task<int> Exercise(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh exercise directory.");
        Directory.CreateDirectory(output);
        var game=NewMeridian(repo,output);
        var folder=Path.Combine(output,"Evidence");
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(4));
        var cancel=limit.Token;
        var errors=new List<string>();
        var launch=new StdioClientTransport(new()
        {
            Name="Avalonia first edit",Command="dotnet",Arguments=[Assembly.GetExecutingAssembly().Location,
                "--edit-host",folder,"--project",game,"--trust-project","--raster","--cache",
                Path.Combine(output,"Cache"),"--check",folder,"--stdio","--allow-project-copies"],
            StandardErrorLines=line=>{lock(errors) {errors.Add(line);Console.Error.WriteLine(line);}}
        });
        try
        {
            await using var agent=await McpClient.CreateAsync(launch,cancellationToken:cancel);
            var events=new List<object>();
            async Task<JsonElement> Call(string name,Dictionary<string,object?>? args=null,bool reject=false)
            {
                var reply=await agent.CallToolAsync(name,args,cancellationToken:cancel);
                string text=string.Join(" ",reply.Content.OfType<TextContentBlock>().Select(t=>t.Text));
                Require((reply.IsError==true)==reject,name+" "+text);
                events.Add(new{name,args,error=reply.IsError==true,data=reply.StructuredContent});
                return reply.StructuredContent ?? default;
            }
            await Until(()=>File.Exists(Path.Combine(folder,"Draft.ready")) ||
                File.Exists(Path.Combine(folder,"Failure.txt")),"The UI did not reach a pending draft.",90);
            Require(!File.Exists(Path.Combine(folder,"Failure.txt")),"Control checks failed.");
            var status=await Call("studio_status");
            var play=await Call("studio_debug");
            Require(play.GetProperty("active").GetString()?.Length==64 && play.GetProperty("clock").GetString()=="edit" &&
                play.GetProperty("ready").GetBoolean() && !play.GetProperty("frozen").GetBoolean(),
                "MCP did not see the active gameplay version.");
            Require(status.GetProperty("pendingSections").GetInt32()==1,"Expected a private pending draft.");
            var rev=status.GetProperty("state").GetProperty("revision").GetString();
            var view=await Call("scene_get",new(){["id"]="13"});
            var row=view.GetProperty("objects")[0];
            Require(row.GetProperty("local")[12].GetSingle()==.125f,"MCP read uncommitted position.");
            Require(row.GetProperty("components").GetProperty("mesh").GetProperty("materials")[0].GetString()=="9","Reference missing.");
            var values=await Call("scene_script_fields",new(){["script"]="4109",["id"]="13"});
            Require(values.GetProperty("values").GetArrayLength()==2,"Override lost.");
            var write=new Dictionary<string,object?> { ["revision"]=rev,["id"]="13",["x"]=.625,["y"]=.25,["z"]=0 };
            var updated=await Call("scene_position",write);
            await Call("scene_position",write,true);
            Require(updated.GetProperty("revision").GetString()!=rev,"MCP did not advance revision.");
            var after=await Call("studio_status");
            Require(after.GetProperty("pendingSections").GetInt32()==1,"Draft lost during MCP edit.");
            File.WriteAllText(Path.Combine(folder,"Write.ready"),"Verified");
            await Until(()=>File.Exists(Path.Combine(folder,"Edit.json")) || File.Exists(Path.Combine(folder,"Failure.txt")),
                "Draft conflict not exercised.");
            Require(!File.Exists(Path.Combine(folder,"Failure.txt")),"Editor rejected the workflow.");
            var copy=await Call("scene_save_copy",new(){["revision"]=updated.GetProperty("revision").GetString()});
            var saved=copy.GetProperty("file").GetString()!;
            Require(File.Exists(Path.Combine(game,"Scenes",saved)),"Missing session save.");
            File.WriteAllText(Path.Combine(output,"Mcp.json"),JsonSerializer.Serialize(events,Json));
            Console.WriteLine($"Passed Avalonia control and connected MCP checks, calls={events.Count}.");
            return 0;
        }
        finally {lock(errors) File.WriteAllLines(Path.Combine(output,"Studio.log"),errors);}
    }

    private static void KeyPress(Control input,Key key)=>input.RaiseEvent(new KeyEventArgs
    {
        RoutedEvent=InputElement.KeyDownEvent,Source=input,Key=key
    });
    private static async Task Flush()
    {
        await Dispatch.UIThread.InvokeAsync(()=>{},DispatcherPriority.Background);
        await Task.Delay(50);
    }
    private static async Task Edit(StudioWindow w,string output)
    {
        try
        {
            var s=w.Session;
            var inspector=w.Inspector;
            var project=s.Project;
            var pos=new Property(PropertyKind.Position,0);
            var height=new Property(PropertyKind.Script,Script:4109,Field:1);
            var reverse=new Property(PropertyKind.Script,Script:4109,Field:2);
            SceneObject Jewel()=>project.Find(13);
            TextBox Box(Property p)=>(TextBox)inspector.Fields[p];
            void Enter(Property p,string value)
            {
                var input=Box(p);
                input.Focus();
                input.Text=value;
                KeyPress(input,Key.Return);
            }
            void Shot(string name,double scale=1)=>StudioWindow.Capture(w.Shell,Path.Combine(output,name+".png"),scale);
            void Undo()=>w.Invoke("undo");
            void Redo()=>w.Invoke("redo");
            var failures=new List<string>();
            s.Feedback+=(message,error)=>{if(error) failures.Add(message);};
            async Task Frame()
            {
                var scene=w.Scene;
                bool Current()=>scene.Shown.Stamp==project.State.Revision && scene.Loaded;
                string Status()=>$"Scene {scene.Shown.Stamp}, wanted {project.State.Revision}, "+
                    $"frames={scene.Presentations}, loaded={scene.Loaded}, failed={scene.Failed}, "+
                    $"attached={scene.Area.IsAttachedToVisualTree()}, visible={scene.Area.IsEffectivelyVisible}, "+
                    $"bounds={scene.Area.Bounds}, window={w.WindowState}, playing={project.State.Playing}, "+
                    $"ready={s.Ready}, running={s.Player.Stream.Running}. "+string.Join(" / ",failures);
                try {await Until(()=>scene.Failed || Current(),"Scene did not catch up.");}
                catch (TimeoutException e) {throw new TimeoutException(Status(),e);}
                if (scene.Failed) throw new InvalidOperationException(Status());
                await Flush();
            }
            w.Tree.Search.Text="#13";
            await Flush();
            Require(w.Tree.List.ItemCount==1,"Exact search failed.");
            w.Tree.List.SelectedIndex=0;
            w.Tree.Search.Text="";
            await Flush();
            Require(inspector.Target==13 && s.Selection.SequenceEqual([13ul]),"Hierarchy selection");
            Require(inspector.Fields.ContainsKey(height),"Missing compiled script metadata.");
            inspector.Lock();
            s.Select(1);
            Require(inspector.Target==13 && s.Selection.Single()==1,"Independent Inspector lock");
            inspector.Lock();
            Require(inspector.Target==1,"Unlock failed.");
            s.Select(13);
            var baseline=Jewel().Local;
            Enter(pos,"0.125");
            Require(Jewel().Local.Translation==new Vector3(.125f,baseline.M42,baseline.M43),"Position commit");
            Undo();
            Require(Jewel().Local==baseline,"Coordinate undo");
            Redo();
            Enter(height,".98");
            var check=(CheckBox)inspector.Fields[reverse];
            check.IsChecked=true;
            check.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Enter(height,".94");
            var fields=project.GetScriptFields(13,4109);
            Require(fields.Length==2 && fields.Single(x=>x.Id==1).Number==.94f && fields.Single(x=>x.Id==2).Boolean,
                "Preserve unrelated script overrides");
            var before=project.State.Revision;
            Enter(height,"20");
            Require(project.State.Revision==before && s.Edits.Pending==1,"Invalid range must remain a draft.");
            KeyPress(Box(height),Key.Escape);
            Require(s.Edits.Pending==0,"Esc did not discard.");
            var slider=(Slider)(inspector.SliderFor(height) ?? throw new Exception("Missing built-in slider."));
            slider.Focus();
            KeyPress(slider,Key.Right);
            slider.Value=(slider.Minimum+slider.Maximum)*.5;
            Require(s.Edits.Pending==1 && project.State.Revision==before,"Dragging a slider published an intermediate value.");
            KeyPress(slider,Key.Escape);
            Require(s.Edits.Pending==0 && Math.Abs(slider.Value-.94)<.00001 && project.State.Revision==before,
                "Escape failed to restore the bounded value.");
            var previous=Jewel().Mesh!.Materials.ToArray();
            Slot Material()=>inspector.Slots.First(x=>x.Kind==RefKind.Material);
            async Task Swatches()
            {
                await Until(()=>w.ProjectPane.Pictures.PendingTiles==0,"Inspector previews did not finish.");
                var tiles=w.ProjectPane.Root.GetVisualDescendants().OfType<Image>()
                    .Where(x=>x.IsEffectivelyVisible && x.Tag is AssetInfo {Kind:AssetKind.Material}).ToArray();
                var fields=inspector.Root.GetVisualDescendants().OfType<Border>()
                    .Where(x=>x.IsEffectivelyVisible && x.Tag is Slot {Kind:RefKind.Material}).ToArray();
                var materials=Jewel().Mesh!.Materials;
                int shared=0;
                foreach (var field in fields)
                {
                    var slot=(Slot)field.Tag!;
                    var image=field.GetVisualDescendants().OfType<Image>().Single();
                    ulong id=materials[slot.Index];
                    Require(image.Source!=null && image.Tag is AssetInfo asset && asset.Id==id,
                        "A material swatch was missing or referred to a previous assignment.");
                    foreach (var tile in tiles.Where(x=>((AssetInfo)x.Tag!).Id==id))
                    {
                        Require(ReferenceEquals(image.Source,tile.Source),"Inspector and Project preview diverged.");
                        ++shared;
                    }
                }
                Require(fields.Length==materials.Length && shared>0,"Visible material slots were not shared.");
            }
            DragDropEffects Drop(Reference asset)
            {
                var slot=Material();
                var field=inspector.Root.GetVisualDescendants().OfType<Border>().Single(x=>x.Tag is Slot a && a==slot);
                using var transfer=References.Transfer(s,asset);
                var e=new DragEventArgs(DragDrop.DropEvent,transfer,field,new Point(5,5),KeyModifiers.None);
                field.RaiseEvent(e);
                return e.DragEffects;
            }
            await Frame();
            await Swatches();
            var oldSlot=Material();
            Require(Drop(new(RefKind.Object,1,"Walnut instrument case"))==DragDropEffects.None &&
                Jewel().Mesh!.Materials.SequenceEqual(previous),"Incompatible drop changed a reference.");
            Require(Drop(new(RefKind.Material,9,"Gold"))==DragDropEffects.Link,"Drop target rejected Gold.");
            var expected=previous.ToArray();
            expected[0]=9;
            Require(Jewel().Mesh!.Materials.SequenceEqual(expected),"Drag did not preserve sibling slots.");
            await Swatches();
            try {s.Edits.Assign(oldSlot,new(RefKind.Material,10,"Ivory"));throw new Exception("Stale assignment accepted.");}
            catch (InvalidOperationException e) when (e.Message.Contains("Stale")) {}
            Undo();
            Require(Jewel().Mesh!.Materials.SequenceEqual(previous),"Reference undo");
            await Swatches();
            var picker=inspector.ReferencePicker(Material());
            picker.Show(w);
            picker.Search.Text="Gold";
            await Flush();
            Require(picker.Results.ItemCount==1 && Jewel().Mesh!.Materials.SequenceEqual(previous),"Picker search changed data.");
            StudioWindow.Capture((Control)picker.Content!,Path.Combine(output,"Picker.png"));
            picker.Accept();
            Require(Jewel().Mesh!.Materials.SequenceEqual(expected),"Picker and drop diverged.");
            await Swatches();
            var attach=inspector.ComponentPicker();
            var unchanged=project.State.Revision;
            attach.Show(w);
            attach.Search.Text="Camera";
            await Flush();
            Require(attach.Results.ItemCount==1 && project.State.Revision==unchanged,"Component search mutated the scene.");
            attach.Close();
            await Frame();
            Shot("Inspector");
            Shot("Inspector150",1.5);
            var path=Path.Combine(output,"Jewel.scene.json");
            await s.Save(path);
            await s.Open(path);
            s.Select(13);
            Require(Jewel().Mesh!.Materials.SequenceEqual(expected) && Jewel().Local.M41==.125f &&
                project.GetScriptFields(13,4109).Length==2,"Reopen");
            await Frame();
            await Swatches();
            Shot("Saved");
            var pending=Box(pos);
            pending.Text="-";
            s.Select(1);
            s.Select(13);
            Require(Box(pos).Text=="-" && s.Edits.Pending==1,"A selection change lost the unfinished value.");
            var origin=w.Play.TranslatePoint(default,w.Shell);
            w.Dock.Float("game");
            var other=w.Dock.Windows.Single();
            var displays=w.Screens.All;
            var scales=new List<double>();
            s.PlayStop();
            await Until(()=>w.Game.Loaded && project.State.Revision.Tick>5,"Running Game and Scene");
            var startTick=project.State.Revision.Tick;
            var watch=Stopwatch.StartNew();
            foreach (var screen in displays)
            {
                var area=screen.WorkingArea;
                other.Position=new(area.X+32,area.Y+36);
                other.Width=Math.Min(850,area.Width/screen.Scaling*.8);
                other.Height=Math.Min(590,area.Height/screen.Scaling*.8);
                await Task.Delay(450);
                scales.Add(other.RenderScaling);
                StudioWindow.Capture((Control)other.Content!,Path.Combine(output,$"Floating{scales.Count}.png"),other.RenderScaling);
            }
            s.PauseResume();
            double runtime=watch.Elapsed.TotalSeconds;
            var paused=project.State.Revision;
            Require(paused.Tick>startTick && paused.Tick-startTick<=Math.Ceiling(runtime*120)+16,"Multiple clocks advanced one session.");
            s.Step();
            Require(project.State.Revision.Tick==paused.Tick+1,"Single-step did not advance once.");
            s.PauseResume();
            w.Dock.BringBack();
            await Task.Delay(200);
            s.PlayStop();
            await Frame();
            Require(w.Play.TranslatePoint(default,w.Shell)==origin && s.Edits.Pending==1,"Redock moved Play or dropped a draft.");
            s.Select(13);
            Require(Box(pos).Text=="-" && Jewel().Local.M41==.125f,"Play leaked into edit data.");
            Box(pos).Text="0.375";
            File.WriteAllText(Path.Combine(output,"Draft.ready"),"pending");
            await Until(()=>File.Exists(Path.Combine(output,"Write.ready")),"Incoming MCP edit");
            Require(Box(pos).Text=="0.375" && Jewel().Local.M41==.625f,"Concurrent draft ownership.");
            KeyPress(Box(pos),Key.Return);
            Require(s.Edits.Pending==1 && Jewel().Local.M41==.625f && failures.Any(m=>m.Contains("Conflict")),"Lost conflict.");
            await Frame();
            Shot("Conflict");
            KeyPress(Box(pos),Key.Escape);
            Require(s.Edits.Pending==0 && Box(pos).Text=="0.625" && Jewel().Local.M42==.25f,"Revert did not recover MCP state.");
            var result=new {scene=project.State.Count,angle=w.Scene.CameraVersion,scales,startTick,paused.Tick,runtime,
                sceneFrames=w.Scene.Presentations,gameFrames=w.Game.Presentations,expectedDiagnostics=failures,overrides=fields.Length,
                reference=Jewel().Mesh!.Materials,revision=project.State.Revision,selection=inspector.Target};
            File.WriteAllText(Path.Combine(output,"Edit.json"),JsonSerializer.Serialize(result,Json));
        }
        catch (Exception e)
        {
            File.WriteAllText(Path.Combine(output,"Failure.txt"),e.ToString());
            throw;
        }
    }
}
