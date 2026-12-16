// Generated from Art/Route.json. Every position is a fixed-step arrival.
namespace Starline;

internal readonly record struct Cue(int Tick,int Lane,int Barrier,int Note);
internal static class Route
{
    internal static readonly Cue[] Cues = [
        // North Quay
        new(240,0,3,2),
        new(360,-1,3,4),
        new(480,0,3,5),
        new(660,1,3,4),
        new(840,1,2,7),
        new(960,0,3,5),
        new(1140,-1,1,3),
        new(1260,-1,3,1),
        new(1440,0,2,4),
        new(1560,1,3,6),
        new(1680,0,1,3),
        new(1800,-1,3,1),
        // Copper Reach
        new(2040,0,3,0),
        new(2160,1,-1,1),
        new(2280,1,2,4),
        new(2460,-1,0,3),
        new(2640,-1,2,2),
        new(2760,0,3,4),
        new(2880,1,0,5),
        new(3060,-1,1,3),
        new(3240,0,2,1),
        new(3360,1,3,2),
        new(3480,1,-1,4),
        new(3720,-1,0,6),
        // First Light
        new(3960,-1,2,5),
        new(4080,0,3,3),
        new(4200,1,0,2),
        new(4380,-1,1,4),
        new(4500,-1,2,5),
        new(4620,0,-1,7),
        new(4800,1,2,6),
        new(4980,-1,0,5),
        new(5160,1,-1,4),
        new(5280,0,2,3),
        new(5400,1,0,1),
        new(5640,0,2,0),
    ];
}
