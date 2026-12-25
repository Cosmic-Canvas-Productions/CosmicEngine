using Cosmic.Tools;
using System.Buffers.Binary;
using System.IO;
using System.Security.Cryptography;

namespace Cosmic.Studio;

internal sealed partial class LightingPane
{
    // A scene edit holds a stable key. The file is never overwritten, so a
    // different document, running game or undo entry can keep the earlier sky.
    internal static ulong PublishResource(string assets,Func<ulong,string> name,Action<string> write)
    {
        var temporary=GameResources.Resolve(assets,name(0)+"."+Guid.NewGuid().ToString("N")+".tmp",create:true);
        try
        {
            write(temporary);
            byte[] fingerprint;
            using (var input=File.OpenRead(temporary)) fingerprint=SHA256.HashData(input);
            ulong id=BinaryPrimitives.ReadUInt64LittleEndian(fingerprint);
            if (id==0) throw new InvalidDataException("A graphics resource cannot use the reserved empty ID");
            var target=GameResources.Resolve(assets,name(id));
            try { File.Move(temporary,target); }
            catch (IOException) when (File.Exists(target))
            {
                if ((File.GetAttributes(target)&FileAttributes.ReparsePoint)!=0)
                    throw new InvalidDataException("Linked graphics resources are unsupported");
                using var prior=File.OpenRead(target);
                if (!SHA256.HashData(prior).AsSpan().SequenceEqual(fingerprint))
                    throw new InvalidDataException("Another graphics resource already uses this ID");
            }
            return id;
        }
        finally { File.Delete(temporary); }
    }

    private sealed record SkyChoice(SkyModel Model,ulong Id,string Label)
    {
        public override string ToString()=>Label;
    }

    private static readonly SkyChoice[] builtins=[
        new(SkyModel.Panorama,0,"Panorama"),new(SkyModel.Atmosphere,0,"Atmosphere")];
    private SkyChoice[] skies=builtins;
    private string? skyLibrary;

    // Keep file-backed panoramas and scene-embedded lights in separate ID spaces.
    private static ulong ExternalSky(SceneLighting value)=>
        value.SkyModel==SkyModel.ImageBased ? 0 : value.Panorama;

    private void RefreshSkies()
    {
        var project=s.Project;
        if (!project.HasLibrary) {skyLibrary=null; skies=builtins; return;}
        var library=project.Library;
        if (skyLibrary==library.Digest) return;
        var ids=project.ImageLights();
        var names=new Dictionary<ulong,string>();
        if (ids.Length!=0)
            for (uint i=0;i<library.Models;i++)
            {
                var asset=project.ModelAt(i);
                if (asset.ImageLight!=0) names[asset.ImageLight]=asset.Name;
            }
        skies=[..builtins,..ids.Select(id=>new SkyChoice(SkyModel.ImageBased,id,
            names.TryGetValue(id,out var name) ? $"{name} · {id}" : $"Environment {id}"))];
        skyLibrary=library.Digest;
    }

    private Control SkyField()
    {
        var combo=new ComboBox{HorizontalAlignment=HorizontalAlignment.Stretch,MinHeight=28};
        Avalonia.Automation.AutomationProperties.SetName(combo,"Sky model");
        combo.SelectionChanged+=(_,_)=>
        {
            if (syncing || combo.SelectedItem is not SkyChoice choice) return;
            if (choice.Model==SkyModel.ImageBased)
            {
                if (saved.SkyModel==choice.Model && saved.Panorama==choice.Id) return;
                Set(saved with {SkyModel=choice.Model,Panorama=choice.Id,SkyLux=1,SkyTint=new(1,1,1),
                    SkyRotation=0,SunLux=0,Metering=MeterMode.Automatic});
            }
            else Set(saved with {SkyModel=choice.Model,Panorama=ExternalSky(saved)});
        };
        bind.Add(value=>
        {
            if (!ReferenceEquals(combo.ItemsSource,skies)) combo.ItemsSource=skies;
            combo.SelectedItem=skies.FirstOrDefault(x=>x.Model==value.SkyModel &&
                (x.Model!=SkyModel.ImageBased || x.Id==value.Panorama));
        });
        return Across("92,*",Label("Sky model",12,Muted),combo);
    }

    private Control PanoramaField()
    {
        var name=Label("",12,Muted);
        var clear=ActionButton("Clear",()=>Set(saved with {Panorama=0,SkyModel=SkyModel.Panorama}),"Restore the uniform panorama");
        var import=ActionButton("Import HDR…",()=>_ = ImportPanorama(),
            "Choose a 2:1 Radiance panorama. Studio computes diffuse lighting and glossy reflections.");
        bind.Add(value=>
        {
            name.Text=value.SkyModel==SkyModel.ImageBased ? "Lighting from imported scene" :
                value.Panorama==0 ? "Uniform panorama" : GameResources.Sky(value.Panorama);
            clear.IsEnabled=value.Panorama!=0;
        });
        return Column(name,Row(import,clear));
    }

    private Control FramePassField()
    {
        var name=Label("",12,Muted);
        var clear=ActionButton("Clear",()=>Set(saved with {FramePass=0}),"Restore the built-in display path");
        var import=ActionButton("Import pass…",()=>_ = ImportFramePass(),
            "Choose a .cfx asset from Cosmic.FramePassBuilder. The pass runs in linear color before UI.");
        bind.Add(value=>
        {
            name.Text=value.FramePass==0 ? "No custom pass" : GameResources.FramePass(value.FramePass);
            clear.IsEnabled=value.FramePass!=0;
        });
        return Column(name,Row(import,clear));
    }

    private async Task ImportFramePass()
    {
        if (importing || closed || revision==null) return;
        importing=true;
        var expected=revision;
        var assets=s.Options.AssetsDirectory;
        try
        {
            var path=await Pick(host,"Choose a Cosmic frame pass","*.cfx");
            if (path==null || closed) return;
            if (revision!=expected || assets!=s.Options.AssetsDirectory || s.State.Playing)
                throw new InvalidOperationException("The scene changed during import. Choose the pass again to apply it.");
            var id=PublishResource(assets,GameResources.FramePass,destination=>
            {
                if (new FileInfo(path).Length>8+32*FramePassBuilder.MaximumNodes)
                    throw new InvalidDataException("A Cosmic frame pass supports at most 64 operations.");
                File.Copy(path,destination);
                Native.Check(Host.cosmic_validate_frame_program(destination));
            });
            Set(saved with {FramePass=id});
            s.Report("Imported "+GameResources.FramePass(id));
        }
        catch (Exception ex) { if (!closed) s.Error(ex); }
        finally { importing=false; }
    }

    private bool importing;
    private async Task ImportPanorama()
    {
        if (importing || closed || revision==null) return;
        importing=true;
        var expected=revision;
        var assets=s.Options.AssetsDirectory;
        try
        {
            var path=await Pick(host,"Choose a 2:1 Radiance panorama","*.hdr");
            if (path==null || closed) return;
            s.Report("Baking environment lighting…");
            var id=await Task.Run(()=>PublishResource(assets,GameResources.Sky,
                destination=>Native.Check(Host.cosmic_bake_panorama(path,destination))));
            if (closed) return;
            if (revision!=expected || assets!=s.Options.AssetsDirectory || s.State.Playing)
                throw new InvalidOperationException("The scene changed during import. Choose the HDR again to apply it.");
            Set(saved with {Panorama=id,SkyModel=SkyModel.Panorama});
            s.Report("Imported "+GameResources.Sky(id));
        }
        catch (Exception ex) { if (!closed) s.Error(ex); }
        finally { importing=false; }
    }
}
