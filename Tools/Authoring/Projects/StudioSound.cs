using ModelContextProtocol;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.Tools;
internal sealed record WaveReview(string Revision,string Fingerprint,string FileHash,uint Voices,ulong DecodedBytes,SourceSound[] Clips);

internal sealed partial class SceneTools
{
    internal Snapshot CommitAudio(string revision,CancellationToken cancel,Action publish,string file)=>Mutate(()=>
    {
        if (Expected(revision).Playing || project.Sounds!=null)
            throw new McpException("Install one sound bank in Edit, before starting Play.");
        cancel.ThrowIfCancellationRequested();
        publish();
        session=Guid.NewGuid().ToString("N");
        project.LoadSounds(file);
        return Describe(project.State);
    });
}

internal sealed partial class GameWorkspace
{
    // Review and acceptance use the same production decoder. Hash the input
    // bytes as well as the decoded bank. No change to a WAVE header or sidecar
    // can slip through review just because its output samples were identical.
    internal WaveReview StudioSounds(SceneTools tools,string revision,WaveSource[] waves,uint voices,string? expected,
        CancellationToken cancel,Action<string> progress,Action? publishing=null,Action? published=null)
    {
        if (waves is not {Length:>=1 and <=256} || voices is <1 or >1024)
            throw new InvalidDataException("Choose 1–256 WAVE clips and 1–1,024 voices.");
        tools.RequireEditing(revision);
        using var lease=Lease();
        if (AudioPresent()) throw new IOException("This game already contains a sound bank. Keep the existing bank.");
        var ids=new HashSet<ulong>();
        var clips=new AudioSource[waves.Length];
        string stage=Path.Combine(Root,"Assets",".cosmic-audio-"+Guid.NewGuid().ToString("N"));
        if (Path.Exists(stage)) throw new IOException("Audio staging path collision.");
        string directory=Path.Combine(stage,Sources);
        string bank=Path.Combine(stage,"Game.caudio");
        var hashes=new Dictionary<string,string>(StringComparer.Ordinal);
        long total=0;
        bool installed=false;
        try
        {
            Directory.CreateDirectory(directory);
            progress("Copying selected WAVE sources");
            for (int i=0;i<waves.Length;i++)
            {
                cancel.ThrowIfCancellationRequested();
                var wave=waves[i];
                if (wave.Id==0 || !ids.Add(wave.Id) || !wave.File.EndsWith(".wav",StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("Choose unique positive sound identifiers and WAVE files.");
                string id=wave.Id.ToString(System.Globalization.CultureInfo.InvariantCulture);
                string leaf=id+".wav";
                clips[i]=new(id,wave.Name,leaf);
                Regular(wave.File);
                using var input=new FileStream(wave.File,FileMode.Open,FileAccess.Read,FileShare.Read,65536,FileOptions.SequentialScan);
                if (input.Length is <12 or > (256L<<20) || (total+=input.Length)>(512L<<20))
                    throw new IOException("The WAVE inputs exceed the individual 256 MiB or total 512 MiB input budget.");
                using var copy=new FileStream(Path.Combine(directory,leaf),FileMode.CreateNew,FileAccess.Write,FileShare.None);
                hashes.Add(leaf,BuiltGame.Hash(input,cancel,copy));
                copy.Flush(true);
            }
            string recipe=Path.Combine(directory,Recipe);
            var bytes=JsonSerializer.SerializeToUtf8Bytes(new AudioRecipe(1,voices,clips),AudioFormat);
            using (var stream=new FileStream(recipe,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                stream.Write(bytes);
                stream.Flush(true);
            }
            progress("Decoding and mixing down to 48 kHz");
            var catalog=CookAudio(recipe,bank,null,cancel);
            string key=Convert.ToHexString(SHA256.HashData(JsonSerializer.SerializeToUtf8Bytes(new
                {project=Id,manifest=Convert.ToHexString(SHA256.HashData(bytes)),hashes,catalog.FileHash})));
            if (expected!=null)
            {
                if (key!=expected) throw new IOException("The sound inputs changed. Review the current clips again.");
                progress("Checking bank and source bytes");
                using (var input=File.OpenRead(bank))
                    if (BuiltGame.Hash(input,cancel)!=catalog.FileHash) throw new IOException("The audio bank changed during staging.");
                if (!ReadFile(recipe,8<<20).AsSpan().SequenceEqual(bytes)) throw new IOException("The staged audio list changed.");
                foreach (var (leaf,hash) in hashes)
                {
                    using var file=File.OpenRead(Path.Combine(directory,leaf));
                    if (BuiltGame.Hash(file,cancel)!=hash) throw new IOException("A staged WAVE changed.");
                }
                if (Directory.EnumerateFileSystemEntries(stage).Count()!=2 ||
                    Directory.EnumerateFileSystemEntries(directory).Count()!=waves.Length+1)
                    throw new IOException("Unexpected file in staged bank.");
                publishing?.Invoke();
                var now=tools.CommitAudio(revision,cancel,()=>
                {
                    Directory.Move(stage,AudioFolder);
                    installed=true;
                    published?.Invoke();
                },AudioFile);
                revision=now.Revision;
            }
            else tools.RequireEditing(revision);
            return new(revision,key,catalog.FileHash,voices,catalog.DecodedBytes,catalog.Clips.Select(c=>
                new SourceSound(c.Id.ToString(),c.Name,c.Channels,c.Frames,c.Seconds)).ToArray());
        }
        finally { if (!installed) CleanTemporary(stage); }
    }
}
