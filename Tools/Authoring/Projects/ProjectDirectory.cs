using System.Buffers.Binary;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace Cosmic.Tools;

// MSBuild sets the working directory of its child compiler to the project
// directory. Windows rejects long process working directories even when all
// of the individual files can be opened through the extended namespace.
// Give only this trusted build a short, private NTFS path. A junction keeps
// custom targets and file writes on the original tree, with no global drive.
internal sealed partial class ProjectDirectory : IDisposable
{
    internal string Root { get; }
    private readonly string? mount;
    private readonly string? source;

    internal ProjectDirectory(string project)
    {
        Root=project;
        if (!OperatingSystem.IsWindows() || project.Length<248) return;
        if (project.StartsWith(@"\\",StringComparison.Ordinal))
            throw new PathTooLongException("The C# compiler needs a shorter working directory. Use a short local checkout for this network project.");
        mount=Directory.CreateTempSubdirectory("Cosmic-").FullName;
        try
        {
            // Keep the project name and the maximum surrounding hierarchy
            // available to relative imports, package references and targets.
            var directory=new DirectoryInfo(project);
            while (directory.Parent is {} parent &&
                mount.Length+project.Length-parent.FullName.Length<232) directory=parent;
            source=directory.FullName;
            Root=mount+project[source.Length..];
            if (Root.Length>=248) throw new PathTooLongException("The temporary build directory is too long. Use a shorter local TEMP folder.");
            Connect(mount,source);
        }
        catch
        {
            Directory.Delete(mount,false);
            throw;
        }
    }

    internal string Diagnostic(string text)=>mount==null ? text :
        text.Replace(mount,source,StringComparison.OrdinalIgnoreCase)
            .Replace(mount.Replace('\\','/'),source!.Replace('\\','/'),StringComparison.OrdinalIgnoreCase);

    public void Dispose()
    {
        // Remove the junction itself. Never recurse through it.
        if (mount!=null) Directory.Delete(mount,false);
    }

    private static unsafe void Connect(string directory,string target)
    {
        const uint genericWrite=0x40000000,openExisting=3,backupSemantics=0x02000000,openReparsePoint=0x00200000;
        const uint setReparsePoint=0x000900A4,mountPoint=0xA0000003;
        var substitute=@"\??\"+target;
        int bytes=Encoding.Unicode.GetByteCount(substitute);
        // REPARSE_DATA_BUFFER, mount point form. The print name is optional.
        var data=new byte[16+bytes+4];
        if (data.Length>16384) throw new PathTooLongException("The path exceeds the Windows junction payload limit.");
        BinaryPrimitives.WriteUInt32LittleEndian(data,mountPoint);
        BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(4),(ushort)(data.Length-8));
        BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(10),(ushort)bytes);
        BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(12),(ushort)(bytes+2));
        Encoding.Unicode.GetBytes(substitute,data.AsSpan(16));

        using var handle=CreateFileW(directory,genericWrite,0,0,openExisting,backupSemantics|openReparsePoint,0);
        uint returned;
        fixed (byte* buffer=data)
            if (handle.IsInvalid || DeviceIoControl(handle,setReparsePoint,buffer,(uint)data.Length,null,0,&returned,0)==0)
                throw new IOException("Cannot create the temporary C# build junction on this volume. "+
                    "Choose a short project path or an NTFS TEMP directory.",new Win32Exception(Marshal.GetLastPInvokeError()));
    }

    [LibraryImport("kernel32.dll",SetLastError=true,StringMarshalling=StringMarshalling.Utf16)]
    private static partial SafeFileHandle CreateFileW(string path,uint access,uint share,nint security,
        uint creation,uint flags,nint template);
    [LibraryImport("kernel32.dll",SetLastError=true)]
    private static unsafe partial int DeviceIoControl(SafeFileHandle device,uint code,byte* input,uint length,
        byte* output,uint size,uint* returned,nint overlapped);
}
