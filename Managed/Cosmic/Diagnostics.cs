using System.Buffers;
using System.Globalization;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Unicode;

namespace Cosmic;

public enum LogLevel : uint { Info, Warning, Error }
public enum LogPhase : uint { None, Bind, Start, Ready, FixedUpdate, Stop, Dispose, Commit, Physics, AfterPhysics, GameUI }

// A record owns its bytes. Reading a page does not create strings, box
// fields or retain a native pointer. Decode text only when displaying it.
[StructLayout(LayoutKind.Sequential)]
public readonly struct DiagnosticEntry
{
    [InlineArray(48)] private struct Tag { private byte first; }
    [InlineArray(512)] private struct Text { private byte first; }

    public readonly ulong Sequence, Nanoseconds, Generation, Tick, ObjectId, Script;
    public readonly LogPhase Phase;
    public readonly LogLevel Level;
    private readonly uint flags, tagBytes, messageBytes, reserved;
    private readonly Tag category;
    private readonly Text text;

    public bool Truncated => (flags & 1) != 0;
    public bool Failed => (flags & 2) != 0;
    public string Category => Encoding.UTF8.GetString(category[..(int)tagBytes]);
    public string Message => Encoding.UTF8.GetString(text[..(int)messageBytes]);
    public int CopyMessage(Span<byte> destination)
    {
        text[..(int)messageBytes].CopyTo(destination);
        return (int)messageBytes;
    }
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct DiagnosticPage
{
    public readonly ulong Next, Latest, Missed;
    public readonly uint Count;
    private readonly uint reserved;
    public bool More => Next < Latest;
}

public sealed unsafe partial class Project
{
    public const int MaxDiagnosticPage = 32;

    // Sequence numbers belong to this project, not to an individual play.
    // The log can be read after a callback aborts its play session.
    public DiagnosticPage ReadDiagnostics(ulong after, Span<DiagnosticEntry> destination)
    {
        if (destination.Length > MaxDiagnosticPage)
            throw new ArgumentOutOfRangeException(nameof(destination));
        lock (ScriptGate)
        fixed (DiagnosticEntry* start = destination)
        {
            Native.Check(Native.cosmic_read_log(owner,after,start,(uint)destination.Length,out var page));
            return page;
        }
    }
}

internal static unsafe partial class Native
{
    [LibraryImport(Library)]
    internal static partial int cosmic_read_log(RuntimeHandle project, ulong after, DiagnosticEntry* entries,
                                               uint capacity, out DiagnosticPage page);

    [StructLayout(LayoutKind.Sequential)]
    internal readonly struct Journal
    {
        private readonly nint context;
        private readonly delegate* unmanaged[Cdecl]<nint,uint,LogPhase,LogLevel,byte*,uint,uint,int> write;

        // Only this method borrows the native callback. Bound the work
        // by the output size even for a very long string. Convert invalid
        // UTF-16 to U+FFFD. Embedded zeros cannot cross the UTF-8 ABI.
        internal void Write(uint binding, LogPhase phase, LogLevel level,
                            ReadOnlySpan<char> message, uint flags)
        {
            if (level > LogLevel.Error) throw new ArgumentOutOfRangeException(nameof(level));
            if (write == null) return;
            byte* buffer = stackalloc byte[512];
            Span<byte> data = new(buffer,512);
            var status = Utf8.FromUtf16(message,data,out _,out int length);
            if (status != OperationStatus.Done) flags |= 1;
            // A short Span.Replace can lazily initialize the byte
            // comparer on the first tick. Search the common zero-free
            // case using the byte primitive, then fix only a dirty suffix.
            int zero = data[..length].IndexOf((byte)0);
            if (zero >= 0)
                for (int i=zero; i<length; ++i)
                    if (data[i]==0) data[i]=(byte)'?';
            if (write(context,binding,phase,level,buffer,(uint)length,flags) != 0)
                throw new InvalidOperationException("The script host rejected a diagnostic");
        }

        internal static string Describe(Exception error)
        {
            // Even the message getter may be implemented by the game.
            try
            {
                if (error is System.Reflection.TargetInvocationException { InnerException: { } inner })
                    error = inner;
                return error.Message;
            }
            catch { return "Script failed without a readable message"; }
        }

        internal void Failure(uint binding, LogPhase phase, Exception error)
        {
            try { Write(binding,phase,LogLevel.Error,Describe(error),2); }
            catch { } // Preserve the original failure and continue cleanup.
        }

        // One bad shared dependency can make every OnStop fail. Reserve
        // space in the 256-record ring for the fault that caused teardown,
        // while still reporting how many components failed to stop.
        internal const int CleanupLimit = 32;
        internal void Summarize(LogPhase phase, int count)
        {
            if (count <= CleanupLimit) return;
            try
            {
                string text = string.Create(CultureInfo.InvariantCulture,$"{count-CleanupLimit} additional cleanup failures");
                Write(uint.MaxValue,phase,LogLevel.Error,text,2);
            }
            catch { }
        }
    }
}

// Bounded interpolation without a temporary string. Once the buffer
// fills, the compiler skips later arguments. Format values with invariant
// culture so a trace does not change with the operating system locale.
[InterpolatedStringHandler]
public ref struct LogText
{
    [InlineArray(512)] private struct Buffer { private char first; }
    private Buffer data;
    private int count;
    private bool shortened;

    public LogText(int literalLength, int formattedCount) { this = default; }
    public bool AppendLiteral(string value) => AppendFormatted(value.AsSpan());
    public bool AppendFormatted(string? value) => AppendFormatted(value.AsSpan());
    public bool AppendFormatted(bool value) => AppendLiteral(value ? "true" : "false");
    public bool AppendFormatted(scoped ReadOnlySpan<char> value)
    {
        int n = Math.Min(value.Length,512-count);
        if (n < value.Length)
        {
            if (n > 0 && char.IsHighSurrogate(value[n-1]) && char.IsLowSurrogate(value[n])) --n;
            shortened = true;
        }
        value[..n].CopyTo(data[count..]);
        count += n;
        return !shortened;
    }
    public bool AppendFormatted<T>(T value, string? format = null) where T : ISpanFormattable
    {
        if (!value.TryFormat(data[count..],out int length,format,CultureInfo.InvariantCulture))
        {
            shortened = true;
            return false;
        }
        count += length;
        return true;
    }

    internal void Emit(in Native.Journal journal, uint binding, LogPhase phase, LogLevel level) =>
        journal.Write(binding,phase,level,data[..count],shortened ? 1u : 0u);
}
