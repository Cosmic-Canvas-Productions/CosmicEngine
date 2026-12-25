using Cosmic;
using System.Reflection;
using System.Text.Json;

internal static unsafe partial class Program
{
    private sealed class SaveOptions
    {
        internal string? DirectoryName, Game, Slot, Expected, ProfileName, RestoreMode, MaxRecords, MaxBytes;
        internal string? ImportPath,ExportPath;
        internal bool Resume, Info, Profile, Off, TrustLegacyClips;

        internal static string Once(string? previous,string value) => previous == null && !string.IsNullOrWhiteSpace(value)
            ? value : throw new ArgumentException("Supply a single nonempty checkpoint option");

        private static string LocalSaves()
        {
            string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            if (string.IsNullOrEmpty(local)) throw new IOException("Unable to find the local game save folder");
            return Directory.CreateDirectory(Path.Combine(local,"Cosmic","Saves")).FullName;
        }

        // Ordinary interactive launches opt in through an assembly
        // attribute. A recording, replay or automated frame run stays
        // independent of local progress unless explicitly configured.
        internal PlayerSave? Open(BuiltGame? built, Assembly? scripts, bool explicitScripts,
                                  bool interactive, bool inputTrace, bool snapshot, bool allowRequests,
                                  out Guid traceGame)
        {
            traceGame=Guid.Empty;
            bool configured = DirectoryName != null || Slot != null || Expected != null ||
                              Resume || Info || Profile || ProfileName!=null || RestoreMode!=null ||
                              MaxRecords!=null || MaxBytes!=null || TrustLegacyClips || ImportPath!=null || ExportPath!=null;
            // Studio projects can bind a local recording to a game without
            // enabling a checkpoint store or touching the user's progress.
            if (Game!=null && !configured && inputTrace && built==null && explicitScripts && !snapshot)
            {
                if (!Guid.TryParseExact(Game,"D",out traceGame) || traceGame==Guid.Empty)
                    throw new ArgumentException("Supply a nonempty --game-id UUID for project recording or replay");
                return null;
            }
            configured|=Game!=null;
            if (Off)
            {
                if (configured) throw new ArgumentException("Use --no-checkpoints on its own");
                return null;
            }
            if (!configured && (built == null || !interactive || inputTrace || snapshot)) return null;
            bool auto = !configured || Profile || (built!=null && Slot==null && !Resume && Expected==null &&
                (ProfileName!=null || RestoreMode!=null || MaxRecords!=null || MaxBytes!=null || TrustLegacyClips));
            var option = auto ? scripts?.GetCustomAttribute<SaveOnExitAttribute>() : null;
            var requests = auto ? scripts?.GetCustomAttribute<SaveOnCheckpointAttribute>() : null;
            if (!configured && option == null && requests == null) return null;
            if (option != null && requests != null && option.Slot != requests.Slot)
                throw new ArgumentException("SaveOnExit and SaveOnCheckpoint must refer to the same slot");
            if (inputTrace && (!Resume || auto || Info || Expected!=null || ImportPath!=null || ExportPath!=null))
                throw new ArgumentException("Use an explicit read-only --resume-checkpoint with a recording or replay.");
            if (snapshot || scripts==null)
                throw new ArgumentException("Checkpoints require a scripted game.");
            if (built != null && Game != null)
                throw new ArgumentException("An exported game owns its save identity");
            Guid id = built?.Id ?? Guid.Empty;
            if (built == null && (!explicitScripts || !Guid.TryParseExact(Game,"D",out id) || id == Guid.Empty))
                throw new ArgumentException("Use --scripts TRUSTED.dll and --game-id UUID for local checkpoint tests");
            if (DirectoryName == null && (built == null || !interactive))
                throw new ArgumentException("Supply --checkpoint-directory EXISTING_DIR for automated checkpoint runs");
            if (DirectoryName != null && !Directory.Exists(DirectoryName))
                throw new DirectoryNotFoundException("Missing checkpoint directory");
            if (ImportPath!=null && (Info || Resume || auto || Expected==null || Slot==null))
                throw new ArgumentException("Use --checkpoint-import FILE with --checkpoint-slot N and --write-checkpoint VERSION");
            if (ExportPath!=null && !Info)
                throw new ArgumentException("Use --checkpoint-export NEW_PATH with --checkpoint-info");
            if (auto && ((option == null && requests == null) || Resume || Expected != null))
                throw new ArgumentException("Use --use-save-profile with SaveOnExit or SaveOnCheckpoint and no manual read or write");
            if (!auto && (Slot == null || (Info ? Resume || Expected != null : !Resume && Expected == null)))
                throw new ArgumentException("Supply --checkpoint-slot N and --checkpoint-info, --resume-checkpoint or --write-checkpoint VERSION");
            if ((RestoreMode!=null || TrustLegacyClips) && (Info || (!auto && !Resume && ImportPath==null)))
                throw new ArgumentException("A restore policy requires automatic play or --resume-checkpoint");
            var policy=CheckpointStore.Policy(RestoreMode,TrustLegacyClips,auto);
            uint index = Slot!=null ? CheckpointStore.Parse(Slot) : option?.Slot ?? requests!.Slot;
            bool write = !Info && (option != null || Expected != null);
            var limits=CheckpointStore.ParseLimits(MaxRecords,MaxBytes);
            string root=DirectoryName ?? LocalSaves();
            var slot = ProfileName==null ? new GameSaveSlot(root,id,index,limits) :
                GameSaveSlot.OpenProfile(root,ProfileName,id,index,limits);
            var store = new CheckpointStore(slot,write);
            var initial = slot.Read();
            if (Info)
            {
                Console.WriteLine(store.DescribeLocal(initial,ProfileName,ExportPath));
                return null;
            }
            Console.WriteLine($"Checkpoint slot {index} in {slot.DirectoryPath}, restore policy {policy}.");
            if (Expected != null) store.Match(initial,Expected);
            if (Resume && initial.Snapshot == null) throw new InvalidOperationException("Checkpoint is empty");
            if (initial.Revision.Recovered)
                Console.Error.WriteLine($"Checkpoint {initial.Revision.Latest} is damaged. Using {initial.Revision.Selected}.");
            var restore=ImportPath!=null ? SaveSnapshot.ReadArchive(id,ImportPath,limits).ForRestore(policy) :
                auto || Resume ? initial.Snapshot?.ForRestore(policy) : null;
            if (restore!=null && (policy&RestoreOptions.ResetSound)!=0)
                Console.Error.WriteLine("Restoring gameplay with a fresh mixer. Previously playing sounds will be discarded.");
            // Explicit replay comparisons can verify a final exit snapshot
            // but must never read or write an in-flight script request.
            var writer = allowRequests && requests != null ? new CheckpointWriter(slot,initial) : null;
            return new PlayerSave(id,store,initial.Revision,restore,auto,writer);
        }
    }

    private sealed record PlayerSave(Guid Game, CheckpointStore Store, SaveRevision Previous,
                                     SaveSnapshot? Restore, bool Automatic, CheckpointWriter? Writer)
    {
        internal void Prepare(Dispatcher dispatcher)
        {
            dispatcher.RestoreOnStart = Restore;
            dispatcher.RequestsOnStart = Writer;
            if (Store.Writable)
            {
                dispatcher.CaptureOnStop = Game;
                dispatcher.FinalCaptureLimits=Store.Limits;
            }
        }

        // Called only after the play world has stopped, the player
        // returned successfully and any requested comparisons passed.
        internal void Publish(SaveSnapshot? state, ulong ticks)
        {
            ulong end = checked((Restore?.Tick ?? 0) + ticks);
            var expected = Previous;
            if (Writer != null)
            {
                var status = Writer.Drain();
                if (status.Phase == CheckpointPhase.Failed)
                    throw new InvalidOperationException($"Checkpoint at tick {status.RequestTick} failed. {Writer.Error}");
                if (status.Phase == CheckpointPhase.Saved)
                {
                    expected = Writer.Previous;
                    Console.WriteLine($"Checkpoint published generation {expected.Latest} at game tick {status.SavedTick}");
                    if (status.SyncPending) Console.Error.WriteLine("Checkpoint directory sync pending");
                    if (status.CleanupPending) Console.Error.WriteLine("Checkpoint cleanup pending");
                    // The last tick was already captured. Rewriting it here
                    // would evict the earlier recovery point.
                    if (status.SavedTick == end) return;
                }
            }
            if (!Store.Writable) return;
            if (state == null)
            {
                if (Automatic && Restore == null)
                {
                    Console.Error.WriteLine("No participating scripts. The save slot is unchanged.");
                    return;
                }
                throw new InvalidOperationException("No script checkpoint was captured");
            }
            if (state.Tick != end)
                throw new InvalidOperationException("Player and checkpoint clocks disagree");
            var result = Store.Write(expected,state,default).GetAwaiter().GetResult();
            Console.WriteLine(JsonSerializer.Serialize(result));
        }
    }

    private static void CompareCheckpoint(SaveSnapshot expected,SaveSnapshot actual)
    {
        if (expected.GameId != actual.GameId || expected.Tick != actual.Tick || expected.Count != actual.Count)
            throw new InvalidOperationException("Headless checkpoint metadata differs");
        for (int i = 0; i < expected.Count; ++i)
        {
            var a = expected[i];
            var b = actual[i];
            if (a.Key != b.Key || a.Version != b.Version || !a.Payload.SequenceEqual(b.Payload))
                throw new InvalidOperationException($"Headless checkpoint record {i} differs");
        }
        Console.WriteLine($"Headless play matched {expected.Count} saved records at game tick {expected.Tick}");
    }
}
