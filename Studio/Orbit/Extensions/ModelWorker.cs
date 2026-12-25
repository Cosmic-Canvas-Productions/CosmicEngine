using System.Buffers.Binary;
using System.Text;
using System.Text.Json;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;

namespace Cosmic.Studio;

internal sealed record ModelWorker(PackageStore Store,string Id,string Title,string Version,string Hash,ModelDecoder Decoder)
{
    internal string Label=>Title+" · "+Version+" · "+Store.Scope+"/"+Id;
    internal void RequireCurrent(CancellationToken cancel)
    {
        var set=Store.Read();
        var item=set.Resolved.Packages.SingleOrDefault(x=>x.Id==Id);
        if (item==null || item.Hash!=Hash || !Store.Allowed(set,item).HasFlag(Permission.Worker))
            throw new InvalidOperationException("Model importer changed or no longer approved. Review the package.");
        var tree=Store.Verified(item,cancel);
        if (tree.Spec.Worker?.Decoder is not { } expected || Data.Fingerprint(expected)!=Data.Fingerprint(Decoder))
            throw new InvalidOperationException("The selected conversion settings no longer match the approved package.");
    }
}

internal sealed record DecodedModel(byte[] Glb,string Diagnostic,bool Warning,Isolation Isolation,double Milliseconds);

internal static partial class RestrictedWorker
{
    private const int Header=16,MaxDiagnostic=4096;
    private static readonly UTF8Encoding StrictUtf8=new(false,true);
    internal static Task<DecodedModel> Decode(ModelWorker worker,string extension,byte[] source,
        IReadOnlyDictionary<string,string> settings,CancellationToken cancel)=>Task.Run(()=>
    {
        cancel.ThrowIfCancellationRequested();
        var decoder=worker.Decoder;
        if (!decoder.Extensions.Contains(extension,StringComparer.Ordinal) || source.Length==0 || source.Length>decoder.InputBytes)
            throw new InvalidDataException("This input format or size exceeds the selected decoder's capabilities.");
        var options=decoder.Normalize(settings);
        using var header=new MemoryStream();
        using (var fields=new BinaryWriter(header,StrictUtf8,true))
        {
            void Put(string text)
            {
                var bytes=StrictUtf8.GetBytes(text);
                fields.Write(bytes.Length);
                fields.Write(bytes);
            }
            fields.Write(0x31494443);
            fields.Write(source.Length);
            Put(extension);
            fields.Write(options.Count);
            foreach (var (name,value) in options) { Put(name);Put(value); }
        }
        var input=GC.AllocateUninitializedArray<byte>(checked((int)header.Length+source.Length));
        header.GetBuffer().AsSpan(0,(int)header.Length).CopyTo(input);
        source.CopyTo(input,(int)header.Length);
        var (result,output,stats,elapsed)=Execute(worker.Store,worker.Id,ModelDecoder.Protocol,worker.Hash,input,
            decoder.OutputBytes+Header+MaxDiagnostic,decoder.TimeoutMilliseconds,cancel);
        if (result.Width!=0 || result.Height!=0) throw new InvalidDataException("Unexpected model worker dimensions.");
        return ReadModel(output.AsSpan(0,(int)result.Bytes),decoder.OutputBytes,stats,elapsed,cancel);
    },cancel);

    private static uint Word(ReadOnlySpan<byte> bytes,int offset)=>BinaryPrimitives.ReadUInt32LittleEndian(bytes[offset..]);
    internal static DecodedModel ReadModel(ReadOnlySpan<byte> bytes,int limit,Isolation stats,double elapsed,CancellationToken cancel)
    {
        if (bytes.Length<Header || Word(bytes,0)!=0x314f4443) throw new InvalidDataException("Invalid model worker response.");
        var outcome=Word(bytes,4);
        var length=Word(bytes,8);
        var model=Word(bytes,12);
        if (outcome>2 || length>MaxDiagnostic || model>limit || Header+(long)length+model!=bytes.Length ||
            (outcome==2)!=(model==0) || outcome!=0 && length==0) throw new InvalidDataException("Invalid decoder output limits.");
        var message=StrictUtf8.GetString(bytes.Slice(Header,(int)length));
        if (message.Any(c=>char.IsControl(c) && c is not ('\n' or '\r' or '\t')) || outcome!=0 && string.IsNullOrWhiteSpace(message))
            throw new InvalidDataException("Invalid decoder diagnostic.");
        if (outcome==2) throw new InvalidDataException("Model decoder · "+message);
        var glb=bytes[(Header+(int)length)..];
        ValidateEmbedded(glb,cancel);
        return new(glb.ToArray(),message,outcome==1,stats,elapsed);
    }

    // The ordinary native importer will fully validate the model. Before any
    // host file access require a single self-contained GLB with no URI fields.
    internal static void ValidateEmbedded(ReadOnlySpan<byte> glb,CancellationToken cancel)
    {
        if (glb.Length<32 || Word(glb,0)!=0x46546c67 || Word(glb,4)!=2 || Word(glb,8)!=glb.Length ||
            Word(glb,16)!=0x4e4f534a || Word(glb,12)>glb.Length-28 || glb.Length%4!=0 || Word(glb,12)%4!=0)
            throw new InvalidDataException("Expected one embedded GLB 2.0 model.");
        int json=(int)Word(glb,12),bin=20+json;
        if (Word(glb,bin+4)!=0x004e4942 || Word(glb,bin)!=glb.Length-bin-8)
            throw new InvalidDataException("Expected one embedded GLB binary chunk.");
        var reader=new Utf8JsonReader(glb.Slice(20,json),new JsonReaderOptions {MaxDepth=64});
        if (!reader.Read() || reader.TokenType!=JsonTokenType.StartObject) throw new InvalidDataException("Expected GLB metadata.");
        int steps=0;
        while (reader.Read())
        {
            if ((++steps&1023)==0) cancel.ThrowIfCancellationRequested();
            if (reader.TokenType!=JsonTokenType.PropertyName) continue;
            if (reader.ValueSpan.Length>512) throw new InvalidDataException("Oversized model property.");
            var name=reader.GetString()!;
            if (name.Equals("uri",StringComparison.OrdinalIgnoreCase) || name.Any(char.IsControl))
                throw new InvalidDataException("Worker models must use embedded buffer views without URI references.");
        }
        cancel.ThrowIfCancellationRequested();
    }
}
