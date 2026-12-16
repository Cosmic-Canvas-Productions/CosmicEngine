using Cosmic;
using System.Numerics;
using System.Runtime.InteropServices;

sealed partial class Trial
{
    private static void Motion(BinaryWriter motion,Project project,Status state,AnimationSample pose)
    {
        // Feed the cooked native pose sampler with the real root and both committed clip clocks.
        motion.Write(state.Phase);
        motion.Write(state.Run);
        var root=project.Find(1).World;
        motion.Write(MemoryMarshal.AsBytes(new ReadOnlySpan<Matrix4x4>(in root)));
        void Clock(AnimationTime time)
        {
            motion.Write(time.Clip);
            motion.Write(time.Loop?1:0);
            motion.Write(time.Tick);
        }
        Clock(pose.From);
        Clock(pose.To);
        motion.Write(pose.Weight);
    }

    private void Arrivals()
    {
        const int end=6121;
        var source=captures.Single(x=>x.Tick==end-97);
        using var keys=new BinaryWriter(File.Open(Path.Combine(results,"Landings.bin"),FileMode.CreateNew));
        using var play=Open(1);
        using var resumed=Open(3);
        var slot=new GameSaveSlot(Directory.CreateDirectory(Path.Combine(results,"Saves")).FullName,id,7);
        var log=new List<string>{"age,endHeight,landing,highest,world,ui,audio"};
        int checks=0,frames=0;
        for(int age=0;age<=96;age++)
        {
            play.Play(play.State.Revision,source.Progress);
            Mark? arrival=null;
            float highest=0;
            for(int t=source.Tick+1;t<=end+256;t++)
            {
                var action=t==end-age ? play.Actions.Sample(null,["Launch"]):default;
                play.Advance(play.State.Revision,1,default,action);
                var state=Read(play);
                var rev=play.State.Revision;
                var sound=play.ReadSound(rev);
                Require(play.TryReadAnimation(rev,1,out var hero),"Missing landing");
                Require(sound.Clipped==0 && sound.Ignored==0 && sound.Last.Refused==0 &&
                        sound.Last.Stolen==0 && play.ScriptAllocatedBytes==0,"Audio or allocation while landing");
                Require(state.Phase==(t<end?2:4) && state.Won==(t>=end),"Arrival changed the race result");
                Motion(keys,play,state,hero.Animation);
                ++frames;
                float u=Math.Clamp((t-end+age)/96f,0,1);
                Require(Math.Abs(state.Position.Y-5.24f*u*(1-u))<1e-6f,$"Jump interrupted at age {age}, tick {t}");
                highest=Math.Max(highest,state.Position.Y);
                if(t==end)
                {
                    arrival=Inspect(play);
                    Require(state is {Stars:35,Hits:1,Lane:0,Jumps:10,Won:true},"Missing airborne win");
                    slot.Commit(slot.Read().Revision,arrival.Progress);
                    var read=slot.Read();
                    Require(!read.Revision.Recovered,"Used a backup instead of the current landing");
                    resumed.Play(resumed.State.Revision,read.Snapshot!);
                    Compare(Inspect(resumed),arrival,end);
                    ++checks;
                }
                else if(t>end)
                {
                    resumed.Advance(resumed.State.Revision,1,default);
                    Require(resumed.ScriptAllocatedBytes==0,"Resumed landing allocated");
                    if(t==end+1 || t==end+96-age || t==end+97-age || t==end+109-age ||
                       t==end+122-age || t==end+213-age || t==end+256)
                    {
                        Compare(Inspect(resumed),Inspect(play),end);
                        ++checks;
                    }
                }
            }
            var last=Inspect(play);
            Require(last.Motion.Animation.To.Clip==2 && last.Frame.Position.Y==0 && highest>1.3f,
                    "Landing never reached the winner wave");
            log.Add($"{age},{arrival!.Frame.Position.Y:R},{end+96-age},{highest:R},{last.World:x16},{last.UI.Hash:x16},{last.Meter.Hash:x16}");
            play.Stop(play.State.Revision);
            resumed.Stop(resumed.State.Revision);
        }
        File.WriteAllLines(Path.Combine(results,"Landings.csv"),log);
        Console.WriteLine($"Passed 97 airborne saves, {frames} frames, {checks} comparisons and {checks*objects} complete pose pairs");
    }

    private void Controls()
    {
        for(int i=0;i<42;i++)
        {
            Step(i%2==0?"Retry":"Station");
            Require(status.Phase==(i%2==0?1:0) && status.Run==0,"Reset failed");
        }
        for(int i=0;i<24;i++) Step("Retry");
        for(int i=0;i<239;i++) Step();
        Require(status.Phase==1,"Repeated input shortened countdown");
        Step("Station");
        Require(status.Phase==0,"Late cancellation failed");
        var random=new Random(47103);
        for(int trip=0;trip<7;trip++)
        {
            Step("Launch");
            int start=input.Count;
            marks.UnionWith([start,start+1,start+60,start+239,start+240,start+241,start+251]);
            for(int i=0;i<240;i++) Step();
            int score=status.Best;
            Require(status.Phase==2 && status.Run==0,"Unable to start run after cancellation");
            for(int i=0;i<2240 && status.Phase!=4;i++)
            {
                if(i%215==42) marks.Add(input.Count+1);
                var choice=random.Next(37);
                string? tap=choice switch {
                    0=>"Hold",1=>"Sound",<6=>"Port",<10=>"Starboard",<15=>"Launch",_=>null
                };
                float stick=(random.Next(9)-4)*.25f;
                int before=status.Run;
                int phase=status.Phase;
                Step(tap,new(stick,0));
                Require(status.Lane is >=-1 and <=1 && Math.Abs(status.Position.X)<=1.651f &&
                    status.Position.Y is >=0 and <=1.311f && status.Best>=score && status.Stars+status.Hits<=status.Crossed,
                    $"Bad route invariant after {tap} at {input.Count}");
                if(phase==3) Require(status.Run==before,"Pause advanced time");
            }
            Step("Station");
            Require(status.Phase==0 && status.Run==0 && status.Best>=score,"Home did not reset the round");
            marks.Add(input.Count);
        }
        Console.WriteLine("Passed rapid resets, countdown cancellation, seven randomized courses and analog control");
    }
}
