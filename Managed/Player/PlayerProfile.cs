using Cosmic;
using System.Runtime.InteropServices;
using System.Text.Json;

internal static unsafe partial class Program
{
    [StructLayout(LayoutKind.Sequential)]
    private struct PlayerProfile
    {
        public ProfileMode Mode;
        public uint Capacity;
        public TickSample* Ticks;
        public ProfilePage Page;
    }

    private static void ReportTicks(string? csv,TickSample[] samples,PlayerProfile profile,bool completed)
    {
        var page=profile.Page;
        if (page.Mode!=profile.Mode || page.Count>samples.Length || page.More ||
            page.Next!=page.Latest || page.Latest-page.Missed!=page.Count)
            throw new InvalidDataException("Invalid player timing history");
        var data=samples.AsSpan(0,(int)page.Count);
        var stats=TickStatistics.Calculate(data);
        var summary=new
        {
            mode=page.Mode==ProfileMode.Scripts ? "scripts" : "phases",
            nativeCompleted=completed,
            attempted=page.Latest,
            missed=page.Missed,
            stats.Count,stats.OverBudget,stats.Failed,stats.MeanNs,stats.MedianNs,stats.P95Ns,stats.P99Ns,stats.ManagedBytes,
            worstTick=stats.Worst.Tick,worstNs=stats.Worst.TotalNs
        };
        Console.Error.WriteLine("Cosmic profile "+JsonSerializer.Serialize(summary,JsonSerializerOptions.Web));
        if (csv!=null && !data.IsEmpty) new TickCapture(data).SaveNew(csv);
    }
}
