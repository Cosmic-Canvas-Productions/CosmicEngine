namespace Cosmic;

/// <summary>
/// Opt a persistent behaviour into retaining its record when leaving a registered level.
/// On return the new instance reads the saved record before OnStart, with the original
/// departure tick. Other behaviours still start from the destination's authored defaults.
/// </summary>
public interface ILevelState : ISaveState { }

internal sealed unsafe partial class Dispatcher
{
    internal bool HasLevelState { get; }

    // The last ILevelState declaration may have been removed from the game.
    // Validate its entire old directory before invoking any game reader. Only
    // explicit retirements can remove payloads. An empty visit has no owner.
    private bool RetireLevelMemory(SaveSnapshot? restore)
    {
        if (HasLevelState || restore==null || (restore.Options&RestoreOptions.ApplyDeclaredChanges)==0 ||
            scope.Levels is not { Current: not LevelLibrary.External } levels ||
            !restore.TryGet(GameSaveKeys.LevelMemory,out var record)) return false;
        var old=new LevelMemory(levels,restore.Options,migrations);
        var reader=record.Open();
        old.ReadState(ref reader,record.Version,restore.Tick);
        reader.RequireEnd();
        if (old.HasRecords) throw new InvalidDataException("A saved level still has unretired components");
        return true;
    }

    // The travelling generation owns immutable byte arrays, never a departed scene,
    // service, script object, physics body or callback. A candidate may discard its
    // copies at any point without removing the current world's return data.
    internal sealed class LevelMemory(LevelActions active,RestoreOptions options,
        SaveRecordMigrationAttribute[] migrations) : ISaveState
    {
        private sealed record Image(uint Id,ulong Tick,SaveRow[] Rows,byte[] Bytes);
        private Image[] dormant=[];
        private Image? returning;
        public uint StateVersion=>GameSaveKeys.LevelMemoryVersion;
        internal bool HasRecords=>Array.Exists(dormant,static image=>image.Rows.Length!=0);
        internal bool Changed { get; private set; }

        internal int PayloadBytes
        {
            get
            {
                int bytes=4;
                foreach (var image in dormant) bytes+=Cost(image);
                return bytes;
            }
        }

        private static int Cost(Image image)=>20+image.Bytes.Length+24*image.Rows.Length;

        internal LevelMemory Cross(Dispatcher previous,LevelActions destination)
        {
            var next=new LevelMemory(destination,options,migrations);
            int space=SaveLimits.Maximum.MaxBytes-4;
            int records=SaveLimits.Maximum.MaxRecords;
            var keep=new List<Image>(dormant.Length+1);
            foreach (var image in dormant)
            {
                if (image.Id==destination.Current) next.returning=image;
                else
                {
                    space-=Cost(image);
                    records-=image.Rows.Length;
                    keep.Add(image);
                }
            }
            int count=0;
            foreach (ref readonly var item in previous.saved.AsSpan())
                if (item.Instance is ILevelState) ++count;
            // A visited room can gain its first retained script in a later
            // build. An empty visit still distinguishes return from first entry.
            space-=20+24*count;
            if (space<0 || count>records) throw new InvalidDataException("Level memory exceeds the save format limit");
            ulong departed=checked((previous.RestoredTick ?? 0)+destination.Origin);
            Image outgoing;
            if (count==0) outgoing=new(active.Current,departed,[],[]);
            else
            {
                var rows=new SaveRow[count];
                var data=new SaveBuffer(0,0,space,0) { GameTick=departed };
                int position=0;
                try
                {
                    foreach (ref readonly var item in previous.saved.AsSpan())
                    {
                        if (item.Instance is not ILevelState script) continue;
                        int start=data.Position;
                        uint version=script.StateVersion;
                        if (version==0) throw new InvalidDataException("Level state version must be positive");
                        script.WriteState(new(data));
                        rows[position++]=new(item.Key,version,start,data.Position-start);
                    }
                }
                catch (Exception error) when (error is not OutOfMemoryException)
                {
                    throw new InvalidOperationException($"Could not retain level {active.Current}. {error.Message}",error);
                }
                outgoing=new(active.Current,departed,rows,data.Data.AsSpan(0,data.Position).ToArray());
            }
            if (outgoing.Id==destination.Current) next.returning=outgoing;
            else keep.Add(outgoing);
            keep.Sort(static (a,b)=>a.Id.CompareTo(b.Id));
            next.dormant=keep.ToArray();
            return next;
        }

        internal void Resume(Dispatcher target,ref uint binding)
        {
            if (returning is not { } image) return;
            // Validate every identity before allowing any gameplay deserializer to run.
            int cursor=0;
            for (int i=0;i<target.saved.Length;++i)
            {
                ref readonly var participant=ref target.saved[i];
                if (participant.Instance is not ILevelState script) continue;
                binding=participant.Binding;
                if (cursor==image.Rows.Length || image.Rows[cursor].Key.CompareTo(participant.Key)>0)
                {
                    if ((options&RestoreOptions.InitializeNewComponents)==0)
                        throw new InvalidDataException($"Missing retained record for level {image.Id}, record ({participant.Key.Type}, {participant.Key.Owner})");
                    continue;
                }
                ref readonly var record=ref image.Rows[cursor];
                if (participant.Key!=record.Key) throw Unmatched(record);
                RequireVersion(script,record.Key,record.Version,script.StateVersion);
                ++cursor;
            }
            if (cursor!=image.Rows.Length) throw Unmatched(image.Rows[cursor]);
            // A visit marker alone initializes newly introduced scripts. It
            // has no restored instances and needs no per-binding bitmap.
            if (image.Rows.Length!=0)
            {
                target.scope.LevelDepartureTick=image.Tick;
                target.scope.ResumedComponents=new bool[target.instances.Length];
            }
            cursor=0;
            foreach (ref readonly var participant in target.saved.AsSpan())
            {
                if (participant.Instance is not ILevelState) continue;
                binding=participant.Binding;
                if (cursor==image.Rows.Length || image.Rows[cursor].Key!=participant.Key)
                {
                    if (participant.Instance is INewSaveState fresh) fresh.InitializeState(image.Tick);
                    continue;
                }
                ref readonly var record=ref image.Rows[cursor++];
                var reader=new StateReader(image.Bytes.AsSpan(record.Offset,record.Length));
                participant.Instance.ReadState(ref reader,record.Version,image.Tick);
                reader.RequireEnd();
                target.scope.ResumedComponents![binding]=true;
            }
            returning=null;

            InvalidDataException Unmatched(SaveRow record)=>new(
                $"No retained participant for level {image.Id}, record ({record.Type}, {record.Owner})");
        }

        public void WriteState(StateWriter writer)
        {
            writer.Write(dormant.Length);
            foreach (var image in dormant)
            {
                writer.Write(image.Id);
                writer.Write(image.Tick);
                writer.Write(image.Rows.Length);
                writer.Write(image.Bytes.Length);
                foreach (ref readonly var row in image.Rows.AsSpan())
                {
                    writer.Write(row.Type);
                    writer.Write(row.Owner);
                    writer.Write(row.Version);
                    writer.Write(row.Length);
                }
                writer.WriteBytes(image.Bytes);
            }
        }

        public void ReadState(ref StateReader reader,uint version,ulong savedTick)
        {
            int count=reader.ReadInt32();
            if (version is not (1 or GameSaveKeys.LevelMemoryVersion) || (uint)count>LevelLibrary.MaximumLevels)
                throw new InvalidDataException("Invalid level memory header");
            var restored=new List<Image>(count);
            uint previous=0;
            int remaining=SaveLimits.Maximum.MaxRecords;
            for (int i=0;i<count;++i)
            {
                uint id=reader.ReadUInt32();
                ulong tick=reader.ReadUInt64();
                int records=reader.ReadInt32(),length=reader.ReadInt32();
                if (id==LevelLibrary.External || id==active.Current || (i!=0 && previous>=id) || tick>savedTick ||
                    records<(version==1 ? 1 : 0) || records>remaining || length<0 || 24L*records+length>reader.Remaining)
                    throw new InvalidDataException("Invalid or missing retained level");
                remaining-=records;
                previous=id;
                var rows=new SaveRow[records];
                int offset=0;
                SaveKey last=default;
                for (int j=0;j<records;++j)
                {
                    var key=new SaveKey(reader.ReadUInt64(),reader.ReadUInt64());
                    uint schema=reader.ReadUInt32();
                    int size=reader.ReadInt32();
                    if (!GameSaveKeys.IsComponent(key) || key.CompareTo(last)<=0 || schema==0 ||
                        (uint)size>length-offset) throw new InvalidDataException("Invalid retained component");
                    last=key;
                    rows[j]=new(key,schema,offset,size);
                    offset+=size;
                }
                if (offset!=length) throw new InvalidDataException("Invalid retained payload length");
                var bytes=reader.ReadBytes(length);
                var image=Upgrade(id,tick,rows,bytes);
                if (active.Library.Contains(id)) restored.Add(image);
                else if (image.Rows.Length!=0 || (options&RestoreOptions.ApplyDeclaredChanges)==0)
                    throw new InvalidDataException($"Missing retained level {id}");
                else Changed=true;
            }
            dormant=restored.ToArray();
        }

        private Image Upgrade(uint id,ulong tick,SaveRow[] rows,ReadOnlySpan<byte> bytes)
        {
            if (rows.Length==0 || (options&RestoreOptions.ApplyDeclaredChanges)==0 || migrations.Length==0)
                return new(id,tick,rows,bytes.ToArray());
            var moves=new Dictionary<(SaveKey,uint),SaveRecordChange>();
            foreach (var migration in migrations)
                if (migration.Level==id) moves[(migration.Change.Source,migration.Change.Version)]=migration.Change;
            if (moves.Count==0) return new(id,tick,rows,bytes.ToArray());
            int count=0,total=0;
            foreach (var row in rows)
            {
                var key=row.Key;
                if (moves.TryGetValue((key,row.Version),out var move))
                {
                    Changed=true;
                    if (move.Destination==null) continue;
                    key=move.Destination.Value;
                }
                rows[count++]=new(key,row.Version,row.Offset,row.Length);
                total+=row.Length;
            }
            if (count==0) return new(id,tick,[],[]);
            Array.Resize(ref rows,count);
            Array.Sort(rows,static (a,b)=>a.Key.CompareTo(b.Key));
            var payload=new byte[total];
            int cursor=0;
            for (int i=0;i<count;++i)
            {
                var row=rows[i];
                if (i!=0 && row.Key==rows[i-1].Key)
                    throw new InvalidDataException("Two retained components would share an identity");
                bytes.Slice(row.Offset,row.Length).CopyTo(payload.AsSpan(cursor));
                rows[i]=new(row.Key,row.Version,cursor,row.Length);
                cursor+=row.Length;
            }
            return new(id,tick,rows,payload);
        }
    }
}
