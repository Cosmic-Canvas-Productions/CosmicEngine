using Cosmic.Tools;
using System.Text.Json;

internal static class CompatibilityCli
{
    internal static bool Handles(string[] args) =>
        args.Length!=0 && args[0] is "--engine-info" or "--engine-profile" or "--inspect-project" or
            "--check-compatibility" or "--plan-upgrade" or "--upgrade-copy" or "--plan-repair" or "--repair-copy" or
            "--plan-editable-copy" or "--editable-copy" or "--plan-asset-copy" or "--asset-copy";

    internal static async Task<int> Run(string[] args)
    {
        try
        {
            if (args[0] is "--plan-asset-copy" or "--asset-copy")
            {
                if (args is [_,var assetProject,"--changes",var requestFile,"--destination",var revisedFolder,..var tail])
                {
                    var request=AssetCopy.ReadChange(requestFile);
                    if (args[0]=="--plan-asset-copy" && tail.Length==0)
                    {
                        var review=await AssetCopy.Review(assetProject,revisedFolder,request,default);
                        return Print(new { protocol=1,status=review.Conflicts.Length==0 ? "planned" : "conflict",
                            planId=review.Id,plan=review });
                    }
                    if (args[0]=="--asset-copy" && tail is ["--confirm",var approval])
                    {
                        var revised=await AssetCopy.Publish(assetProject,revisedFolder,request,approval,default);
                        return Print(new { protocol=1,status="copied",project=revised,planId=approval });
                    }
                }
                throw new ArgumentException("Use --plan-asset-copy PROJECT --changes FILE --destination NEW_FOLDER. "+
                    "After review use --asset-copy with the same arguments and --confirm PLAN_ID.");
            }
            if (args is ["--engine-profile"])
                return Print(ReleaseProfile.Current);
            if (args is ["--engine-info"] or ["--engine-info","--kit",_])
            {
                string kit=args.Length==3 ? args[2] : GameWorkspace.RuntimeRoot;
                if (args.Length==1 && !Metadata.Exists(Path.Combine(kit,EngineInstallation.DescriptorName)) &&
                    !Metadata.Exists(Path.Combine(kit,EngineInstallation.MetadataPath)))
                    return Print(new { protocol=1,status="development",engine=ReleaseProfile.Current,
                        apiHash=Metadata.HashFile(typeof(Cosmic.Behaviour).Assembly.Location),contentId=(string?)null });
                var info=EngineInstallation.ReadKit(kit);
                return Print(new { protocol=1,info.Status,installation=info },info.Known ? 0 : 2);
            }
            if (args is ["--inspect-project",var path])
            {
                var inspected=ProjectInspection.Inspect(path);
                return Print(new { protocol=1,status=inspected.Version==null ? "legacy" : "versioned",
                    project=inspected,scope="metadata" });
            }
            if (args is ["--check-compatibility",_,"--development"] or
                ["--check-compatibility",_,"--development","--operation",_])
            {
                if (ProjectVersion.ActiveKit!=null)
                    throw new ArgumentException("Select the loose development CLI for a checkout comparison");
                var inspected=ProjectInspection.Inspect(args[1]);
                var result=Compatibility.Development(inspected,args.Length==5 ? args[4] : "edit");
                return Print(new { protocol=1,result.Status,project=inspected,engine=ReleaseProfile.Current,result,scope="metadata" });
            }
            if (args is ["--check-compatibility",_,"--kit",_] or
                ["--check-compatibility",_,"--kit",_,"--operation",_])
            {
                var inspected=ProjectInspection.Inspect(args[1]);
                var selected=EngineInstallation.ReadKit(args[3]);
                var result=Compatibility.Check(inspected,selected,args.Length==6 ? args[5] : "edit");
                return Print(new { protocol=1,result.Status,project=inspected,installation=selected,result,scope="metadata" });
            }
            if (args is ["--plan-editable-copy" or "--editable-copy",var legacy,"--destination",var editable,
                        "--character",var gltf,..var options])
            {
                uint? scene=null;
                if (options is ["--scene",var sceneText,..] && uint.TryParse(sceneText,out uint index))
                {
                    scene=index;
                    options=options[2..];
                }
                if (args[0]=="--plan-editable-copy" && options.Length==0)
                {
                    var plan=CharacterCopy.Plan(legacy,editable,gltf,scene,default);
                    return Print(new { protocol=1,status="planned",planId=plan.Id,plan });
                }
                if (args[0]=="--editable-copy" && options is ["--confirm",var reviewed])
                {
                    var converted=await CharacterCopy.Publish(legacy,editable,gltf,scene,reviewed,default);
                    return Print(new { protocol=1,status="published",manifest=converted });
                }
                throw new ArgumentException("Supply the original --character MODEL, an optional --scene N and --confirm PLAN_ID when publishing.");
            }
            if (args is ["--plan-editable-copy",var original,"--destination",var destination])
            {
                var conversion=CatalogCopy.Plan(original,destination,default);
                return Print(new { protocol=1,status="planned",planId=conversion.Id,plan=conversion });
            }
            if (args is ["--editable-copy",var source,"--destination",var target,"--confirm",var confirmation])
            {
                var manifest=await CatalogCopy.Publish(source,target,confirmation,default);
                return Print(new { protocol=1,status="published",manifest });
            }
            if (args[0] is "--plan-editable-copy" or "--editable-copy")
                throw new ArgumentException("Use --plan-editable-copy PROJECT --destination NEW_FOLDER, then "+
                    "--editable-copy with the same arguments and --confirm PLAN_ID.");
            if (args is ["--plan-upgrade",_,"--kit",_,"--destination",_] or
                ["--plan-repair",_,"--kit",_,"--destination",_] or
                ["--repair-copy",_,"--kit",_,"--destination",_,"--confirm",_] or
                ["--repair-copy",_,"--kit",_,"--destination",_,"--confirm",_,"--watch-stdin"] or
                ["--upgrade-copy",_,"--kit",_,"--destination",_,"--confirm",_,"--trust-project"] or
                ["--upgrade-copy",_,"--kit",_,"--destination",_,"--confirm",_,"--trust-project","--watch-stdin"])
            {
                using var cancel=new CancellationTokenSource();
                void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
                Console.CancelKeyPress+=Interrupt;
                try
                {
                    if (args[^1]=="--watch-stdin")
                    {
                        if (!Console.IsInputRedirected) throw new ArgumentException("Expected a Studio control pipe.");
                        // Closing the parent or writing any command cancels
                        // preparation. Final publication still has one owner.
                        _=Task.Run(async ()=>
                        {
                            try {await Console.In.ReadLineAsync();}
                            catch(IOException) {}
                            finally
                            {
                                try {cancel.Cancel();}
                                catch(ObjectDisposedException) {}
                            }
                        });
                    }
                    bool repair=args[0] is "--plan-repair" or "--repair-copy";
                    if (args[0] is "--plan-upgrade" or "--plan-repair")
                    {
                        var plan=CopyUpgrade.Plan(args[1],args[3],args[5],cancel.Token,repair);
                        return Print(new { protocol=1,status="planned",planId=plan.Id,plan });
                    }
                    var result=await CopyUpgrade.Execute(args[1],args[3],args[5],args[7],cancel.Token,repair);
                    return Print(new { protocol=1,status=repair ? "repair-copy" : "published",result });
                }
                finally { Console.CancelKeyPress-=Interrupt; }
            }
            if (args[0] is "--plan-repair" or "--repair-copy")
                throw new ArgumentException("Use --plan-repair PROJECT --kit KIT --destination NEW_FOLDER. "+
                    "After review use --repair-copy with the same arguments and --confirm PLAN_ID. No export will be verified.");
            if (args[0] is "--plan-upgrade" or "--upgrade-copy")
                throw new ArgumentException("Use --plan-upgrade PROJECT --kit KIT --destination NEW_FOLDER. "+
                    "Only after review use --upgrade-copy with the same arguments and --confirm PLAN_ID --trust-project");
            throw new ArgumentException("Choose --engine-info [--kit DIRECTORY], --inspect-project PROJECT or "+
                "--check-compatibility PROJECT (--kit DIRECTORY | --development) [--operation edit|play|export|record|mcp]");
        }
        catch (Exception ex) when (ex is IOException or InvalidDataException or UnauthorizedAccessException or
                                   ArgumentException or JsonException or NotSupportedException or InvalidOperationException or
                                   OperationCanceledException or OverflowException or FormatException or UnsupportedProject)
        {
            string status=ex switch {
                UnsupportedProject=>"unsupported",
                FileNotFoundException or DirectoryNotFoundException when args[0]!="--engine-info"=>"missing-dependency",
                _ when args[0]=="--engine-info"=>"invalid",
                _=>"review-required"
            };
            return Print(new { protocol=1,status,message=ex.Message },2);
        }
    }

    private static int Print<T>(T result,int exit=0)
    {
        Console.WriteLine(JsonSerializer.Serialize(result,Metadata.Json));
        return exit;
    }
}
