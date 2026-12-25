using Cosmic.Tools;
using Cosmic.Tools.Packages;
using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace Cosmic.Studio;

internal sealed record StartRequest(string Profile,string? Inspect,bool Raster,bool Validation,bool Safe,bool Private,string? Evidence)
{
    // A project gets an independent native session, recovery lease and lifetime.
    // Never propagate trust, package activation or MCP permissions to a new project.
    internal static ProcessStartInfo Next(Options options,bool safe)
    {
        string file=Path.Combine(AppContext.BaseDirectory,"Cosmic.Studio.exe");
        var result=new ProcessStartInfo(file){WorkingDirectory=AppContext.BaseDirectory,UseShellExecute=false};
        result.ArgumentList.Add("--start");
        if (options.Profile!=null)
        {
            result.ArgumentList.Add("--profile");
            result.ArgumentList.Add(Path.GetFullPath(options.Profile));
        }
        if (options.NoUserPackages) result.ArgumentList.Add("--no-user-packages");
        if (options.Raster) result.ArgumentList.Add("--raster");
        if (options.Validation) result.ArgumentList.Add("--validation");
        if (options.Safe || safe) result.ArgumentList.Add("--safe-mode");
        return result;
    }

    internal static void NewWindow(Options options,bool safe)
    {
        using var child=Process.Start(Next(options,safe)) ?? throw new IOException("Unable to start Cosmic Studio.");
    }

    internal static StartRequest Read(string[] args,string? evidence)
    {
        string? profile=null,input=null;
        bool raster=false,validation=false,safe=false,personal=true;
        for (int i=0;i<args.Length;i++)
        {
            switch(args[i])
            {
                case "--start" when i==0:break;
                case "--project" or "--inspect" when i==0 && args.Length>1:input=Path.GetFullPath(args[++i]);break;
                case "--profile" when profile==null && i+1<args.Length:profile=Path.GetFullPath(args[++i]);break;
                case "--raster":raster=true;break;
                case "--validation":validation=true;break;
                case "--safe-mode":safe=true;break;
                case "--no-user-packages":personal=false;break;
                default:throw new ArgumentException("Use --start or --inspect GAME with optional --profile PATH, --safe-mode, --no-user-packages, --raster or --validation.");
            }
        }
        return new(profile ?? PackageStore.DefaultProfile,input,raster,validation,safe,!personal,evidence);
    }

    internal Options Resolve(HealthReport report,bool safe)
    {
        List<string> args=["--project",report.Root,"--trust-project","--profile",Profile];
        if (safe || Safe) args.Add("--safe-mode");
        if (Private) args.Add("--no-user-packages");
        if (Validation) args.Add("--validation");
        if (Raster) args.Add("--raster");
        if (Evidence!=null)
        {
            if (Path.Exists(Evidence)) throw new IOException("Choose a fresh evidence folder.");
            Directory.CreateDirectory(Evidence);
            args.AddRange(["--check",Evidence]);
        }
        var result=Options.Read(args.ToArray());
        if (result.Workspace is not {} game || game.Id.ToString()!=report.Project || game.Name!=report.Name ||
            ProjectVersion.ReadFor(game)?.PreferredEngine.ContentId!=report.Pin || Metadata.HashFile(game.Api)!=report.Api)
            throw new InvalidDataException("Project identity changed. Inspect it again.");
        return result;
    }
}

internal static class UpgradeClient
{
    internal static async Task<UpgradeResult> Execute(UpgradePlan plan,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        // Validate the local installation before launching its own CLI. Never
        // open a command, script or executable suggested by the source game.
        string root=Metadata.DirectoryPath(GameWorkspace.RuntimeRoot);
        if (!Metadata.Paths.Equals(root,plan.Kit) || ProjectVersion.ActiveKit?.ContentId!=plan.ContentId ||
            EngineInstallation.ReadKit(root).ContentId!=plan.ContentId) throw new InvalidDataException("Recheck this installation.");
        string program=Path.Combine(root,EngineInstallation.ToolsPath,"Cosmic.Tools.exe");
        var info=new ProcessStartInfo(program)
        {
            WorkingDirectory=Path.GetDirectoryName(program)!,UseShellExecute=false,CreateNoWindow=true,
            RedirectStandardInput=true,RedirectStandardError=true,RedirectStandardOutput=true,
            StandardOutputEncoding=Encoding.UTF8,StandardErrorEncoding=Encoding.UTF8
        };
        bool repair=!plan.RequiresTrustedProject;
        foreach (var argument in new[]{repair ? "--repair-copy" : "--upgrade-copy",plan.Source,"--kit",root,
            "--destination",plan.Destination,"--confirm",plan.Id}) info.ArgumentList.Add(argument);
        if (!repair) info.ArgumentList.Add("--trust-project");
        info.ArgumentList.Add("--watch-stdin");
        cancel.ThrowIfCancellationRequested();
        using var child=Process.Start(info) ?? throw new IOException("Could not start the installed validator.");
        using var cancellation=cancel.UnsafeRegister(static value=>
        {
            try {((Process)value!).StandardInput.Close();}
            catch(Exception e) when (e is IOException or InvalidOperationException) {}
        },child);
        static async Task<string> Drain(StreamReader stream)
        {
            var data=new StringBuilder();
            char[] chars=new char[4096];
            int count;
            while ((count=await stream.ReadAsync(chars))>0)
                if (data.Length<65536) data.Append(chars,0,count);
            return data.ToString();
        }
        var output=Drain(child.StandardOutput);
        var errors=Drain(child.StandardError);
        await Task.WhenAll(output,errors,child.WaitForExitAsync());
        var text=await output;
        if (string.IsNullOrWhiteSpace(text)) throw new IOException("No upgrade receipt. "+await errors);
        using var json=JsonDocument.Parse(text);
        var data=json.RootElement;
        if (child.ExitCode!=0 || data.GetProperty("status").GetString()!=(repair ? "repair-copy" : "published"))
        {
            string reason=data.TryGetProperty("message",out var field) ? field.GetString() ?? text : text;
            if (cancel.IsCancellationRequested && !Path.Exists(plan.Destination)) throw new OperationCanceledException(reason,cancel);
            throw new IOException(reason);
        }
        var receipt=data.GetProperty("result").Deserialize<UpgradeResult>(Metadata.Json);
        if (receipt==null || receipt.PlanId!=plan.Id || receipt.Destination!=plan.Destination || receipt.ProjectId!=plan.ProjectId ||
            receipt.ContentId!=plan.ContentId || receipt.RepairOnly!=repair || repair!=(receipt.VerifiedExport==null) ||
            !Directory.Exists(receipt.Destination)) throw new IOException("Invalid upgrade receipt.");
        return receipt;
    }
}
