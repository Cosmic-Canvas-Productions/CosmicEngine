using System.Runtime.InteropServices;
using System.Collections.Concurrent;
using Avalonia.Media.Imaging;
using Avalonia.Platform;

namespace Cosmic.Studio;

internal sealed class Thumbnail(Bitmap image,PreviewRead? data):IDisposable
{
    internal Bitmap Image=>image;
    internal int RasterSide=>data?.RasterSide ?? image.PixelSize.Width;
    internal bool Cached=>data?.Cached ?? false;
    internal bool Reduced=>RasterSide<image.PixelSize.Width;
    internal string Description=>$"CPU preview · {(Cached ? "Cached · " : "")}{(Reduced ? "Reduced to " : "")}{RasterSide} px · Fixed lighting";
    public void Dispose() {image.Dispose();data?.Dispose();}
}

internal static unsafe partial class Host
{
    [LibraryImport(Library)] internal static partial int cosmic_studio_assets(RuntimeHandle owner,out nint source);
    internal static nint AssetSnapshot(Project project)=>project.WithSceneHandle(owner=>
    {
        Native.Check(cosmic_studio_assets(owner,out var view));
        return view;
    });
    [LibraryImport(Library,EntryPoint="cosmic_studio_preview")] private static partial int AssetPreview(
        nint source,nint model,ulong mesh,ulong material,uint side,float yaw,float pitch,byte* target,uint count,out uint actual);
    [LibraryImport(Library,EntryPoint="cosmic_studio_preview")] private static partial int ModelPreview(
        nint source,PrefabHandle model,ulong mesh,ulong material,uint side,float yaw,float pitch,byte* target,uint count,out uint actual);
    internal static (byte[] Bytes,int RasterSide) DrawThumbnail(nint source,ulong mesh,ulong material,int side,float yaw,float pitch,
        Prefab? assembly=null)
    {
        if (side is <32 or >512) throw new ArgumentOutOfRangeException(nameof(side));
        var pixels=GC.AllocateUninitializedArray<byte>(side*side*4);
        uint actual;
        fixed (byte* output=pixels)
            Native.Check(assembly==null
                ? AssetPreview(source,0,mesh,material,(uint)side,yaw,pitch,output,(uint)(side*side),out actual)
                : ModelPreview(source,assembly.Handle,0,0,(uint)side,yaw,pitch,output,(uint)(side*side),out actual));
        if (actual<32 || actual>side) throw new InvalidDataException("Invalid CPU preview resolution.");
        return (pixels,(int)actual);
    }
    internal static Bitmap PreviewBitmap(byte[] bgra,int side)
    {
        if (side is <32 or >512 || bgra.Length!=4*side*side) throw new ArgumentException("Mismatched preview size.");
        fixed (byte* p=bgra)
            return new Bitmap(PixelFormat.Bgra8888,AlphaFormat.Premul,(nint)p,new(side,side),new(96,96),side*4);
    }
}

internal sealed class Thumbnails : IDisposable
{
    private readonly Session s;
    private readonly CancellationTokenSource stop=new();
    private readonly SemaphoreSlim team=new(2,2);
    private IReadOnlyList<AssetInfo>? assets;
    private volatile ConcurrentDictionary<string,byte> inputs=new();
    private readonly Dictionary<(AssetKind Kind,ulong Id),string> keys=[];
    private readonly Dictionary<string,AssetInfo> known=[];
    private int attempted,completed,hits,failures,warned;
    internal int Requested=>attempted;
    internal int Completed=>completed;
    internal int Hits=>hits;
    internal int Failures=>failures;
    internal int PendingTiles {get;private set;}
    internal PreviewStore? Cache {get;}
    internal Thumbnails(Session session)
    {
        s=session;
        try
        {
            Cache=new(s.Profile.Root,s.Activity.Budget,key=>inputs.ContainsKey(key));
            Cache.Trimmed+=receipt=>s.Activity.Record("Studio","Trimmed preview cache",
                $"Reclaimed {receipt.Reclaimed:N0} bytes · {receipt.Skipped:N0} skipped · {receipt.Shortfall:N0} bytes short.");
        }
        catch (Exception e) {Warn(e);}
        Refresh();
    }
    private void Warn(Exception e)
    {
        if (Interlocked.Exchange(ref warned,1)==0) s.Report("Using memory-only thumbnails · "+e.Message);
    }
    internal string Key(AssetInfo asset)
    {
        string key=Key(asset.Kind,asset.Id,asset.Source);
        known.TryAdd(key,asset);
        return key;
    }
    internal AssetInfo? Describe(string key)=>known.GetValueOrDefault(key);
    private string Key(AssetKind kind,ulong id,string? source)
    {
        if (keys.TryGetValue((kind,id),out var key)) return key;
        var seed=$"CPU 3/{s.Profile.Key}/{kind}/{id}/";
        if (s.Project.HasLibrary)
        {
            var origin=s.Project.Origin(kind,id);
            seed+=origin.Inputs+"/"+s.Project.Library.TextureSize;
            if (origin.Materials.Length!=0)
                seed+="/"+string.Join('/',origin.Materials.Select(m=>Key(AssetKind.Material,m,null)));
        }
        else seed+="Gallery/"+source;
        key=keys[(kind,id)]=PreviewStore.Hash(seed);
        inputs.TryAdd(key,0);
        return key;
    }
    internal void Refresh()
    {
        if (assets==s.Assets) return;
        assets=s.Assets;
        inputs=new();
        keys.Clear();
        known.Clear();
    }
    internal async Task<Thumbnail> Render(ulong mesh,ulong material,int side,float yaw,float pitch,
        CancellationToken cancel,string? cacheKey=null,Prefab? assembly=null)
    {
        if (assembly!=null && (cacheKey!=null || mesh!=0 || material!=0))
            throw new ArgumentException("Model previews use the complete assembly and its own material bindings.");
        using var request=CancellationTokenSource.CreateLinkedTokenSource(stop.Token,cancel);
        var token=request.Token;
        ++attempted;
        await team.WaitAsync(token);
        nint source=0;
        PreviewRead? pixels=null;
        try
        {
            token.ThrowIfCancellationRequested();
            source=Host.AssetSnapshot(s.Project);
            pixels=await Task.Run(()=>
            {
                token.ThrowIfCancellationRequested();
                if (Cache!=null && cacheKey!=null)
                {
                    try
                    {
                        if (Cache.TryRead(cacheKey) is { } hit)
                        {
                            Interlocked.Increment(ref hits);
                            return hit;
                        }
                    }
                    catch (Exception e) {Warn(e);}
                }
                var (bytes,rasterSide)=Host.DrawThumbnail(source,mesh,material,side,yaw,pitch,assembly);
                token.ThrowIfCancellationRequested();
                if (Cache!=null && cacheKey!=null && inputs.ContainsKey(cacheKey))
                {
                    try
                    {
                        if (Cache.Store(cacheKey,bytes,rasterSide) && Cache.TryRead(cacheKey,false) is { } stored) return stored;
                    }
                    catch (Exception e) {Warn(e);}
                }
                return new PreviewRead(bytes,null,rasterSide);
            },token);
            token.ThrowIfCancellationRequested();
            var value=new Thumbnail(Host.PreviewBitmap(pixels.Bgra,side),pixels);
            pixels=null;
            ++completed;
            return value;
        }
        catch (OperationCanceledException) {throw;}
        catch {++failures;throw;}
        finally
        {
            if (source!=0) Host.cosmic_view_release(source);
            pixels?.Dispose();
            team.Release();
        }
    }

    // The Project browser and each Inspector can display the same asset.
    // Share a single load, bitmap and disk lease while any of them is live.
    // All subscriptions and publications run on the dispatcher.
    private sealed class AssetTile(Action<Thumbnail?,string?>? changed) : Image
    {
        internal void Show(Thumbnail? tile,string? error)
        {
            Source=tile?.Image;
            if (changed!=null) changed(tile,error);
            else this.Hint(error!=null ? "CPU preview unavailable · "+error :
                tile?.Description ?? "Loading CPU preview…");
        }
    }

    private sealed class Preview
    {
        internal readonly HashSet<AssetTile> Tiles=[];
        internal CancellationTokenSource? Reading=new();
        internal Thumbnail? Value;
        internal string? Error;
    }

    private readonly Dictionary<string,Preview> visible=new(StringComparer.Ordinal);

    private async Task Load(Preview preview,AssetInfo asset,string key)
    {
        ++PendingTiles;
        using var request=preview.Reading!;
        try
        {
            var result=await Render(asset.Kind==AssetKind.Mesh ? asset.Id : 0,
                asset.Kind==AssetKind.Material ? asset.Id : 0,PreviewStore.Side,.57f,.34f,request.Token,key);
            if (request.IsCancellationRequested || preview.Tiles.Count==0)
            {
                result.Dispose();
                return;
            }
            preview.Value=result;
            foreach (var target in preview.Tiles) target.Show(result,null);
        }
        catch (OperationCanceledException) when (request.IsCancellationRequested || stop.IsCancellationRequested) {}
        catch (Exception e)
        {
            preview.Error=e.Message;
            foreach (var target in preview.Tiles) target.Show(null,e.Message);
            if (failures<4) s.Report("CPU preview unavailable · "+e.Message+" · Asset import is unchanged.");
        }
        finally {--PendingTiles;preview.Reading=null;}
    }

    internal Image Tile(AssetInfo asset,double size,Action<Thumbnail?,string?>? changed=null)
    {
        var image=new AssetTile(changed){Height=size,Width=size,Stretch=Stretch.Uniform,Tag=asset};
        string? active=null;
        image.AttachedToVisualTree+=(_,_)=>
        {
            if (stop.IsCancellationRequested || active!=null) return;
            try
            {
                string key=Key(asset);
                active=key;
                if (!visible.TryGetValue(key,out var preview))
                {
                    visible.Add(key,preview=new());
                    preview.Tiles.Add(image);
                    image.Show(null,null);
                    _=Load(preview,asset,key);
                }
                else
                {
                    preview.Tiles.Add(image);
                    image.Show(preview.Value,preview.Error);
                }
            }
            catch (Exception e) {image.Show(null,e.Message);}
        };
        image.DetachedFromVisualTree+=(_,_)=>
        {
            image.Source=null;
            string? key=active;
            active=null;
            if (key==null || !visible.TryGetValue(key,out var preview)) return;
            preview.Tiles.Remove(image);
            if (preview.Tiles.Count!=0) return;
            visible.Remove(key);
            preview.Reading?.Cancel();
            preview.Value?.Dispose();
        };
        return image;
    }
    public void Dispose()
    {
        stop.Cancel();
        foreach (var preview in visible.Values)
        {
            foreach (var tile in preview.Tiles) tile.Source=null;
            preview.Value?.Dispose();
        }
        visible.Clear();
        inputs=new();
    }
}
