using Cosmic;
using Cosmic.Tools;
using System.Globalization;
using System.Text.Json;

try
{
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
            throw new ArgumentException("Use --create-project NEW_FOLDER --name TITLE with --template ID, --character MODEL [--scenery] [--node INDEX] [--pose-slots N] or --source MODEL [--mesh NAME ...] [--scene INDEX] [--size PIXELS] [--density NUMBER] [--approximate]. Use --list-templates for template IDs");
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
        string? levelScene=null;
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
        if (!indexed && selected.Any(key=>key!="--scene"))
            throw new ArgumentException("Asset limits require --stream");
        budget.Validate();
        using var cancel=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            var result=await GameWorkspace.ExportSaved(trusted,folder,cancel.Token,levelScene,indexed ? budget : null);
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
