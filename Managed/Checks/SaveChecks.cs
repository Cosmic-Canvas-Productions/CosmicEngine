using Cosmic;
using System.Numerics;
using System.Text;

namespace Checks;

internal static class SaveChecks
{
    private static readonly Guid Game = Guid.Parse("9385bd1a-181b-4005-96b4-9449ab6a915b");
    private static readonly SaveKey Small = new(3,0);
    private static readonly SaveKey Large = new(ulong.MaxValue,ulong.MaxValue);

    private static void Check(bool valid)
    {
        if (!valid) throw new InvalidOperationException("Save check failed");
    }

    private static void Reject<T>(Action action) where T : Exception
    {
        try { action(); }
        catch (T) { return; }
        throw new InvalidOperationException("Invalid save operation succeeded");
    }

    private static void Reject(SaveFailure code, Action action)
    {
        try { action(); }
        catch (SaveException e) when (e.Reason == code) { return; }
        throw new InvalidOperationException($"Expected save failure {code}");
    }

    private static SaveSnapshot Create()
    {
        Reject<ArgumentException>(() => new SaveBuilder(Guid.Empty,1,1));
        Reject<ArgumentOutOfRangeException>(() => new SaveBuilder(Game,1,1,new(1,127)));
        Reject<ArgumentOutOfRangeException>(() => new SaveBuilder(Game,1,2,new(1,1024)));
        Reject<ArgumentOutOfRangeException>(() => new SaveBuilder(Game,1,-1));
        Reject<ArgumentOutOfRangeException>(() => new SaveBuilder(Game,1,0,new(1,96),1));
        var exact = new SaveBuilder(Game,1,1,new(1,129));
        Reject<InvalidDataException>(() => exact.Add(Small,1,w => w.Write(42)));
        exact.Add(Small,1,w => w.Write((byte)42));
        Check(exact.Finish()[0].Payload.SequenceEqual(new byte[] { 42 }));

        var data = new SaveBuilder(Game,ulong.MaxValue,3);
        Reject<InvalidOperationException>(() => data.Finish());
        Reject<ArgumentException>(() => data.Add(default,1,_ => { }));
        Reject<ArgumentException>(() => data.Add(Small,0,_ => { }));
        Reject<InvalidOperationException>(() => data.Add(Small,1,_ => data.Add(Large,1,_ => { })));
        Reject<InvalidOperationException>(() => data.Add(Small,1,_ => data.Finish()));
        Reject<IOException>(() => data.Add(Small,1,w => { w.Write(72); throw new IOException(); }));
        Reject<EncoderFallbackException>(() => data.Add(Small,1,w => w.Write("\ud800",8)));
        Reject<InvalidDataException>(() => data.Add(Small,1,w => w.Write("A\0B",8)));
        Reject<InvalidDataException>(() => data.Add(Small,1,w => w.Write("é",1)));
        data.Add(Small,9,w =>
        {
            w.Write(false);
            w.Write(true);
            w.Write((byte)255);
            w.Write(short.MinValue);
            w.Write(ushort.MaxValue);
            w.Write(int.MinValue);
            w.Write(uint.MaxValue);
            w.Write(long.MinValue);
            w.Write(ulong.MaxValue);
            w.Write(-0f);
            w.Write(double.Epsilon);
            w.Write(new Vector2(9,8));
            w.Write(new Vector3(7,6,5));
            w.Write(new Vector4(4,3,2,1));
            w.Write(Quaternion.Identity);
            w.Write("διαδρομή 🌍",64);
            w.Write("",0);
        });
        Reject<ArgumentException>(() => data.Add(Small,1,_ => { }));
        Reject<ArgumentException>(() => data.Add(new(2,1),1,_ => { }));
        data.Add(new(3,ulong.MaxValue),1,_ => { });
        data.Add(Large,uint.MaxValue,w =>
        {
            for (int i = 0; i < 8195; ++i) w.Write((byte)i);
            w.WriteBytes(stackalloc byte[] { 10,20,30 });
        });
        var result = data.Finish();
        Reject<InvalidOperationException>(() => data.Finish());
        Reject<InvalidOperationException>(() => data.Add(Large,1,_ => { }));
        return result;
    }

    private static void Verify(SaveSnapshot snapshot)
    {
        Check(snapshot.GameId == Game && snapshot.Tick == ulong.MaxValue && snapshot.Count == 3);
        Check(!snapshot.TryGet(new(3,1),out _));
        Check(snapshot.TryGet(Small,out var row));
        Check(row.Key == Small && row.Version == 9);
        var reader = row.Open();
        Check(!reader.ReadBoolean() && reader.ReadBoolean() && reader.ReadByte() == 255);
        Check(reader.ReadInt16() == short.MinValue && reader.ReadUInt16() == ushort.MaxValue);
        Check(reader.ReadInt32() == int.MinValue && reader.ReadUInt32() == uint.MaxValue);
        Check(reader.ReadInt64() == long.MinValue && reader.ReadUInt64() == ulong.MaxValue);
        Check(float.IsNegative(reader.ReadSingle()) && reader.ReadDouble() == double.Epsilon);
        Check(reader.ReadVector2() == new Vector2(9,8) && reader.ReadVector3() == new Vector3(7,6,5));
        Check(reader.ReadVector4() == new Vector4(4,3,2,1) && reader.ReadQuaternion() == Quaternion.Identity);
        int before = reader.Remaining;
        try { reader.ReadString(4); throw new InvalidOperationException(); }
        catch (InvalidDataException) { Check(reader.Remaining == before); }
        Check(reader.ReadString(64) == "διαδρομή 🌍" && reader.ReadString(0) == "");
        reader.RequireEnd();
        Check(snapshot[1].Payload.IsEmpty && snapshot.TryGet(Large,out row) && row.Version == uint.MaxValue);
        reader = snapshot[2].Open();
        for (int i = 0; i < 8195; ++i) Check(reader.ReadByte() == (byte)i);
        Check(reader.ReadBytes(3).SequenceEqual(new byte[] {10,20,30}));
        reader.RequireEnd();
        Reject<InvalidDataException>(() => new StateReader([2]).ReadBoolean());
        Reject<InvalidDataException>(() => new StateReader([1]).ReadInt32());
        Reject<InvalidDataException>(() => new StateReader([1,0,0,0,0]).ReadString(8));
        Reject<InvalidDataException>(() => new StateReader([0xff,0xff,0xff,0xff]).ReadString(8));
        Reject<DecoderFallbackException>(() => new StateReader([2,0,0,0,0xc0,0x80]).ReadString(8));
        Reject<InvalidDataException>(() => new StateReader([1]).RequireEnd());
    }

    private static void Growth(string root)
    {
        // With only empty records the first allocation can wait all the
        // way to Finish. Commit must still have room for the envelope.
        var blank = new SaveBuilder(Game,16,2,new SaveLimits(2,160));
        blank.Add(Small,1,w => w.WriteBytes([]));
        blank.Add(Large,1,_ => { });
        var slot = new GameSaveSlot(root,Game,52);
        var before = slot.Commit(default,blank.Finish());
        var first = slot.Read().Snapshot!;
        Check(first.StoredBytes==160 && first[0].Payload.IsEmpty && first[1].Payload.IsEmpty);

        // A failed writer grows the buffer after earlier rows were sealed.
        // Retry with another payload, exactly filling the configured limit.
        var body = new byte[18823];
        new Random(5210).NextBytes(body);
        var builder = new SaveBuilder(Game,17,3,new(3,192+body.Length+8),payloadHint:1);
        builder.Add(Small,1,w => w.Write(0x0123456789abcdefUL));
        Reject<InvalidDataException>(() => builder.Add(new(3,1),2,w =>
        {
            w.WriteBytes(body);
            w.Write((byte)7);
        }));
        builder.Add(new(3,1),3,w => w.WriteBytes(body.AsSpan(0,81)));
        builder.Add(Large,4,w => w.WriteBytes(body.AsSpan(81)));
        var snapshot = builder.Finish();
        var expected = slot.Commit(before.Revision,snapshot);
        var result = slot.Read();
        Check(expected.Revision == result.Revision);
        foreach (var item in new[] { snapshot, result.Snapshot! })
        {
            Check(item.Count == 3 && item.StoredBytes == 192+body.Length+8);
            Check(item[0].Open().ReadUInt64() == 0x0123456789abcdefUL);
            Check(item[1].Version == 3 && item[1].Payload.SequenceEqual(body.AsSpan(0,81)));
            Check(item[2].Key == Large && item[2].Payload.SequenceEqual(body.AsSpan(81)));
        }
        Check(first[0].Payload.IsEmpty && first[1].Payload.IsEmpty);
    }

    private static void Many(string root)
    {
        const int count = 65536;
        var builder = new SaveBuilder(Game,17,count,payloadHint:count * 8);
        for (int i = 0; i < count; ++i)
            builder.Add(new(1,0x20000000000001UL + (uint)i),1,static w => w.Write(0x1010101010101010UL));
        var slot = new GameSaveSlot(root,Game,51);
        var saved = slot.Commit(default,builder.Finish());
        var loaded = slot.Read();
        Check(loaded.Revision == saved.Revision && loaded.Snapshot!.Count == count);
        var data = loaded.Snapshot!;
        long start = GC.GetAllocatedBytesForCurrentThread();
        ulong total = 0;
        for (int i = 0; i < count; ++i)
        {
            Check(data.TryGet(new(1,0x20000000000001UL + (uint)i),out var record));
            total += record.Open().ReadUInt64();
        }
        long allocated = GC.GetAllocatedBytesForCurrentThread() - start;
        Check(allocated == 0 && total == unchecked(0x1010101010101010UL * count));
        Console.WriteLine($"Looked up {count} saved records with {allocated} managed bytes allocated");
    }

    internal static async Task Run(string directory)
    {
        string root = Directory.CreateDirectory(Path.Combine(directory,"Saves Ω " + Guid.NewGuid().ToString("N"))).FullName;
        var data = Create();
        Verify(data);
        var slot = new GameSaveSlot(root,Game,7);
        Check(slot.Read() == default);
        Reject<ArgumentException>(() => new GameSaveSlot(root,Guid.NewGuid(),7).Commit(default,data));
        Reject(SaveFailure.Limit,() => new GameSaveSlot(root,Game,7,new(2,1000)).Commit(default,data));
        var token = new CancellationToken(canceled:true);
        Reject<OperationCanceledException>(() => slot.Read(token));
        Reject<OperationCanceledException>(() => slot.Commit(default,data,token));
        using var cancel = new CancellationTokenSource();
        var result = await slot.CommitAsync(default,data,cancel.Token);
        var read = await slot.ReadAsync(cancel.Token);
        Check(read.Revision == result.Revision && result.Revision.Latest == 1 && !result.Revision.Recovered &&
              !result.CleanupPending && !result.SyncPending && read.Snapshot!.StoredBytes == data.StoredBytes);
        var file = Path.Combine(root,Game.ToString("N"),"slot-7","save-0000000000000001.csave");
        var raw = await File.ReadAllBytesAsync(file);
        Check(raw.Length == data.StoredBytes && Convert.ToHexStringLower(raw.AsSpan(raw.Length - 32)) == result.Revision.Digest);
        Verify(read.Snapshot!);
        Reject(SaveFailure.Stale,() => slot.Commit(default,data));
        var empty = new SaveBuilder(Game,14,0).Finish();
        var next = await slot.CommitAsync(result.Revision,empty);
        var second = await slot.ReadAsync();
        Check(second.Snapshot is { Count:0, Tick:14 } && second.Revision == next.Revision);
        File.WriteAllBytes(Path.Combine(Path.GetDirectoryName(file)!,"save-0000000000000002.csave"),[1,2,3]);
        var recovered = await slot.ReadAsync();
        Check(recovered.Revision.Recovered && recovered.Revision.Latest == 2 && recovered.Revision.Selected == 1);
        Verify(recovered.Snapshot!);
        Reject(SaveFailure.Stale,() => slot.Commit(next.Revision,data));
        var latest = await slot.CommitAsync(recovered.Revision,data);
        Check(latest.Revision.Latest == 3 && latest.CleanupPending);
        var writes = Enumerable.Range(8,16).Select(i =>
            new GameSaveSlot(root,Game,(uint)i).CommitAsync(default,data,cancel.Token));
        await Task.WhenAll(writes);
        for (uint i = 8; i < 24; ++i) Verify(new GameSaveSlot(root,Game,i).Read().Snapshot!);
        Verify(data);
        Verify(slot.Read().Snapshot!);
        Growth(root);
        Many(root);
        Console.WriteLine("C# save records, Unicode, limits, retries, stale writes, cancellation, recovery and 16 concurrent slots passed");
    }
}
