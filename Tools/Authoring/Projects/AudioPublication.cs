using System.Text.Json;

namespace Cosmic.Tools;

internal sealed partial class GameWorkspace
{
    private sealed record AudioChange(string File,string? Before,string? After);
    private sealed record AudioStage(string Folder,AudioBase Before,AudioInputs Desired,SoundCatalog Catalog,
        AudioChange[] Changes,string LedgerHash) : IDisposable
    {
        internal string Bank=>Path.Combine(Folder,BankLeaf);
        public void Dispose()=>CleanTemporary(Folder);
    }

    private static void AudioWrite(string path,byte[] content)
    {
        using var output=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
        output.Write(content);
        output.Flush(true);
    }

    private static AudioReceipt MakeReceipt(AudioBase before,AudioInputs desired,IEnumerable<ulong> known,SoundCatalog catalog)
    {
        var ids=desired.Inputs.Select(x=>x.Wave.Id).ToHashSet();
        var retired=(before.Receipt?.Retired ?? []).Select(ReadSoundId).ToHashSet();
        if (retired.Overlaps(ids))
            throw new InvalidDataException("A retired sound ID cannot be assigned to a different clip");
        retired.UnionWith(known.Where(id=>!ids.Contains(id)));
        var stamps=desired.Inputs.Select(x=>new AudioStamp(AudioId(x.Wave.Id),x.Hash!)).ToArray();
        return new(1,catalog.FileHash,desired.Digest,AudioHash(desired.Manifest),stamps,retired.Order().Select(AudioId).ToArray());
    }

    private AudioStage PrepareAudio(AudioBase before,AudioInputs desired,IEnumerable<ulong> known,CancellationToken cancel)
    {
        var stage=Path.Combine(Root,"Assets",".cosmic-audio-"+Guid.NewGuid().ToString("N"));
        if (Path.Exists(stage)) throw new IOException("Audio staging path collision");
        var directory=Path.Combine(stage,Sources);
        var current=before.Sources?.Inputs.Where(x=>x.Package==null).ToDictionary(x=>x.Leaf,StringComparer.OrdinalIgnoreCase) ??
            new Dictionary<string,AudioInput>(StringComparer.OrdinalIgnoreCase);
        var next=new WaveSource[desired.Inputs.Length];
        var changes=new List<AudioChange>();
        try
        {
            Directory.CreateDirectory(directory);
            Regular(stage,true);
            Regular(directory,true);
            for (int i=0;i<next.Length;++i)
            {
                cancel.ThrowIfCancellationRequested();
                var input=desired.Inputs[i];
                var leaf=SoundLeaf(input.Leaf);
                if (input.Hash==null) throw new InvalidDataException("Missing WAVE source "+leaf);
                if (input.Package!=null) { next[i]=input.Wave; continue; }
                current.Remove(leaf,out var prior);
                if (prior?.Hash==input.Hash)
                {
                    next[i]=input.Wave with { File=prior.Wave.File };
                    continue;
                }
                if (prior==null && Path.Exists(Path.Combine(AudioSources,leaf)))
                    throw new IOException("An unrelated source already uses "+leaf);
                string target=Path.Combine(directory,leaf);
                using (var output=new FileStream(target,FileMode.CreateNew,FileAccess.Write,FileShare.None))
                {
                    if (AudioDigest(input.Wave.File,cancel,output,true)!=input.Hash)
                        throw new IOException("The WAVE changed during import. "+leaf);
                    output.Flush(true);
                }
                changes.Add(new(Sources+"/"+leaf,prior?.Hash,input.Hash));
                next[i]=input.Wave with { File=target };
            }
            foreach (var old in current.Values)
                if (old.Hash!=null) changes.Add(new(Sources+"/"+old.Leaf,old.Hash,null));
            string? oldManifest=before.Sources==null ? null : AudioHash(before.Sources.Manifest);
            var newManifest=AudioHash(desired.Manifest);
            if (oldManifest!=newManifest)
            {
                AudioWrite(Path.Combine(directory,Recipe),desired.Manifest);
                changes.Add(new(Sources+"/"+Recipe,oldManifest,newManifest));
            }

            var catalog=SoundCatalog.CookNew(Path.Combine(stage,BankLeaf),next,desired.Voices,cancel:cancel);
            var receipt=MakeReceipt(before,desired,known,catalog);
            byte[] ledger=JsonSerializer.SerializeToUtf8Bytes(receipt,AudioFormat);
            string ledgerHash=AudioHash(ledger);
            if (before.ReceiptHash!=ledgerHash)
            {
                AudioWrite(Path.Combine(stage,ReceiptLeaf),ledger);
                changes.Add(new(ReceiptLeaf,before.ReceiptHash,ledgerHash));
            }
            // The cooked file is replaced last. An interrupted update can
            // never pass freshness checks with a different source receipt.
            if (before.Bank!=catalog.FileHash) changes.Add(new(BankLeaf,before.Bank,catalog.FileHash));
            return new(stage,before,desired,catalog,changes.ToArray(),ledgerHash);
        }
        catch { CleanTemporary(stage); throw; }
    }

    private static string? ReadAudioChange(string file,AudioChange change,CancellationToken cancel)
    {
        if (!Path.Exists(file)) return null;
        return change.File==BankLeaf ? AudioDigest(file,cancel) :
            change.File.EndsWith(".wav",StringComparison.OrdinalIgnoreCase) ? AudioDigest(file,cancel,wave:true) :
            AudioHash(ReadFile(file,AudioDocumentLimit));
    }

    private void VerifyAudioStage(AudioStage stage,CancellationToken cancel)
    {
        var before=ReadAudioBase(cancel);
        if (before.Bank!=stage.Before.Bank || before.Sources?.Digest!=stage.Before.Sources?.Digest ||
            before.ReceiptHash!=stage.Before.ReceiptHash)
            throw new IOException("Audio inputs changed while the bank was prepared. Review the current sources again.");
        var installed=before.Sources?.Inputs.ToDictionary(x=>x.Wave.Id) ?? [];
        foreach (var input in stage.Desired.Inputs)
        {
            if (installed.TryGetValue(input.Wave.Id,out var prior) && input.Wave.File==prior.Wave.File &&
                input.Hash==prior.Hash) continue;
            if (AudioDigest(input.Wave.File,cancel,wave:true)!=input.Hash)
                throw new IOException("A selected WAVE changed during preparation. "+input.Leaf);
        }
        foreach (var change in stage.Changes)
        {
            cancel.ThrowIfCancellationRequested();
            string active=Path.Combine(AudioFolder,change.File);
            string staged=Path.Combine(stage.Folder,change.File);
            if (ReadAudioChange(active,change,cancel)!=change.Before ||
                ReadAudioChange(staged,change,cancel)!=change.After)
                throw new IOException("The installed or staged audio file changed. "+change.File);
        }
    }

    private void PublishAudio(AudioStage stage,CancellationToken cancel)
    {
        VerifyAudioStage(stage,cancel);
        PublishVerifiedAudio(stage);
    }

    private void PublishVerifiedAudio(AudioStage stage,Action? activate=null)
    {
        if (stage.Changes.Length==0) { activate?.Invoke(); return; }
        bool install=stage.Before.Bank==null;
        if (install && Path.Exists(AudioFolder)) throw new IOException("The audio folder appeared during review");
        string token=Guid.NewGuid().ToString("N");
        string history=Path.Combine(AudioFolder,"History");
        string backup=Path.Combine(history,token);
        string Prior(string relative)=>relative==BankLeaf ? Path.Combine(AudioFolder,$"Game.{token}.caudio.bak") :
            Path.Combine(backup,relative);
        if (!install)
        {
            Directory.CreateDirectory(history);
            Regular(history,true);
            if (Path.Exists(backup)) throw new IOException("Audio history collision");
            Directory.CreateDirectory(Path.Combine(backup,Sources));
            // Keep each previous recipe, changed/retired source and receipt
            // beside a record of both hashes. Unrelated files stay in place.
            AudioWrite(Path.Combine(backup,"Changes.json"),JsonSerializer.SerializeToUtf8Bytes(new {
                previous=stage.Before.Bank,bank=stage.Catalog.FileHash,changes=stage.Changes
            },AudioFormat));
        }
        int applied=0;
        try
        {
            if (install) Directory.CreateDirectory(AudioSources);
            Regular(AudioFolder,true);
            Regular(AudioSources,true);
            foreach (var change in stage.Changes)
            {
                var destination=Path.Combine(AudioFolder,change.File);
                var next=Path.Combine(stage.Folder,change.File);
                if (change.Before==null) File.Move(next,destination);
                else if (change.After==null) File.Move(destination,Prior(change.File));
                else File.Replace(next,destination,Prior(change.File));
                ++applied;
            }
            activate?.Invoke();
        }
        catch (Exception failure)
        {
            // Publish is a short non-cancellable rename phase. On failure
            // unwind completed swaps in reverse without replacing later edits.
            try
            {
                while (applied!=0)
                {
                    var change=stage.Changes[--applied];
                    var destination=Path.Combine(AudioFolder,change.File);
                    if (ReadAudioChange(destination,change,CancellationToken.None)!=change.After)
                        throw new IOException("Concurrent change to "+change.File);
                    if (change.Before==null) File.Move(destination,Path.Combine(stage.Folder,change.File));
                    else if (change.After==null) File.Move(Prior(change.File),destination);
                    else if (change.File==BankLeaf)
                    {
                        // A prior mapped bank is still owned by the active
                        // project. Rename it back without write access.
                        File.Move(destination,Path.Combine(stage.Folder,change.File));
                        File.Move(Prior(change.File),destination);
                    }
                    else File.Replace(Prior(change.File),destination,null);
                }
                if (install)
                {
                    Directory.Delete(AudioSources);
                    Directory.Delete(AudioFolder);
                }
            }
            catch (Exception recovery)
            {
                throw new IOException($"Audio publication interrupted. Inspect {AudioFolder} and {backup} before retrying.",
                    new AggregateException(failure,recovery));
            }
            throw;
        }
    }
}
