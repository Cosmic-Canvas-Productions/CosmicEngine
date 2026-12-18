using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace Cosmic.Tools;

internal sealed record CompilerReport(int ExitCode,string Output,double Milliseconds);

// SDK builds and C# are trusted. Never run this service for a scene file,
// a catalogue or an agent-selected project. Neither MCP nor the UI supply
// the executable, arguments, working directory or input streams.
internal static partial class ProjectCompiler
{
    internal const int OutputLimit=32768;

    private static string DotNet()
    {
        string exe=OperatingSystem.IsWindows() ? "dotnet.exe" : "dotnet";
        var location=new DirectoryInfo(RuntimeEnvironment.GetRuntimeDirectory());
        if (location.Parent?.Parent?.Parent is { } sdk)
        {
            string path=Path.Combine(sdk.FullName,exe);
            if (File.Exists(path)) return path;
        }
        throw new FileNotFoundException("Open Studio with a .NET 10 SDK installation to compile C#");
    }

    private static ProcessStartInfo Options(GameWorkspace game,string output,bool kit)
    {
        var options=new ProcessStartInfo(DotNet())
        {
            UseShellExecute=false, CreateNoWindow=true, WorkingDirectory=game.Root,
            RedirectStandardInput=true, RedirectStandardOutput=true, RedirectStandardError=true,
            StandardOutputEncoding=Encoding.UTF8, StandardErrorEncoding=Encoding.UTF8
        };
        // One invocation must reflect every source edit, including replacing
        // a file with another of the same size and timestamp. The accepted
        // fingerprint, not MSBuild timestamps, handles the no-change case.
        // Keep a launcher rebuild out of both the IDE's obj tree and
        // Studio's clean manifest, which can refer to an earlier output.
        string intermediate=kit ? output.Replace('\\','/')+"/.obj/" : "Library/ScriptCompiler/obj/";
        foreach (var argument in new[]
        {
            "build","Game.csproj","--configuration","Release","--no-incremental",
            "--output",output,"-p:BaseIntermediateOutputPath="+intermediate,
            "--disable-build-servers","-m:1","-p:UseSharedCompilation=false",
            "-p:ImportDirectoryBuildProps=false","-p:ImportDirectoryBuildTargets=false",
            "--nologo","--verbosity","minimal"
        }) options.ArgumentList.Add(argument);
        options.Environment["DOTNET_NOLOGO"]="1";
        options.Environment["DOTNET_CLI_TELEMETRY_OPTOUT"]="1";
        options.Environment["DOTNET_CLI_UI_LANGUAGE"]="en-US";
        options.Environment["DOTNET_CLI_FORCE_UTF8_ENCODING"]="1";
        return options;
    }

    // Drain both redirected streams even after reaching the display budget.
    // ReadLineAsync would still allow an unbounded line to fill the heap.
    internal static async Task<string> Drain(TextReader reader,CancellationToken cancel)
    {
        var buffer=new char[4096];
        var output=new StringBuilder();
        bool truncated=false;
        while (true)
        {
            int read=await reader.ReadAsync(buffer.AsMemory(),cancel).ConfigureAwait(false);
            if (read==0) break;
            int keep=Math.Min(OutputLimit-output.Length,read);
            output.Append(buffer,0,keep);
            if (keep<read) truncated=true;
        }
        if (truncated)
        {
            if (output.Length!=0 && char.IsHighSurrogate(output[^1])) --output.Length;
            output.Append("\n[Further compiler output omitted]");
        }
        return output.ToString().TrimEnd();
    }

    internal static Task<CompilerReport> Run(GameWorkspace game,string outputPath,CancellationToken cancel,
        bool exporting=false,bool kit=false)
    {
        var info=Options(game,outputPath,kit);
        if (kit)
        {
            // Project.ps1 builds offline using the game folder as its only feed.
            info.ArgumentList.Add("--source");
            info.ArgumentList.Add(".");
        }
        if (game.PrepareRuntimeInputs(outputPath,cancel) is { } runtimeInputs)
            info.ArgumentList.Add("-p:CustomAfterMicrosoftCommonTargets="+runtimeInputs);
        if (exporting)
        {
            // Keep the game assembly free of machine-specific PDB paths.
            // Studio continues to build normally for local debugging.
            info.ArgumentList.Add("-p:DebugType=none");
            info.ArgumentList.Add("-p:DebugSymbols=false");
            info.ArgumentList.Add("-p:Deterministic=true");
        }
        return Execute(info,"C# build",TimeSpan.FromMinutes(3),cancel);
    }

    internal static Task<CompilerReport> CheckGame(string folder,CancellationToken cancel)
    {
        var info=new ProcessStartInfo(Path.Combine(folder,"Play.exe"))
        {
            WorkingDirectory=folder, UseShellExecute=false, CreateNoWindow=true,
            RedirectStandardInput=true, RedirectStandardOutput=true, RedirectStandardError=true,
            StandardOutputEncoding=Encoding.UTF8, StandardErrorEncoding=Encoding.UTF8
        };
        info.ArgumentList.Add("--verify-build");
        return Execute(info,"game verification",TimeSpan.FromMinutes(5),cancel);
    }

    internal static async Task<CompilerReport> Execute(ProcessStartInfo options,string name,TimeSpan timeout,
        CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        using var limit=CancellationTokenSource.CreateLinkedTokenSource(cancel);
        limit.CancelAfter(timeout);
        var token=limit.Token;
        long start=Stopwatch.GetTimestamp();
        using var process=new Process {StartInfo=options};
        if (!process.Start()) throw new IOException("Unable to start "+name);
        using var registration=token.UnsafeRegister(static value=>
        {
            var child=(Process)value!;
            try { if (!child.HasExited) child.Kill(entireProcessTree:true); }
            catch (Exception error) when (error is InvalidOperationException or
                    System.ComponentModel.Win32Exception or AggregateException)
            { Console.Error.WriteLine("Unable to cancel the child process. "+error.Message); }
        },process);
        process.StandardInput.Close();
        var output=Drain(process.StandardOutput,token);
        var errors=Drain(process.StandardError,token);
        try
        {
            await Task.WhenAll(output,errors,process.WaitForExitAsync(token)).ConfigureAwait(false);
            token.ThrowIfCancellationRequested();
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested)
        {
            // Complete cancellation before letting another build use the
            // intermediate directories of this trusted project.
            if (!process.HasExited)
            {
                using var exit=new CancellationTokenSource(TimeSpan.FromSeconds(10));
                await process.WaitForExitAsync(exit.Token).ConfigureAwait(false);
            }
            cancel.ThrowIfCancellationRequested();
            throw new TimeoutException($"The {name} took longer than {timeout.TotalMinutes} minutes");
        }
        string messages=(await output+"\n"+await errors).Trim();
        return new(process.ExitCode,messages,Stopwatch.GetElapsedTime(start).TotalMilliseconds);
    }
}
