using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Diagnostics;
using System.Numerics;
using System.Text;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Sample the host call and the test loop separately. Runtime compilation
    // of the loop can happen between reads, even with no other UI activity.
    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    private static void CheckVersionPolling(Project project,Versions original,int count)
    {
        const int steps=100_000;
        long inRead=0, firstIn=-1, firstOut=-1;
        long start=Stopwatch.GetTimestamp();
        long bytes=GC.GetAllocatedBytesForCurrentThread(), last=bytes;
        for (int i=0;i<steps;i++)
        {
            long before=GC.GetAllocatedBytesForCurrentThread();
            var value=Outline.Read(project);
            long after=GC.GetAllocatedBytesForCurrentThread();
            if (firstIn<0 && after!=before) firstIn=i;
            if (firstOut<0 && before!=last) firstOut=i;
            inRead+=after-before;
            last=after;
            Require(value==original,"Outline mutated while reading");
        }
        long total=GC.GetAllocatedBytesForCurrentThread()-bytes;
        var duration=Stopwatch.GetElapsedTime(start);
        Console.WriteLine($"Outline rows={count} metadataRead100k={duration.TotalMilliseconds:F3} ms " +
            $"readBytes={inRead} firstRead={firstIn} otherBytes={total-inRead} firstOther={firstOut}");
        Require(inRead==0,"Metadata read allocated "+inRead);
    }

    private static void PollingTest(string scene,int rounds)
    {
        using var project = new Project(scene);
        var original=Outline.Read(project);
        for (int i=0;i<rounds;i++) CheckVersionPolling(project,original,checked((int)project.State.Count));
    }

    private static void WriteHierarchy(string scene,int count)
    {
        using (var stream=new StreamWriter(new FileStream(scene,FileMode.CreateNew),new UTF8Encoding(false)))
        {
            stream.Write("{\"cosmicScene\":1,\"lastId\":\""+count+"\",\"objects\":[");
            for (int i=1;i<=count;i++)
            {
                if (i>1) stream.Write(',');
                stream.Write("{\"id\":\""+i+"\",\"parent\":\""+((i%8)==1 ? 0 : i-(i-1)%8)+
                    "\",\"name\":\"Node \u03a9 "+i+"\",\"local\":[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]}");
            }
            stream.Write("]}");
        }
    }

    private static void OutlineStudy(string output,int count)
    {
        if (count is < 128 or >262144) throw new ArgumentOutOfRangeException(nameof(count));
        Directory.CreateDirectory(output);
        var scene=Path.Combine(output,"Outline.scene.json");
        WriteHierarchy(scene,count);
        using var project = new Project(scene);

        var snapshot=Outline.Load(project);
        Require(snapshot.Objects.Count==count && snapshot.RootCount==(count+7)/8,"Wrong hierarchy shape");
        for (int i=0;i<count;i++)
        {
            var obj=project.At((uint)i);
            var row=snapshot.Objects[obj.Id];
            Require(row.Name==obj.Name && row.Parent==obj.Parent && row.Flags==0,"Bad outline row");
        }
        var original=Outline.Read(project);
        CheckVersionPolling(project,original,count);

        var outputRows=new List<object>();
        void Measure(string name,int iteration,Action operation)
        {
            long managed=GC.GetAllocatedBytesForCurrentThread();
            int gen0=GC.CollectionCount(0),gen2=GC.CollectionCount(2);
            long start=Stopwatch.GetTimestamp();
            operation();
            var span=Stopwatch.GetElapsedTime(start);
            managed=GC.GetAllocatedBytesForCurrentThread()-managed;
            outputRows.Add(new { count,name,iteration,ms=span.TotalMilliseconds,managed,
                gen0=GC.CollectionCount(0)-gen0,gen2=GC.CollectionCount(2)-gen2 });
        }
        int rounds=count>65536 ? 5 : 12;
        void All()
        {
            var rows=new Dictionary<ulong,SceneObject>();
            var children=new Dictionary<ulong,List<ulong>>();
            for (uint i=0;i<count;i++)
            {
                var item=project.At(i);
                rows.Add(item.Id,item);
                if (!children.TryGetValue(item.Parent,out var list)) children.Add(item.Parent,list=[]);
                list.Add(item.Id);
            }
            Require(rows.Count==count && children.Count==snapshot.GroupCount+1,"Baseline lost nodes");
        }
        void Index() => Require(Outline.Load(project).Objects.Count==count,"Batched read lost nodes");
        for (int i=0;i<rounds;i++)
        {
            if (i%2==0) Measure("full",i,All);
            Measure("outline",i,Index);
            if (i%2!=0) Measure("full",i,All);
        }
        var visible=new Hierarchy(snapshot,[],"");
        for (int i=0;i<128;i++)
        {
            int index=(int)((long)i*(count-1)/127);
            var row=visible.Items[index];
            Require(row.Id==(ulong)(index+1) && visible.Find(row.Id)==index &&
                ReferenceEquals(row,visible.Items[index]),"Tree row identity changed");
        }
        var unicode=new Hierarchy(snapshot,[],"Ω "+count);
        Require(unicode.Items.Count==1 && unicode.Items[0].Id==(ulong)count,"Unicode name filter failed");
        var folded=new Hierarchy(snapshot,[1],"");
        Require(folded.Items.Count==count-7 && folded.Find(2)<0 && folded.Find(1)==0 &&
            folded.Find(9)==1 && folded.Items[0].Arrow.Length!=0,"Collapsed branch lost its position");
        var filtered=new Hierarchy(snapshot,[1],"#2");
        Require(filtered.Find(2)==0 && filtered.Items.Count==1 && filtered.Items[0].Id==2,"Filter missed a collapsed object");
        var item=project.At((uint)count-1);
        project.Transform(project.State.Revision,item.Id,item.Parent,Matrix4x4.CreateTranslation(3,2,1));
        var moved=Outline.Read(project);
        Require(moved.Outline==original.Outline && moved.Content!=original.Content,"Pose invalidated the hierarchy");
        project.Undo(project.State.Revision);
        Require(Outline.Read(project).SavedState==original.SavedState,"Saved marker lost on undo");
        project.Rename(project.State.Revision,item.Id,"Revised");
        Require(Outline.Read(project).Outline!=original.Outline && Outline.Load(project).Objects[item.Id].Name=="Revised",
            "Rename missed by outline");
        File.WriteAllText(Path.Combine(output,"Outline.json"),JsonSerializer.Serialize(outputRows));
        Console.WriteLine($"Outline validated {count} names, parents, Unicode, identity, 128 indexed lookups and undo");
    }
}
