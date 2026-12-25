using Cosmic;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

internal static unsafe partial class Program
{
    [StructLayout(LayoutKind.Sequential)]
    private struct WindowEvent
    {
        internal uint Frame,Kind,Code;
        internal float X,Y;
        internal fixed byte Text[64];
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct WindowOptions
    {
        internal uint Size,Flags,Display,MaxCatchUp;
        internal WindowEvent* Events;
        internal uint Count,ExpectedTicks;
        internal ulong ProcessToEntryNs,ManifestNs,ScriptsNs,NativeCallNs;
    }

    private static WindowOptions DescribeWindow(GameWindow window,WindowEvent* events,int count,uint expected,bool visible)
    {
        if (sizeof(WindowEvent)!=84 || sizeof(WindowOptions)!=64)
            throw new InvalidOperationException("Mismatched Player window ABI");
        return new()
        {
            Size=(uint)sizeof(WindowOptions),Display=window.Display,MaxCatchUp=window.MaxCatchUp,
            Flags=(window.Fullscreen ? 1u : 0u)|(window.DeveloperKeys ? 2u : 0u)|(window.EscapeExits ? 4u : 0u)|(visible ? 8u : 0u),
            Events=events,Count=(uint)count,ExpectedTicks=expected
        };
    }

    private sealed record TestEvent(uint Frame,string Kind,string? Key=null,string? Text=null,float? X=null,float? Y=null);
    private static WindowEvent[] ReadWindowEvents(string? path,uint frames)
    {
        if (path==null) return [];
        using var stream=File.OpenRead(path);
        if (stream.Length is <2 or >4*1024*1024)
            throw new InvalidDataException("A window test must be a JSON array within 4 MiB.");
        var items=JsonSerializer.Deserialize<TestEvent[]>(stream,new JsonSerializerOptions
        {
            MaxDepth=4,AllowDuplicateProperties=false,RespectRequiredConstructorParameters=true,RespectNullableAnnotations=true,
            PropertyNamingPolicy=JsonNamingPolicy.CamelCase,UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
        });
        if (items is not {Length:>0 and <=65536})
            throw new InvalidDataException("Expected 1–65,536 test events.");
        var result=new WindowEvent[items.Length];
        int perFrame=0;
        for (int i=0;i<items.Length;i++)
        {
            var value=items[i] ?? throw new InvalidDataException("Null window event");
            if (i==0 || value.Frame!=result[i-1].Frame) perFrame=0;
            if (value.Frame>=frames || i>0 && value.Frame<result[i-1].Frame || ++perFrame>1024)
                throw new InvalidDataException("Order events by zero-based frame number and supply up to 1,024 per frame.");
            WindowEvent entry=new(){Frame=value.Frame};
            switch (value)
            {
                case {Kind:"down" or "up",Key:{} key,Text:null,X:null,Y:null}
                    when key.StartsWith("Key.",StringComparison.Ordinal) && GameActions.PhysicalControls.Contains(key):
                    entry.Kind=value.Kind=="down" ? 1u : 2u;
                    entry.Code=GameActions.Source(key);
                    break;
                case {Kind:"text",Text:{Length:>0} text,Key:null,X:null,Y:null}
                    when !text.Contains('\0') && Encoding.UTF8.GetByteCount(text)<=63:
                    entry.Kind=3;
                    Encoding.UTF8.GetBytes(text,new Span<byte>(entry.Text,63));
                    break;
                case {Kind:"touchDown" or "touchMove" or "touchUp",X:>=0 and <=1,Y:>=0 and <=1,Text:null,Key:null}:
                    entry.Kind=value.Kind=="touchDown" ? 4u : value.Kind=="touchMove" ? 5u : 6u;
                    entry.X=value.X.Value;
                    entry.Y=value.Y.Value;
                    break;
                default:
                    throw new InvalidDataException($"Invalid window event {i}. Use down or up with a Key binding, text (1–63 UTF-8 bytes), or touchDown, touchMove or touchUp with normalized x and y.");
            }
            result[i]=entry;
        }
        return result;
    }
}
