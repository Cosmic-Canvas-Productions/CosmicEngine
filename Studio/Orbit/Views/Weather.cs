using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class LightingPane
{
    // Presets change the illumination and its exposure together. Preserve
    // the artist's framing, focus, motion settings and emissive materials.
    private static SceneLighting ClearSky(SceneLighting x)=>x with
    {
        SkyModel=SkyModel.Atmosphere,Panorama=ExternalSky(x),SunDirection=new(.52f,.47f,.81f),SunColor=new(1,.986f,.96f),
        SunRadius=.00465f,SkyTint=new(1,1,1),SourceLux=130000,Aerosol=1,Ozone=300,
        CloudCoverage=0,CloudBase=1400,CloudDepth=1700,CloudDensity=.024f,WindX=0,WindZ=0,
        FogDensity=0,FogBase=0,FogFalloff=.1f,FogAnisotropy=.48f,FogColor=new(.95f,.965f,.98f),
        Wetness=0,Pooling=0,Metering=MeterMode.Automatic,MinEV=1,MaxEV=18,Ev100=12.5f,
        ToneMap=DisplayCurve.AgX,Bloom=.045f,Vignette=.28f,WhiteBalance=6504,Tint=0,
        LocalExposure=.25f,Compensation=-.5f
    };

    private static SceneLighting Overcast(SceneLighting x)=>ClearSky(x) with
    {
        SunDirection=new(-.63f,.46f,.39f),SkyTint=new(.82f,.93f,1),Aerosol=1.75f,
        CloudCoverage=.69f,WindX=4,WindZ=-1.5f,FogDensity=.005f,LocalExposure=.33f,Compensation=-.35f
    };

    private static SceneLighting AfterRain(SceneLighting x)=>Overcast(x) with
    {
        SunDirection=new(.55f,.18f,.77f),SkyTint=new(.44f,.68f,1),Aerosol=2.6f,
        CloudCoverage=.5f,WindX=7.5f,WindZ=-3,FogDensity=.012f,FogFalloff=.17f,
        FogColor=new(.72f,.87f,1),Wetness=.82f,Pooling=.68f,Bloom=.06f,WhiteBalance=6900,Compensation=-.6f
    };

    private void Weather(StackPanel page)
    {
        var looks=Across("*,*,*",Preset("Clear","#B2DBFF",ClearSky),
            Preset("Overcast","#B9C1D5",Overcast),Preset("After rain","#7EBBB8",AfterRain));
        looks.ColumnSpacing=5;
        page.Children.Add(looks);
        var enable=ActionButton("Use atmosphere",()=>Set(saved with
        {
            SkyModel=SkyModel.Atmosphere,Panorama=ExternalSky(saved),Metering=MeterMode.Automatic,CloudCoverage=.5f
        }),"Use a physical sky with half cloud cover and automatic exposure");
        enable.HorizontalAlignment=HorizontalAlignment.Stretch;
        Section(page,"Clouds",
            When(x=>!Physical(x),Column(Label("Clouds need an atmospheric sky.",12,Muted),enable)),
            When(Physical,Column(
                Number("Coverage",0,1,.01f,x=>x.CloudCoverage,(x,v)=>x with {CloudCoverage=v}),
                Number("Base m",300,12000,10,x=>x.CloudBase,(x,v)=>x with {CloudBase=v}),
                Number("Depth m",100,8000,10,x=>x.CloudDepth,(x,v)=>x with {CloudDepth=v}),
                Number("Extinction",0,.2f,.001f,x=>x.CloudDensity,(x,v)=>x with {CloudDensity=v},log:true)
                    .Hint("Light lost per meter at peak cloud density"),
                Number("Wind X m/s",-100,100,.1f,x=>x.WindX,(x,v)=>x with {WindX=v}),
                Number("Wind Z m/s",-100,100,.1f,x=>x.WindZ,(x,v)=>x with {WindZ=v}),
                Label("Wind moves the clouds during Play.",12,Muted))));
        Section(page,"Volumetric fog",
            Number("Density",0,10,.0001f,x=>x.FogDensity,(x,v)=>x with {FogDensity=v},log:true)
                .Hint("Extinction per meter at the base height. Zero turns off fog."),
            Number("Base height",-10000,10000,.05f,x=>x.FogBase,(x,v)=>x with {FogBase=v},log:true),
            Number("Falloff",0,10,.001f,x=>x.FogFalloff,(x,v)=>x with {FogFalloff=v},log:true)
                .Hint("Density decay per meter above the base height"),
            Number("Scattering",-.95f,.95f,.01f,x=>x.FogAnisotropy,(x,v)=>x with {FogAnisotropy=v})
                .Hint("Negative values favor backscatter. Positive values favor forward scattering."),
            ColorField("Fog color",x=>x.FogColor,(x,v)=>x with {FogColor=v},tint:false),
            Number("Radius m",.1f,1e6f,.1f,x=>x.FogRadius,(x,v)=>x with {FogRadius=v},log:true),
            Position("Center m",x=>x.FogCenter,(x,v)=>x with {FogCenter=v}));
        Section(page,"Surface water",
            Number("Wetness",0,1,.01f,x=>x.Wetness,(x,v)=>x with {Wetness=v}),
            Number("Pooling",0,1,.01f,x=>x.Pooling,(x,v)=>x with {Pooling=v})
                .Hint("Break a uniform water film into separate pools"));
    }

    private void Camera(StackPanel page)
    {
        page.Children.Add(ExposureGraph());
        Section(page,"Exposure",
            Choice("Metering",x=>x.Metering,(x,v)=>x with {Metering=v}),
            When(x=>x.Metering==MeterMode.Manual,Number("EV100",-10,30,.05f,x=>x.Ev100,(x,v)=>x with {Ev100=v})),
            When(x=>x.Metering==MeterMode.Automatic,Column(
                Number("Min EV",-10,30,.05f,x=>x.MinEV,(x,v)=>x with {MinEV=v,MaxEV=Math.Max(x.MaxEV,v)}),
                Number("Max EV",-10,30,.05f,x=>x.MaxEV,(x,v)=>x with {MaxEV=v,MinEV=Math.Min(x.MinEV,v)}),
                Number("Speed up",.001f,100,.01f,x=>x.SpeedUp,(x,v)=>x with {SpeedUp=v},log:true)
                    .Hint("Adaptation speed toward a higher EV, in stops per second"),
                Number("Speed down",.001f,100,.01f,x=>x.SpeedDown,(x,v)=>x with {SpeedDown=v},log:true)
                    .Hint("Adaptation speed toward a lower EV, in stops per second"))),
            Number("Bias EV",-16,16,.05f,x=>x.Compensation,(x,v)=>x with {Compensation=v})
                .Hint("Positive compensation brightens the image"),
            Number("Local",0,1,.01f,x=>x.LocalExposure,(x,v)=>x with {LocalExposure=v})
                .Hint("Recover shadow and highlight detail while retaining edges"));
        Section(page,"Color",
            Choice("Tone map",x=>x.ToneMap,(x,v)=>x with {ToneMap=v}),
            Number("White K",2000,25000,10,x=>x.WhiteBalance,(x,v)=>x with {WhiteBalance=v}),
            Number("Tint",-1,1,.01f,x=>x.Tint,(x,v)=>x with {Tint=v}));
        Section(page,"Focus & motion",
            FocusButton(),
            Number("Focus m",.05f,10000,.01f,x=>x.FocusDistance,(x,v)=>x with {FocusDistance=v},log:true),
            Number("Radius mm",0,100,.01f,x=>x.ApertureRadius*1000,(x,v)=>x with {ApertureRadius=v/1000},log:true)
                .Hint("Pupil radius in millimeters. Zero renders a pinhole camera."),
            Number("Shutter °",0,360,1,x=>x.Shutter*360,(x,v)=>x with {Shutter=v/360})
                .Hint("Motion blur duration in degrees. 180° exposes half a frame."));
        Section(page,"Lens",
            Number("Bloom",0,1,.001f,x=>x.Bloom,(x,v)=>x with {Bloom=v},log:true),
            Number("Spread °",.01f,10,.01f,x=>x.BloomAngle,(x,v)=>x with {BloomAngle=v},log:true),
            Number("Vignette",0,1,.01f,x=>x.Vignette,(x,v)=>x with {Vignette=v}),
            Number("Sharpness",0,1,.01f,x=>x.Sharpness,(x,v)=>x with {Sharpness=v}));
    }
}
