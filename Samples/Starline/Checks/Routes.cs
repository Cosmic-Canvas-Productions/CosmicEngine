using Cosmic;
using System.Numerics;
using System.Text.Json;

sealed partial class Trial
{
    private readonly record struct Cue(int Arrival,int Target,bool Jump);
    private readonly List<Cue> route=[];

    // This driver only sees authored placements. It does not reference the game's
    // cue table, motion constants, collision code or saved-state decoder.
    private int LoadTrack(string file)
    {
        var scene=JsonSerializer.Deserialize<JsonElement>(File.ReadAllBytes(file));
        var places=scene.GetProperty("objects").EnumerateArray().ToDictionary(x=>x.GetProperty("name").GetString()!);
        for(int i=1;i<=36;i++)
        {
            var pos=places[$"Star {i:00}"].GetProperty("local");
            var jump=places.ContainsKey($"Leap {i:00}");
            route.Add(new((int)Math.Round(-30*pos[14].GetDouble()),Math.Sign(pos[12].GetDouble()),jump));
        }
        Require(route.Zip(route.Skip(1)).All(q=>q.Second.Arrival>q.First.Arrival),"Reversed track");
        return places.Count;
    }

    private void Trip(string mode)
    {
        const int depart=121,begin=depart+240,win=begin+5760;
        var taps=new Dictionary<int,string>{{depart,"Launch"}};
        if(mode=="arrival") marks.Add(win-97);
        marks.UnionWith([1,60,90,120,121,122,180,215,320,359,360,361,362,363,371,372,384,600,784,1601,2281,4201,win-1,win,win+1,win+137]);
        int lane=0,passed=0;
        foreach(var cue in route)
        {
            int target=begin+cue.Arrival;
            int delta=cue.Target-lane;
            int when=target-(mode=="late"?29:78);
            if(delta!=0)
            {
                string key=delta<0?"Port":"Starboard";
                if(Math.Abs(delta)==2) taps.Add(when-(mode=="late"?28:36),key);
                taps.Add(when,key);
                marks.Add(when+13);
            }
            if(cue.Jump)
            {
                if((mode!="miss" || passed is not (4 or 8)) && (mode!="arrival" || passed!=35))
                    taps.Add(target-(mode=="late"?24:48),"Launch");
                marks.UnionWith([target-47,target-2,target,target+39,target+48]);
            }
            lane=cue.Target;
            marks.UnionWith([target-1,target,target+1]);
            ++passed;
        }
        int last=win+299;
        int offset=0;
        if(mode=="pause")
        {
            foreach(var t in new[]{begin+443,begin+818,begin+1919,begin+4412})
            {
                int at=t+offset;
                var later=taps.Where(pair=>pair.Key>=at).OrderByDescending(x=>x.Key).ToList();
                foreach(var pair in later) { taps.Remove(pair.Key); taps.Add(pair.Key+58,pair.Value); }
                taps.Add(at,"Hold");
                taps.Add(at+17,"Sound");
                taps.Add(at+39,"Sound");
                taps.Add(at+57,"Hold");
                marks.UnionWith([at-1,at,at+1,at+18,at+56,at+57,at+58]);
                offset+=58;
            }
        }
        last+=offset;
        marks.Add(last);
        for(int i=1;i<=last;i++)
        {
            Step(taps.GetValueOrDefault(i));
            if(i==begin) Require(status.Phase==2 && status.Run==0,"Bad launch");
            if(i==win+offset-1) Require(status.Phase==2 && status.Run==5759,"Early finish");
        }
        int jumps=route.Count(q=>q.Jump);
        int errors=mode=="miss"?2:mode=="arrival"?1:0;
        Require(status is {Phase:4,Run:5760,Crossed:36,Won:true,Muted:false}
            && status.Hits==errors && status.Stars==36-errors && status.Jumps==jumps-errors
            && status.Score==status.Best && (errors!=0 || status.Score==11200),"Bad arrival "+status);
    }

    private void Practice()
    {
        marks.UnionWith([1,4,91,247,340,1410,1543,1744,1800,2510,2781,2930,2983,3030,3082,3145,3300,3331,3410]);
        Step("Launch");
        while(input.Count<2800 && status.Phase!=4) Step();
        Require(status is {Phase:4,Hits:3,Won:false},"Unattended lane did not stop");
        int best=status.Best;
        marks.UnionWith([input.Count+1,input.Count+19,input.Count+169,input.Count+170,input.Count+409]);
        for(int i=0;i<169;i++) Step();
        Step("Retry");
        for(int i=0;i<240;i++) Step();
        Require(status is {Phase:2,Stars:0,Hits:0,Lane:0} && status.Best==best,"Retry lost the record");
        for(int i=0;i<58;i++) Step(null,Vector2.UnitX);
        Require(status.Lane==1 && status.Position.X>1.6f,"Held analog motion");
        for(int i=0;i<58;i++) Step(null,-Vector2.UnitX);
        Require(status.Lane==0 && Math.Abs(status.Position.X)<.001f,"Changed analog direction");
        Step("Hold");
        Step("Station");
        Require(status.Phase==0 && status.Best==best,"Station control failed");
        Step("Sound");
        Require(status.Muted,"Sound toggle failed");
        marks.Add(input.Count+1);
        Step("Sound");
    }
}
