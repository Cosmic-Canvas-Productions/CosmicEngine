using Cosmic.Tools.Packages;
using Cosmic.Studio;
using System.Text.Json;
using System.Text;
using Permission=Cosmic.Tools.Packages.Permission;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static byte[] BitmapInput(int width,int height)
    {
        int pitch=(width*3+3)&~3;
        var data=new byte[54+pitch*height];
        using var header=new BinaryWriter(new MemoryStream(data));
        header.Write("BM"u8);header.Write(data.Length);header.Write(0);header.Write(54);header.Write(40);
        header.Write(width);header.Write(height);header.Write((ushort)1);header.Write((ushort)24);
        for (int row=0;row<height;row++)
        for (int col=0;col<width;col++)
        {
            int offset=54+pitch*row+3*col;
            data[offset]=(byte)(col%256);data[offset+1]=(byte)(row%256);data[offset+2]=0x77;
        }
        return data;
    }
    private static async Task<int> IsolationTest(string path,int trials)
    {
        if (Path.Exists(path)) throw new IOException("Use a new check folder.");
        Directory.CreateDirectory(path);
        string file=Path.Combine(path,"Isolation.json");
        var store=new PackageStore(Path.Combine(path,"Game"),Path.Combine(path,"User"),PackageScope.Engine);
        const string id="com.cosmic.bitmap";
        var plan=await store.Add(new(id,"1.x",new(SourceKind.Kit)));
        store.Apply(plan,plan.Token);
        var input=BitmapInput(133,75);
        async Task Denied()
        {
            try {await RestrictedWorker.Thumbnail(store,id,input,default);}
            catch (InvalidOperationException e) when (e.Message.Contains("reviewed")) {return;}
            throw new Exception("Converter ran without current review.");
        }
        await Denied();
        store.Authorize(store.ReviewExecution(id),Permission.Worker);
        var samples=new List<double>();
        try
        {
            var small=await RestrictedWorker.Thumbnail(store,id,input,default,fullWait:trials>=20);
            Require(small.Width==133 && small.Height==75 && small.Rgba.Take(4).SequenceEqual(new byte[]{119,74,0,255})
                && small.Rgba.TakeLast(4).SequenceEqual(new byte[]{119,0,132,255}),"BGR conversion, padding or orientation.");
            var large=BitmapInput(1600,1200);
            var topDown=BitmapInput(1,2);
            BitConverter.TryWriteBytes(topDown.AsSpan(22),-2);
            BitConverter.TryWriteBytes(topDown.AsSpan(28),(short)32);
            topDown[54]=201;
            var converted=await RestrictedWorker.Thumbnail(store,id,topDown,default);
            Require(converted.Rgba.SequenceEqual(new byte[]{119,0,201,255,119,1,0,255}),"Top-down BGRX orientation.");
            for (int i=0;i<trials;i++)
            {
                var job=await RestrictedWorker.Thumbnail(store,id,large,default);
                Require(job.Width==256 && job.Height==192 && job.Rgba.Length==256*192*4,"Output bounds.");
                samples.Add(job.Milliseconds);
            }
            samples.Sort();
            bool failed=false;
            try {await RestrictedWorker.Thumbnail(store,id,[1,2,3,4],default);}
            catch (WorkerException e) {failed=e.Statistics is {Phase:25,Cleanup:0};}
            Require(failed,"Malformed input was not rejected by the worker.");
            bool timedOut=false;
            try {await RestrictedWorker.Thumbnail(store,id,BitmapInput(4096,3072),default,1);}
            catch (WorkerException e) {timedOut=e.Statistics is {Phase:24,Error:1460,Cleanup:0};}
            Require(timedOut,"The worker exceeded its deadline.");
            using var cancel=new CancellationTokenSource(5);
            try {await RestrictedWorker.Thumbnail(store,id,large,cancel.Token);throw new Exception("Cancellation failed.");}
            catch (OperationCanceledException) when (cancel.IsCancellationRequested) { }
            var after=await RestrictedWorker.Thumbnail(store,id,input,default);
            store.Revoke(id);
            await Denied();
            await ModelWorkerChecks(store,path);
            Require(!Directory.EnumerateFileSystemEntries(Path.Combine(store.Profile,"Cache","Restricted")).Any(),"Leftover worker files.");
            var report=new {small.Isolation,regular=after.Isolation,timedOut,failed,firstMs=small.Milliseconds,bytesIn=large.Length,bytesOut=256*192*4,
                samples,median=samples[samples.Count/2],max=samples[^1],recoveredMs=after.Milliseconds};
            File.WriteAllText(file,JsonSerializer.Serialize(report,Json));
            Console.WriteLine(JsonSerializer.Serialize(report));
            return 0;
        }
        catch (WorkerException ex)
        {
            File.WriteAllText(file,JsonSerializer.Serialize(ex.Statistics,Json));
            throw;
        }
    }

    private static byte[] AsciiTriangle(string length="1000")=>Encoding.ASCII.GetBytes($"""
        solid Plate
        facet normal 0 0 1
        outer loop
        vertex 0 0 0
        vertex {length} 0 0
        vertex 0 1000 0
        endloop
        endfacet
        endsolid Plate
        """);

    private static async Task ModelWorkerChecks(PackageStore store,string path)
    {
        const string id="com.cosmic.stl";
        var plan=await store.Add(new(id,"1.x",new(SourceKind.Kit)));
        var set=store.Apply(plan,plan.Token);
        var entry=set.Resolved.Packages.Single(x=>x.Id==id);
        var spec=store.Verified(entry,default).Spec;
        var decoder=spec.Worker!.Decoder!;
        var worker=new ModelWorker(store,id,spec.Title,entry.Version,entry.Hash,decoder);
        var options=new Dictionary<string,string>();
        Task<DecodedModel> Read(byte[] input)=>RestrictedWorker.Decode(worker,".stl",input,options,default);
        static async Task Reject(Func<Task> run,string expected)
        {
            try { await run(); }
            catch (Exception ex) when (ex.Message.Contains(expected,StringComparison.OrdinalIgnoreCase)) {return;}
            throw new Exception("Decoder accepted "+expected);
        }
        await Reject(()=>Read(AsciiTriangle()),"reviewed");
        store.Authorize(store.ReviewExecution(id),Permission.Worker);
        var ascii=await Read(AsciiTriangle());
        Require(ascii.Glb.AsSpan(0,4).SequenceEqual("glTF"u8) && ascii.Diagnostic.Contains("1 STL triangles") &&
            BitConverter.ToSingle(ascii.Glb,ascii.Glb.Length-24)==1 && BitConverter.ToSingle(ascii.Glb,ascii.Glb.Length-4)==-1,
            "ASCII decoder scaling, axis or diagnostic.");
        var binary=new byte[134];
        "solid may also begin a binary STL"u8.CopyTo(binary);
        BitConverter.TryWriteBytes(binary.AsSpan(80),1u);
        BitConverter.TryWriteBytes(binary.AsSpan(108),2f);
        BitConverter.TryWriteBytes(binary.AsSpan(124),3f);
        options["scale"]="1";
        options["up"]="Y";
        options["flip"]="true";
        var decoded=await Read(binary);
        Require(BitConverter.ToSingle(decoded.Glb,decoded.Glb.Length-36)==2 &&
            BitConverter.ToSingle(decoded.Glb,decoded.Glb.Length-8)==3,"Binary STL winding or options.");
        await Reject(()=>Read([1,2,3,4]),"triangle table");
        await Reject(()=>Read(AsciiTriangle("NaN")),"vertex");
        await Reject(()=>Read(AsciiTriangle("0")),"non-degenerate");
        options["scale"]="0";
        await Reject(()=>Read(binary),"Invalid decoder option");
        options["scale"]="1";
        options["unrecognized"]="true";
        await Reject(()=>Read(binary),"Unknown decoder option");
        await Reject(()=>Task.FromResult(RestrictedWorker.ReadModel([1,2],64,default,0,default)),"response");
        var injected=ascii.Glb.ToArray();
        int where=injected.AsSpan().IndexOf("\"mesh\":"u8);
        "\"uri\" :"u8.CopyTo(injected.AsSpan(where));
        await Reject(()=>Task.Run(()=>RestrictedWorker.ValidateEmbedded(injected,default)),"URI");
        await Reject(()=>Task.Run(()=>(decoder with {Extensions=["../stl"]}).Validate()),"capabilities");
        await Reject(()=>Task.Run(()=>(decoder with {InputBytes=int.MaxValue}).Validate()),"capabilities");
        await Reject(()=>Task.Run(()=>(decoder with {TimeoutMilliseconds=0}).Validate()),"capabilities");
        store.Revoke(id);
        options.Clear();
        await Reject(()=>Read(binary),"reviewed");
        File.WriteAllText(Path.Combine(path,"ModelWorker.json"),JsonSerializer.Serialize(new{ascii.Isolation,ascii.Diagnostic,
            binary=decoded.Diagnostic,ascii.Milliseconds},Json));
    }
}
