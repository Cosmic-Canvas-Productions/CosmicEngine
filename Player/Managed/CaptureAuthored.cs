using Cosmic;
using System.Globalization;
using System.Numerics;
using System.Runtime.InteropServices;

// Explicit, data-only capture. Never resolve a game assembly, create a
// dispatcher or build a project here. Inputs still go through the regular
// scene and asset decoders and require a working Vulkan device.
internal static unsafe partial class Program
{
    private static void CheckLayout()
    {
        Native.VerifyLayout(cosmic_player_version());
        if (sizeof(Settings) != cosmic_player_settings_size() || sizeof(Report) != 40 || sizeof(Vector2) != 8 ||
            sizeof(CompactTick) != 24 || sizeof(ControlBinding) != 4 || sizeof(PlayerProfile)!=56 ||
            sizeof(FilmSettings)!=32 || sizeof(MotionSettings)!=48 || sizeof(CharacterFrame)!=72 ||
            sizeof(UiBuffer)!=cosmic_player_ui_buffer_size() || sizeof(UiCommand)!=64)
            throw new NotSupportedException("Incompatible player layout");
    }

    private static (uint,uint) ImageSize(string value)
    {
        var sizes=value.Split('x');
        if (sizes.Length!=2) throw new ArgumentException("Supply WIDTHxHEIGHT");
        return (Number(sizes[0],8192),Number(sizes[1],8192));
    }

    private static Mode ParseRays(string value)=>value switch
    {
        "auto"=>0, "off"=>Mode.Raster, "hardware"=>Mode.HardwareRays, "software"=>Mode.SoftwareRays,
        _=>throw new ArgumentException("Choose auto, off, hardware or software for --rays")
    };

    private static void ValidateIntegrator(Mode flags,uint resolution)
    {
        if (flags.HasFlag(Mode.SurfaceCache) && flags.HasFlag(Mode.Raster))
            throw new ArgumentException("Surface GI requires rays. Remove --raster or --rays off.");
        if (!flags.HasFlag(Mode.Reference)) return;
        if (resolution!=0)
            throw new ArgumentException("Path tracing uses full resolution. Remove --render-scale.");
        if ((flags & (Mode.PreferVolume | Mode.SurfaceCache))!=0)
            throw new ArgumentException("Use --gi volume or --gi cache for real-time lighting only. Remove --path-trace.");
        if (flags.HasFlag(Mode.Raster))
            throw new ArgumentException("Path tracing requires rays. Remove --raster or --rays off.");
    }

    private static Mode ParseGi(string value)=>value switch
    {
        "auto"=>0, "volume"=>Mode.PreferVolume, "cache"=>Mode.SurfaceCache,
        _=>throw new ArgumentException("Choose auto, cache or volume for --gi")
    };

    // Reserve the low word for RenderQuality. The high word is the
    // real-time input scale, independent of the selected light budget.
    private static uint ParseRenderScale(string value)
    {
        if (!double.TryParse(value,NumberStyles.Float,CultureInfo.InvariantCulture,out double scale) ||
            !(scale is >=.5 and <=1))
            throw new ArgumentException("Supply a number from 0.5 to 1 for --render-scale");
        return (uint)Math.Round(30000*scale)<<16;
    }

    // Values match gallery::RenderQuality in both native hosts.
    private static uint ParseQuality(string value)=>value switch
    {
        "high"=>0, "balanced"=>1, "ultra"=>2, "performance"=>3,
        _=>throw new ArgumentException("Choose performance, balanced, high or ultra for --quality")
    };

    private static string StageImage(string capture,uint frames,bool allowExr=false)
    {
        string? folder=Path.GetDirectoryName(capture);
        var extension=Path.GetExtension(capture).ToLowerInvariant();
        if (frames==0 || (extension!=".png" && (!allowExr || extension!=".exr")) ||
            !Directory.Exists(folder) || File.Exists(capture) || Directory.Exists(capture))
            throw new ArgumentException(allowExr
                ? "Supply a frame count and a new PNG or EXR path in an existing directory"
                : "Supply a frame count and a new PNG path in an existing directory");
        return Path.Combine(folder,$"Cosmic-{Guid.NewGuid():N}{extension}");
    }

    private static int CaptureAuthored(string[] args,ref string? staged)
    {
        if (GameHost) throw new ArgumentException("The contents of an exported game are fixed");
        string? scene=null,assets=null,capture=null,cache=null;
        Mode flags=Mode.Authored;
        uint width=640,height=360,frames=8,quality=0,resolution=0;
        uint workers=Project.DefaultWorkerLimit;
        var seen=new HashSet<string>(StringComparer.Ordinal);
        for (int i=1;i<args.Length;++i)
        {
            string key=args[i];
            if (!seen.Add(key)) throw new ArgumentException($"Repeated capture option {key}");
            string Value()=>++i<args.Length ? args[i] : throw new ArgumentException($"Missing value for {key}");
            switch (key)
            {
                case "--scene": scene=Path.GetFullPath(Value()); break;
                case "--catalog":
                case "--library":
                    if (assets!=null) throw new ArgumentException("Choose one asset provider");
                    if (key=="--library") flags|=Mode.Imported;
                    assets=Path.GetFullPath(Value());
                    break;
                case "--capture": capture=Path.GetFullPath(Value()); break;
                case "--pipeline-cache": cache=Path.GetFullPath(Value()); break;
                case "--frames": frames=Number(Value(),16384); break;
                case "--workers": workers=Number(Value(),Project.MaximumWorkerLimit); break;
                case "--size": (width,height)=ImageSize(Value()); break;
                case "--validation": flags|=Mode.Validate; break;
                case "--raster" when !seen.Contains("--rays"): flags|=Mode.Raster; break;
                case "--rays" when !seen.Contains("--raster"): flags|=ParseRays(Value()); break;
                case "--path-trace": flags|=Mode.Reference; break;
                case "--quality": quality=ParseQuality(Value()); break;
                case "--render-scale": resolution=ParseRenderScale(Value()); break;
                case "--gi": flags|=ParseGi(Value()); break;
                case "--diagnostics": flags|=Mode.Diagnostics; break;
                case "--pipeline-statistics": flags|=Mode.PipelineStatistics; break;
                case "--serial-pipelines": flags|=Mode.SerialPipelines; break;
                default: throw new ArgumentException($"Unsupported authored capture option {key}");
            }
        }
        if (scene==null || assets==null || capture==null)
            throw new ArgumentException("Use --authored --scene FILE with --catalog or --library and --capture PNG or EXR");
        ValidateIntegrator(flags,resolution);
        if (string.Equals(cache,capture,StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("Use distinct pipeline cache and image paths");
        CheckLayout();
        staged=StageImage(capture,frames,allowExr:true);
        byte* error=stackalloc byte[1024];
        Report report;
        fixed (byte* application=System.Text.Encoding.UTF8.GetBytes(AppContext.BaseDirectory+"\0"))
        {
            Settings settings=new() { Width=width,Height=height,Frames=frames,Flags=flags,TapX=-1,TapY=-1,
                                      Quality=quality|resolution,Application=(nint)application };
            int code=cosmic_player_run_workers(scene,assets,staged,cache,null,in settings,null,0,out report,error,1024,null,null,workers);
            if (code!=0)
                throw new InvalidOperationException(Marshal.PtrToStringUTF8((nint)error) ?? "Capture failed");
        }
        if (report.Frames!=frames || report.Ticks!=0 || report.Dropped!=0)
            throw new InvalidDataException("Authored capture changed the simulation clock");
        File.Move(staged,capture,false);
        staged=null;
        Console.WriteLine($"Authored frames={report.Frames} ticks=0 retries={report.Retries} world={report.Digest:x16}");
        if (flags.HasFlag(Mode.Reference)) Console.WriteLine($"Path traced samples per pixel={frames}");
        if (flags.HasFlag(Mode.Validate)) Console.WriteLine("Validation errors: 0");
        Console.WriteLine($"Saved {capture}");
        return 0;
    }
}
