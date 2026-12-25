using Cosmic;
using System.Numerics;

namespace Starline;

// Slots are stable save identities. Arrival order comes from the current
// scene, with barriers evaluated before pickups at the same track position.
internal readonly record struct Arrival(int Tick,int Slot,Vector3 Position,int Part,int Sound)
{
    internal ulong Bit=>1ul<<Slot;
    internal bool Star=>Part==4;
    internal bool Leap=>Part==8;
    internal int Lane=>Math.Clamp((int)MathF.Round(Position.X/Transit.LaneWidth),-1,1);
    internal bool Raised=>Position.Y>1.58f;
}

internal sealed class Crew
{
    internal Transit? Driver;
    internal const int Slots=64;
    internal int[] ArrivalTicks { get; }=new int[Slots];
    internal List<Arrival> Stars { get; }=[];
    internal List<Arrival> Gates { get; }=[];
    internal int Lamps;
    private ulong starMask,gateMask,lampMask;
    private bool ready;

    internal int LampIndex(int slot)=>BitOperations.PopCount(lampMask&((1ul<<slot)-1));

    internal void Register(int part,int slot,Vector3 position,int sound)
    {
        if ((uint)slot>=Slots) throw new InvalidDataException("This course uses slots 0 to 63");
        ref ulong mask=ref (part==4 ? ref starMask : ref (part==6 ? ref lampMask : ref gateMask));
        ulong bit=1ul<<slot;
        if ((mask&bit)!=0) throw new InvalidDataException($"Duplicate railway part {part}, slot {slot}");
        mask|=bit;
        if (part==6) { ++Lamps; return; }
        // The train covers four units per second at 120 fixed ticks per second.
        int tick=(int)Math.Clamp(MathF.Round(-30*position.Z),0,Transit.Length+1);
        if (part==4) ArrivalTicks[slot]=tick;
        if (tick is <1 or >Transit.Length) return;
        (part==4 ? Stars : Gates).Add(new(tick,slot,position,part,sound));
    }

    internal Transit Prepare()
    {
        var driver=Driver??throw new InvalidDataException("Add a Transit controller to the runner");
        if (!ready)
        {
            static int Order(Arrival a,Arrival b)=>a.Tick==b.Tick ? a.Slot.CompareTo(b.Slot) : a.Tick.CompareTo(b.Tick);
            Stars.Sort(Order);
            Gates.Sort(Order);
            driver.BindCourse();
            ready=true;
        }
        return driver;
    }
}
