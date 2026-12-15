using Cosmic.Studio;
using System.Diagnostics;
using System.IO;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private enum IdPattern { Dense, Mirrored, Opposite }
    private sealed record IndexTrial(string Pattern,int Objects,double AddMs,double ReadMs,
        double MoveMs,long BuildBytes,long ReadBytes,long MoveBytes,ulong Sum);

    // Time only the ID index. The general --outline tests also exercise
    // the native pagination, tree traversal, label changes and undo.
    private static void CheckIndex(string output,int count,bool reverse)
    {
        if(count is < 16 or > 262143) throw new ArgumentOutOfRangeException(nameof(count));
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(output))!);
        using var file=new FileStream(output,FileMode.CreateNew,FileAccess.Write);
        List<IndexTrial> rows=[];
        var patterns=Enum.GetValues<IdPattern>();
        if (reverse) Array.Reverse(patterns);
        foreach (var pattern in patterns)
        {
            ulong Id(int i)
            {
                uint n=(uint)(i+1);
                return pattern switch
                {
                    IdPattern.Dense => n,
                    IdPattern.Mirrored => i==0 ? ulong.MaxValue : n*0x100000001ul,
                    IdPattern.Opposite => ((ulong)~n<<32)|n,
                    _ => throw new ArgumentOutOfRangeException(nameof(pattern))
                };
            }

            var nodes=new Node[count];
            for(int i=0;i<count;++i)
                nodes[i]=new(Id(i),0,"Piece",(uint)(i&31),i);
            long bytes=GC.GetAllocatedBytesForCurrentThread();
            long start=Stopwatch.GetTimestamp();
            var map=new NodeMap(count,count+1);
            foreach(var node in nodes) map.Add(node);
            double fill=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            bytes=GC.GetAllocatedBytesForCurrentThread()-bytes;
            ulong sum=0;
            long before=GC.GetAllocatedBytesForCurrentThread();
            start=Stopwatch.GetTimestamp();
            for(int i=count-1;i>=0;--i)
            {
                ulong id=nodes[i].Id;
                Require(map.TryGetValue(id,out var node) && node.Id==id && node.Slot==i &&
                        node.Flags==nodes[i].Flags,"Hierarchy lookup changed a wide ID or its slot");
                sum=unchecked((sum ^ id)*1099511628211ul);
            }
            double read=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            long lookupBytes=GC.GetAllocatedBytesForCurrentThread()-before;
            Require(!map.ContainsKey(0) && !map.TryGetValue(Id(count),out _),"Unknown ID matched a live node");
            Node[] inserted=[new(Id(count),0,"Front",0,0)];
            before=GC.GetAllocatedBytesForCurrentThread();
            start=Stopwatch.GetTimestamp();
            map.Insert(0,inserted);
            double move=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            long moveBytes=GC.GetAllocatedBytesForCurrentThread()-before;
            Require(map.Count==count+1 && map.Slot(Id(count))==0,"Insert lost first node");
            for(int i=0;i<count;++i)
                Require(map.Slot(Id(i))==i+1 && map.At(i+1).Id==Id(i),"Old node was not shifted");
            before=GC.GetAllocatedBytesForCurrentThread();
            start=Stopwatch.GetTimestamp();
            map.Remove(0,1);
            move+=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            moveBytes+=GC.GetAllocatedBytesForCurrentThread()-before;
            Require(map.Count==count && !map.TryGetValue(Id(count),out _),"Removed node still visible");
            for(int i=0;i<count;++i)
                Require(map.Slot(Id(i))==i && map.At(i)==nodes[i],"Remove did not restore hierarchy slots");
            Require(lookupBytes==0 && moveBytes==0,
                    $"{pattern} ID reads allocated {lookupBytes} bytes and slot changes {moveBytes} bytes");
            rows.Add(new(pattern.ToString(),count,fill,read,move,bytes,lookupBytes,moveBytes,sum));
            Console.WriteLine(FormattableString.Invariant(
                $"{pattern} {count} nodes. Index {fill:F4} ms, read {read:F4} ms, insert + remove {move:F4} ms. Signature {sum:x16}"));
        }
        JsonSerializer.Serialize(file,rows);
        MixedOutline();
        WrappedOutline();
        MergedOutline();
    }

    // Mix direct and wide IDs in the same live list, including IDs at
    // either edge of the direct window and the entire 64-bit range.
    // Multi-range replacements can move a surviving row in either
    // direction. A removed ID can reappear with new metadata elsewhere.
    private static void MergedOutline()
    {
        const int capacity=2048;
        var map=new NodeMap(0,capacity);
        var random=new Random(117);
        static ulong Key(int i)=>i<capacity ? (ulong)i+1 :
            (i&1)==0 ? ulong.MaxValue-(ulong)(i-capacity) : ((ulong)i<<32)|(uint)i;
        static Node Make(ulong id,int i,int version)=>new(id,0,"Item",(uint)version,i);
        var universe=Enumerable.Range(0,capacity*2).Select(Key).ToArray();
        random.Shuffle(universe.AsSpan());
        var expected=universe.Take(capacity).Select((id,i)=>Make(id,i,0)).ToList();
        map.Insert(0,expected.ToArray());

        void Verify()
        {
            Require(map.Count==expected.Count,"Wrong merged outline size");
            for (int i=0;i<expected.Count;++i)
            {
                var wanted=expected[i];
                Require(map.At(i)==wanted && map.Slot(wanted.Id)==i && map[wanted.Id]==wanted,
                    "An edit moved or changed the wrong row");
            }
        }
        // A new key and a moved key in different ranges at full capacity.
        OutlineRange[] rewrite=[new(0,1,1),new(capacity-2,1,1)];
        Node[] before=[expected[0],expected[^2]];
        Node[] after=[Make(expected[^2].Id,0,1),Make(universe[^1],capacity-2,1)];
        map.Merge(rewrite,after,capacity);
        expected[0]=after[0];
        expected[^2]=after[1];
        Require(!map.ContainsKey(before[0].Id),"A removed key stayed in the outline");
        Verify();
        map.Merge(rewrite,before,capacity);
        expected[0]=before[0];
        expected[^2]=before[1];
        Verify();

        // Build an independent list while preparing the compact patch.
        // Leave exact start indices to the final list, even when an
        // earlier insertion moves a later deletion past the old end.
        int ranges=0;
        for (int pass=1;pass<=256;++pass)
        {
            var next=new List<Node>(capacity);
            var changes=new List<OutlineRange>(128);
            var fresh=new List<Node>();
            var removed=new List<ulong>();
            int read=0;
            void Keep(int amount)
            {
                for (int i=0;i<amount;++i) next.Add(expected[read++] with { Slot=next.Count });
            }
            int parts=pass%8==0 ? 128 : random.Next(2,65);
            for (int i=0;i<parts && read<expected.Count;++i)
            {
                Keep(Math.Min(expected.Count-read,random.Next(12)));
                int drop=Math.Min(expected.Count-read,random.Next(7));
                for (int j=0;j<drop;++j) removed.Add(expected[read++].Id);
                int free=capacity-next.Count-(expected.Count-read);
                int put=Math.Min(free,random.Next(7));
                if (put+drop==0) continue;
                changes.Add(new(next.Count,drop,put));
                for (int j=0;j<put;++j) next.Add(default);
            }
            Keep(expected.Count-read);
            if (changes.Count==0) continue;
            ranges+=changes.Count;
            var used=next.Select(n=>n.Id).ToHashSet();
            random.Shuffle(universe.AsSpan());
            int candidate=0;
            foreach (var change in changes)
            {
                for (int j=0;j<change.Inserted;++j)
                {
                    while (!used.Add(universe[candidate])) ++candidate;
                    int slot=change.First+j;
                    var row=Make(universe[candidate++],slot,pass+1);
                    next[slot]=row;
                    fresh.Add(row);
                }
            }
            map.Merge(changes.ToArray(),fresh.ToArray(),next.Count);
            expected=next;
            Verify();
            foreach (ulong key in removed) Require(map.ContainsKey(key)==used.Contains(key),"Stale merged key");
        }
        Require(ranges>4096,"Insufficient structural patches");
        map.Merge([new(0,expected.Count,0)],[],0);
        Require(map.Count==0 && !universe.Any(map.ContainsKey),"Merging an empty outline retained keys");
        Console.WriteLine($"Verified {ranges} mixed outline ranges and replacement at full capacity");
    }

    private static void MixedOutline()
    {
        const int capacity=4096;
        var map=new NodeMap(0,capacity);
        var expected=new List<ulong>(capacity);
        var generator=new Random(271828);
        int sequence=0;
        ulong NextId()
        {
            uint value=(uint)++sequence;
            return (value%6) switch
            {
                1 => ulong.MaxValue-value+1,
                2 => value,
                3 => value*0x100000001ul,
                4 => capacity+value,
                5 => ((ulong)~value<<32)|value,
                _ => 1ul<<55|value
            };
        }
        void Insert(int at,params ulong[] ids)
        {
            map.Insert(at,ids.Select((id,i)=>new Node(id,0,"Mixed",0,at+i)).ToArray());
            expected.InsertRange(at,ids);
        }
        void Verify()
        {
            Require(map.Count==expected.Count && !map.ContainsKey(0),"Invalid mixed hierarchy size");
            for (int i=0;i<expected.Count;++i)
            {
                ulong id=expected[i];
                Require(map.Slot(id)==i && map.At(i).Id==id && map.TryGetValue(id,out var node) &&
                    node.Slot==i && map[id].Id==id,"Moving nodes changed an ID or slot");
            }
        }
        Insert(0,1,capacity,capacity+1,NextId());
        for(int op=0;op<512;++op)
        {
            int length=generator.Next(1,13);
            if(expected.Count<length || expected.Count+length<=capacity && generator.Next(3)!=0)
            {
                var ids=new ulong[length];
                for(int i=0;i<length;++i) ids[i]=NextId();
                Insert(generator.Next(expected.Count+1),ids);
            }
            else
            {
                int start=generator.Next(expected.Count-length+1);
                map.Remove(start,length);
                for(int i=0;i<length;++i)
                    Require(!map.ContainsKey(expected[start+i]),"A removed ID stayed live");
                expected.RemoveRange(start,length);
            }
            Verify();
        }
        var previous=expected.ToArray();
        map.Remove(0,map.Count);
        expected.Clear();
        Verify();
        Array.Reverse(previous);
        Insert(0,previous);
        Verify();
    }

    // Exhaust the collision and deletion cases at a tiny, full index.
    // Hashes are randomized by .NET. Generate valid IDs that all start
    // near the end of this table so their probe sequence wraps to zero.
    private static void WrappedOutline()
    {
        const int capacity=41;
        const int length=capacity+capacity/2+1;
        var ids=new List<ulong>(capacity);
        for (ulong id=1ul<<32;ids.Count<capacity;++id)
        {
            uint hash=unchecked((uint)HashCode.Combine((uint)id,(uint)(id>>32)));
            if ((int)(((ulong)hash*length)>>32)==length-3) ids.Add(id);
        }
        var map=new NodeMap(0,capacity);
        void Insert(int at,ulong key)
        {
            map.Insert(at,[new(key,0,"Wrap",1,at)]);
        }
        void Verify()
        {
            Require(map.Count==ids.Count && !map.ContainsKey(0),"Invalid wrapped index size");
            for (int i=0;i<ids.Count;++i)
                Require(map.Slot(ids[i])==i && map.At(i).Id==ids[i] && map[ids[i]].Slot==i,
                    "Removing a collision lost another key");
        }
        foreach (ulong id in ids) Insert(map.Count,id);
        Verify();
        for (int pass=0;pass<4;++pass)
        {
            // Alternating deletion positions move keys past zero. Reinsert
            // the same IDs in a different order with stale values nearby.
            var old=ids.ToArray();
            while (ids.Count!=0)
            {
                int i=pass switch {0=>0,1=>ids.Count-1,2=>ids.Count/2,_=>(ids.Count*7/11)};
                ulong key=ids[i];
                ids.RemoveAt(i);
                map.Remove(i,1);
                Require(!map.ContainsKey(key),"A deleted ID survived in a wrapped cluster");
                Verify();
            }
            foreach (ulong id in old)
            {
                int i=ids.Count/2;
                Insert(i,id);
                ids.Insert(i,id);
                Verify();
            }
        }
        Console.WriteLine("Wrapped ID collisions survived four full removal and refill passes");
    }
}
