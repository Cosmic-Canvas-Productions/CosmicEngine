using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Distinct types deliberately have the same legacy folded 32-bit hash.
[Script(2832)]
public sealed class IdentityProbe : Behaviour
{
    [Observe(1)] public int Low;
    [Observe(2)] public int High;

    public override void OnStart(ScriptContext item)
    {
        Low=unchecked((int)item.ObjectId);
        High=unchecked((int)(item.ObjectId>>32));
    }
}

[Script(0x100000b11ul)]
public sealed class IdentityCounter : Behaviour
{
    [Observe(1)] public int Value;
    public override void FixedUpdate(ScriptContext item) =>
        Value=unchecked((int)(item.ObjectId+item.Time.Tick));
}

internal static class WideIdChecks
{
    private enum Pattern { Dense, Mirrored, Opposite, NearMaximum, StrideTwo, Sparse, Mixed }
    private sealed record Result(string Pattern,int Objects,int Watches,double OpenMs,
                                 double PlayMs,long PlayBytes,double ReadMs,long ReadBytes,ulong Sum);

    private static ulong Id(Pattern pattern, int i)
    {
        uint index=(uint)(i+1);
        return pattern switch
        {
            Pattern.Dense => index,
            Pattern.NearMaximum => ulong.MaxValue-(ulong)i,
            Pattern.StrideTwo => ulong.MaxValue-2ul*(ulong)i,
            Pattern.Sparse => 3ul*index,
            Pattern.Mixed => (i&1)==0 ? index : ulong.MaxValue-index,
            Pattern.Mirrored => i==0 ? ulong.MaxValue : index*0x100000001ul,
            Pattern.Opposite => ((ulong)~index<<32)|index,
            _ => throw new ArgumentOutOfRangeException(nameof(pattern))
        };
    }

    private static void Write(Stream stream,Pattern pattern,int count)
    {
        using var writer=new Utf8JsonWriter(stream);
        static string Number(ulong id) => id.ToString(CultureInfo.InvariantCulture);
        writer.WriteStartObject();
        writer.WriteNumber("cosmicScene",1);
        writer.WriteString("lastId",Number(pattern==Pattern.Dense ? (ulong)count : ulong.MaxValue));
        writer.WriteStartArray("objects");
        // Interleave high and low ordinals so storage order and key order differ.
        for(int n=0;n<count;++n)
        {
            int i=(n&1)==0 ? n/2 : count-1-n/2;
            writer.WriteStartObject();
            writer.WriteString("id",Number(Id(pattern,i)));
            writer.WriteString("parent","0");
            writer.WriteString("name","Probe");
            writer.WriteStartArray("local");
            for(int j=0;j<16;++j) writer.WriteNumberValue(j%5==0 ? 1 : 0);
            writer.WriteEndArray();
            writer.WriteStartArray("scripts");
            writer.WriteStringValue("2832");
            if ((i&1)==0) writer.WriteStringValue(Number(0x100000b11ul));
            writer.WriteEndArray();
            writer.WriteEndObject();
        }
        writer.WriteEndArray();
        writer.WriteEndObject();
    }

    private static void Missing(Project project,Revision revision,ulong id,ulong script)
    {
        try { project.Observe(revision,id,script); }
        catch(InvalidOperationException) { return; }
        throw new InvalidOperationException("Stale or unknown instance matched another script");
    }

    // Each call returns the complete observation schema for one
    // component. Cover short final batches and the two different widths.
    private static ulong ReadBatch(Project game,Revision stamp,Pattern pattern,int count,ulong[] ids,
        ulong[] others,ScriptField[] pair,ScriptField[] counter)
    {
        ulong sum=0;
        for(int start=0;start<count;start+=ids.Length)
        {
            int length=Math.Min(count-start,ids.Length);
            int even=(length+1)/2;
            for(int j=0;j<length;++j)
            {
                ids[j]=Id(pattern,start+j);
                if((j&1)==0) others[j/2]=ids[j];
            }
            Check(game.ReadObservations(stamp,2832,ids.AsSpan(0,length),pair)==2*length &&
                  game.ReadObservations(stamp,0x100000b11ul,others.AsSpan(0,even),counter)==even,
                  "Incorrect observation count");
            for(int j=0;j<length;++j)
            {
                ulong id=ids[j];
                Check(pair[2*j].Integer==unchecked((int)id) && pair[2*j+1].Integer==unchecked((int)(id>>32)),
                      "Wrong object in observation batch");
                if((j&1)==0)
                    Check(counter[j/2].Integer==unchecked((int)(id+3)),"Wrong component in observation batch");
                sum=unchecked((sum ^ id)*1099511628211ul);
            }
        }
        return sum;
    }

    private static Result Measure(string path,Pattern pattern,int count,string? copy,bool batch)
    {
        long start=Stopwatch.GetTimestamp();
        using var game=new Project(path,typeof(IdentityProbe).Assembly,true,1);
        double open=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        Revision Now()=>game.State.Revision;
        Check(game.State.Count==count && game.HasObservations,"Incomplete ID scene");
        Revision edit=Now();
        long bytes=GC.GetAllocatedBytesForCurrentThread();
        start=Stopwatch.GetTimestamp();
        game.Play(edit);
        double play=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        bytes=GC.GetAllocatedBytesForCurrentThread()-bytes;
        game.Advance(Now(),3);
        Check(game.ScriptAllocatedBytes==0,"ID script allocated during the tick");
        var revision=Now();
        ulong sum=0;
        ulong[] ids=batch ? new ulong[1024] : [];
        ulong[] even=batch ? new ulong[512] : [];
        ScriptField[] left=batch ? new ScriptField[2048] : [];
        ScriptField[] right=batch ? new ScriptField[512] : [];
        if (batch)
            ReadBatch(game,revision,pattern,Math.Min(1024,count),ids,even,left,right);
        long before=GC.GetAllocatedBytesForCurrentThread();
        start=Stopwatch.GetTimestamp();
        if (batch) sum=ReadBatch(game,revision,pattern,count,ids,even,left,right);
        else
        {
            for(int i=0;i<count;++i)
            {
                ulong id=Id(pattern,i);
                var pair=game.Observe(revision,id,2832);
                Check(pair.Length==2 && pair[0].Integer==unchecked((int)id) &&
                      pair[1].Integer==unchecked((int)(id>>32)),"Wrong object observed");
                if ((i&1)==0)
                {
                    var other=game.Observe(revision,id,0x100000b11ul);
                    Check(other.Length==1 && other[0].Integer==unchecked((int)(id+3)),
                          "Other script returned a different live object");
                }
                sum=unchecked((sum ^ id)*1099511628211ul);
            }
        }
        double read=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        before=GC.GetAllocatedBytesForCurrentThread()-before;
        if (batch && System.Runtime.CompilerServices.RuntimeFeature.IsDynamicCodeCompiled)
            Check(before==0,"Managed allocations in a warm observation batch");
        ulong first=Id(pattern,0);
        Missing(game,revision,first,2833);
        Missing(game,revision,0,2832);
        Missing(game,revision,Id(pattern,1),0x100000b11ul);
        Missing(game,edit,first,2832);
        game.Stop(Now());
        Missing(game,revision,first,2832);
        if (copy!=null)
        {
            game.SetScripts(Now(),first,[]);
            Check(game.Find(first).Scripts.Length==0,"Failed to detach wide ID scripts");
            game.Undo(Now());
            Check(game.Find(first).Scripts.SequenceEqual([2832ul,0x100000b11ul]),"Undo lost a wide ID");
            game.SaveNew(Now(),copy);
        }
        return new(pattern.ToString(),count,count+(count+1)/2,open,play,bytes,read,before,sum);
    }

    internal static void Ranges(string folder)
    {
        foreach (var pattern in new[]{Pattern.NearMaximum,Pattern.StrideTwo,Pattern.Sparse,Pattern.Mixed})
        {
            string path=Path.Combine(folder,"Range-"+Guid.NewGuid().ToString("N")+".json");
            using (var file=new FileStream(path,FileMode.CreateNew,FileAccess.Write)) Write(file,pattern,257);
            var first=Measure(path,pattern,257,null,false);
            var second=Measure(path,pattern,257,null,true);
            Check(first.Sum==second.Sum,"Batch changed a sparse ID");
        }
        Console.WriteLine("Direct and sparse script lookups, alternating IDs and the maximum ID passed");
    }

    internal static void Run(string output,int count,bool reverse,bool batch)
    {
        if(count is < 2 or > 65536) throw new ArgumentOutOfRangeException(nameof(count));
        string directory=Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(output))!).FullName;
        using var results=new FileStream(output,FileMode.CreateNew,FileAccess.Write);
        List<Result> entries=[];
        Pattern[] patterns=[Pattern.Dense,Pattern.Mirrored,Pattern.Opposite];
        if (reverse) Array.Reverse(patterns);
        foreach (var pattern in patterns)
        {
            string path=Path.Combine(directory,"Identity-"+Guid.NewGuid().ToString("N")+".json");
            string? copy=count<=4096 ? path+".copy" : null;
            var file=new FileStream(path,FileMode.CreateNew,FileAccess.Write);
            try
            {
                using(file) Write(file,pattern,count);
                var result=Measure(path,pattern,count,copy,batch);
                entries.Add(result);
                if(copy!=null)
                {
                    var second=Measure(copy,pattern,count,null,batch);
                    Check(second.Sum==result.Sum,"Reload changed object identity");
                }
                Console.WriteLine(FormattableString.Invariant(
                    $"{pattern} {count} objects, {result.Watches} watches, play {result.PlayMs:F4} ms, read {result.ReadMs:F4} ms, signature {result.Sum:x16}"));
            }
            finally
            {
                File.Delete(path);
                if(copy!=null) File.Delete(copy);
            }
        }
        JsonSerializer.Serialize(results,entries);
    }
}
