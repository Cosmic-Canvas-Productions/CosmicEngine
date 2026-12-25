using Cosmic;
using Cosmic.Tools;
using System.Globalization;
using System.Text.Json;

try
{
    if (args is ["package",..var packageArgs]) return await Cosmic.Tools.Packages.PackageCli.Run(packageArgs);
    if (args is ["--build-project-scripts",..])
    {
        if (args is not ["--build-project-scripts",var projectPath,"--trust-project",..var options] ||
            options is not ([] or ["--profile",_]))
            throw new ArgumentException("Use --build-project-scripts PATH --trust-project [--profile FOLDER] only for a trusted local project.");
        using var lifetime=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true;lifetime.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            var game=GameWorkspace.OpenForUse(projectPath);
            if (options.Length!=0) game.StudioProfileRoot=Path.GetFullPath(options[1]);
            var report=await game.BuildForKit(lifetime.Token);
            Console.WriteLine(report.Output);
            return report.ExitCode;
        }
        finally { Console.CancelKeyPress-=Interrupt; }
    }
    if (args is ["--create-studio-project",var target,"--name",var projectTitle,..var flags])
    {
        int size=512;
        bool approximate=false;
        var seen=new HashSet<string>();
        for (int i=0;i<flags.Length;++i)
        {
            string key=flags[i];
            if (!seen.Add(key)) throw new ArgumentException("Repeated option "+key);
            if (key=="--allow-approximation") approximate=true;
            else if (key=="--texture-size" && ++i<flags.Length && int.TryParse(flags[i],NumberStyles.None,CultureInfo.InvariantCulture,out size)) {}
            else throw new ArgumentException("Choose --texture-size PIXELS and optionally --allow-approximation.");
        }
        using var lifetime=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) {e.Cancel=true;lifetime.Cancel();}
        Console.CancelKeyPress+=Interrupt;
        try
        {
            var fresh=GameWorkspace.NewStudioProject(target,projectTitle,approximate,size,cancel:lifetime.Token);
            Console.WriteLine(JsonSerializer.Serialize(new{fresh.Name,fresh.Id,fresh.Manifest,fresh.Scene,fresh.Assets},
                new JsonSerializerOptions(JsonSerializerDefaults.Web)));
        }
        finally {Console.CancelKeyPress-=Interrupt;}
        return 0;
    }
    if (args is ["--project-health",var inspected])
    {
        var health=ProjectHealth.Read(inspected);
        Console.WriteLine(JsonSerializer.Serialize(health,new JsonSerializerOptions(JsonSerializerDefaults.Web){WriteIndented=true}));
        return health.Ready ? 0 : 2;
    }
    if (CompatibilityCli.Handles(args)) return await CompatibilityCli.Run(args);
    if (args is ["--import-audio",_,"--source",_] or
        ["--recook-audio",_, "--expected",_])
    {
        using var cancel=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            var game=GameWorkspace.OpenForUse(args[1]);
            var audio=args[0]=="--import-audio" ? game.ImportSounds(args[3],cancel.Token) :
                game.RecookSounds(args[3],cancel.Token);
            Console.WriteLine(JsonSerializer.Serialize(new { audio.FileHash,audio.Voices,audio.DecodedBytes,
                audio.ResidentBytes,audio.MappedBytes,
                clips=audio.Clips.Count, file=game.AudioFile }));
            return 0;
        }
        finally { Console.CancelKeyPress-=Interrupt; }
    }
    if (args is ["--create-project",var folderPath,"--name",var title,"--source" or "--character",var modelPath,..])
    {
        using var cancel=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            if (args[4]=="--character")
            {
                var request=CharacterImport.Parse(modelPath,args.AsSpan(6));
                var result=await GameWorkspace.FromCharacter(folderPath,title,request,cancel.Token);
                var game=result.Workspace;
                Console.WriteLine(JsonSerializer.Serialize(new{file=game.Manifest,id=game.Id,name=game.Name,
                    clips=result.Character.Clips.Count,joints=result.Character.Joints,sceneryObjects=result.SceneryObjects,
                    report=result.Summary,importMs=result.ImportMilliseconds}));
            }
            else
            {
                var request=ModelImport.Parse(modelPath,args.AsSpan(6));
                var result=await GameWorkspace.FromModel(folderPath,title,request,cancel.Token);
                var game=result.Workspace;
                Console.WriteLine(JsonSerializer.Serialize(new{file=game.Manifest,id=game.Id,name=game.Name,
                    report=result.Summary,importMs=result.ImportMilliseconds}));
            }
        }
        finally { Console.CancelKeyPress-=Interrupt; }
        return 0;
    }
    if (args is ["--list-templates"])
    {
        Console.WriteLine(GameStarter.Describe());
        return 0;
    }
    if (args is ["--create-project", ..])
    {
        if (args is not ["--create-project",var destination,"--name",var name,"--template",var selection])
            throw new ArgumentException("Use --create-project NEW_FOLDER --name TITLE with --template ID, --character MODEL [--scenery] [--node INDEX] [--mesh-id N] [--pose-slots N] [--density NUMBER] or --source MODEL [--mesh NAME ...] [--scene INDEX] [--size PIXELS] [--density NUMBER] [--approximate]. Use --list-templates for template IDs");
        var template=GameStarter.Find(selection);
        using var cancel=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            var game=await template.Create(destination,name,cancel.Token);
            Console.WriteLine(JsonSerializer.Serialize(new{file=game.Manifest,id=game.Id,name=game.Name}));
        }
        finally { Console.CancelKeyPress-=Interrupt; }
        return 0;
    }
    if (args is ["--export-project", ..])
    {
        if (args is not ["--export-project",var trusted,"--destination",var folder,..])
            throw new ArgumentException("Use --export-project TRUSTED_PROJECT --destination NEW_FOLDER [--scene FILE] [--stream]");
        string? levelScene=null,profileName=null,profileDirectory=null;
        bool indexed=false;
        var budget=GameStreaming.Default;
        HashSet<string> selected=new(StringComparer.Ordinal);
        for (int i=4;i<args.Length;++i)
        {
            string flag=args[i];
            if (!selected.Add(flag)) throw new ArgumentException("Repeated export argument "+flag);
            if (flag=="--stream") { indexed=true; continue; }
            if (++i==args.Length) throw new ArgumentException("Missing export argument after "+flag);
            if (flag=="--scene") { levelScene=args[i]; continue; }
            if (flag=="--build-profile") {profileName=args[i];continue;}
            if (flag=="--profile") {profileDirectory=Path.GetFullPath(args[i]);continue;}
            if (!uint.TryParse(args[i],NumberStyles.None,CultureInfo.InvariantCulture,out uint mib))
                throw new ArgumentException("Expected a whole number of MiB for "+flag);
            budget=flag switch
            {
                "--asset-limit-mib" => budget with { AssetMiB=mib },
                "--upload-limit-mib" => budget with { UploadMiB=mib },
                "--gpu-limit-mib" => budget with { GpuMiB=mib },
                "--preload-limit-mib" => budget with { PreloadMiB=mib },
                _ => throw new ArgumentException("Unknown export argument "+flag)
            };
        }
        if (!indexed && selected.Any(key=>key is not ("--scene" or "--build-profile" or "--profile")))
            throw new ArgumentException("Asset limits require --stream");
        budget.Validate();
        using var cancel=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            var result=await GameWorkspace.ExportSaved(trusted,folder,cancel.Token,levelScene,indexed ? budget : null,profileName,profileDirectory);
            Console.WriteLine(JsonSerializer.Serialize(result,new JsonSerializerOptions(JsonSerializerDefaults.Web)));
        }
        finally { Console.CancelKeyPress-=Interrupt; }
        return 0;
    }
    return await HeadlessSession.Run(args);
}
catch (Exception error)
{
    Console.Error.WriteLine($"Cosmic: {error.Message}");
    return 1;
}
