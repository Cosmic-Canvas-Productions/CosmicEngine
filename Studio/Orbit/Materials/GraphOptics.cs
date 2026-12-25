using System.Globalization;
using Avalonia.Automation;
using Avalonia.Platform.Storage;

namespace Cosmic.Studio;
internal sealed partial class MaterialPane
{
    private static readonly string[] OpticalChannels=["glTF default","R","G","B","A","Luminance"];
    private readonly HashSet<int> expandedOpticalMaps=[];

    private void OpticalFields(SourceOptics data,Func<string,string,Action<string>,TextBox> edit,Action<SourceOptics> set)
    {
        static string Number(float value)=>value.ToString("R",CultureInfo.InvariantCulture);
        void NumberField(string title,float value,Func<float,SourceOptics> apply)=>
            edit(title,Number(value),v=>set(apply(Float(v))));
        void ColorField(string title,SourceFactor value,Func<SourceFactor,SourceOptics> apply)
        {
            edit(title+"   ·   linear RGB",$"{Number(value.X)} {Number(value.Y)} {Number(value.Z)}",v=>
            {
                var rgb=v.Split(' ',StringSplitOptions.RemoveEmptyEntries);
                if (rgb.Length!=3) throw new InvalidDataException("Enter three color components separated by spaces.");
                set(apply(new(Float(rgb[0]),Float(rgb[1]),Float(rgb[2]),value.W)));
            });
        }
        void Group(string name)=>options.Children.Add(Label(name+"   ·   shared",12,Fore,true));
        void Maps(OpticalLayer layer)
        {
            for (int i=0;i<OpticalMaps.Count;i++)
                if (SourceOptics.Input(i,data.Mask).Layer==layer)
                    options.Children.Add(OpticalInput(i,data.Maps[i],data.Mask));
        }

        if (data.Has(OpticalLayer.Specular))
        {
            Group(data.Has(OpticalLayer.AbsoluteSpecular) ? "Specular reflectance (F0)" : "Dielectric reflection");
            ColorField("Specular color",data.Specular,x=>data with {Specular=x});
            NumberField("Specular strength",data.Specular.W,x=>data with {Specular=data.Specular with {W=x}});
            Maps(OpticalLayer.Specular);
        }
        if (data.Has(OpticalLayer.Volume))
        {
            Group("Volume");
            NumberField("Thickness   ·   mesh units",data.Surface.Z,x=>data with {Surface=data.Surface with {Z=x}});
            ColorField("Attenuation",data.Absorption,x=>data with {Absorption=x});
            edit("Attenuation distance or infinite",data.Absorption.W==float.MaxValue ? "infinite" : Number(data.Absorption.W),
                v=>set(data with {Absorption=data.Absorption with
                {
                    W=v.Equals("infinite",StringComparison.OrdinalIgnoreCase) ? float.MaxValue : Float(v)
                }}));
            Maps(OpticalLayer.Volume);
        }
        if (data.Has(OpticalLayer.Dispersion))
        {
            Group("Dispersion");
            NumberField("Dispersion",data.Surface.W,x=>data with {Surface=data.Surface with {W=x}});
        }
        if (data.Has(OpticalLayer.Sheen))
        {
            Group("Sheen");
            ColorField("Sheen color",data.Sheen,x=>data with {Sheen=x});
            NumberField("Sheen roughness",data.Sheen.W,x=>data with {Sheen=data.Sheen with {W=x}});
            Maps(OpticalLayer.Sheen);
        }
        if (data.Has(OpticalLayer.Anisotropy))
        {
            Group("Anisotropy");
            NumberField("Anisotropy strength",data.Surface.X,x=>data with {Surface=data.Surface with {X=x}});
            NumberField("Rotation   ·   radians",data.Surface.Y,x=>data with {Surface=data.Surface with {Y=x}});
            Maps(OpticalLayer.Anisotropy);
        }
        if (data.Has(OpticalLayer.Iridescence))
        {
            Group("Iridescence");
            var film=data.Iridescence;
            NumberField("Thin film IOR",film.X,x=>data with {Iridescence=film with {X=x}});
            NumberField("Thickness at black   ·   nm",film.Y,x=>data with {Iridescence=film with {Y=x}});
            NumberField("Thickness at white   ·   nm",film.Z,x=>data with {Iridescence=film with {Z=x}});
            NumberField("Iridescence strength",film.W,x=>data with {Iridescence=film with {W=x}});
            Maps(OpticalLayer.Iridescence);
        }
        if (data.Has(OpticalLayer.Retroreflection))
        {
            Group("Retroreflection");
            NumberField("Retroreflection strength",data.Retroreflection,x=>data with {Retroreflection=x});
            Maps(OpticalLayer.Retroreflection);
        }
        if (data.Has(OpticalLayer.Scatter))
        {
            Group("Material scattering");
            ColorField("Multiple scattering",data.Diffuse,x=>data with {Diffuse=x});
            NumberField("Scattering strength",data.Diffuse.W,x=>data with {Diffuse=data.Diffuse with {W=x}});
            NumberField("Phase anisotropy",data.ScatterAnisotropy,x=>data with {ScatterAnisotropy=x});
            Maps(OpticalLayer.Scatter);
        }
        if (data.Has(OpticalLayer.DiffuseTransmission))
        {
            Group("Diffuse transmission");
            ColorField("Transmission tint",data.Diffuse,x=>data with {Diffuse=x});
            NumberField("Diffuse transmission",data.Diffuse.W,x=>data with {Diffuse=data.Diffuse with {W=x}});
            Maps(OpticalLayer.DiffuseTransmission);
        }
    }

    private Expander OpticalInput(int index,SourceTexture? binding,OpticalLayer layers)
    {
        var graph=Graph;
        string title=SourceOptics.Input(index,layers).Caption;
        uint channel=SurfaceChannels.Channel(binding?.Sampler ?? 0);
        if (channel!=0)
        {
            var name=index==5 ? "Anisotropy strength" : title.Split('·')[0].Trim();
            title=$"{name}   ·   {OpticalChannels[channel]}";
        }
        var body=Column();
        string caption=binding!=null && Document.Maps.TryGetValue(binding.Map,out var map) ?
            $"Change   ·   {map.Width} × {map.Height}" : "Choose texture…";
        var choose=ActionButton(caption,()=>_=Run(async ()=>
        {
            var files=await Owner.StorageProvider.OpenFilePickerAsync(new(){Title=title,AllowMultiple=false,
                FileTypeFilter=[TextureFileType]});
            if (files.FirstOrDefault()?.TryGetLocalPath() is not {} file) return;
            if (graph!=Graph) throw new InvalidOperationException("The graph changed while choosing a texture.");
            await AttachOpticalTexture(index,file);
        }));
        if (binding==null) body.Children.Add(choose);
        else
        {
            body.Children.Add(Across("*,30",choose,IconButton("close","Remove "+title,
                ()=>Try(()=>Change(graph.WithOpticalMap(index,null))))));
            void Sampler(string name,int shift,uint mask,string[] choices)
            {
                int initial=(int)((binding.Sampler>>shift)&mask);
                var choice=new ComboBox {FontSize=12,MinHeight=27,HorizontalAlignment=HorizontalAlignment.Stretch,
                    ItemsSource=choices,SelectedIndex=initial};
                AutomationProperties.SetName(choice,$"{title} {name}");
                choice.SelectionChanged+=(_,_)=>
                {
                    if (Graph!=graph || Instance!=0 || choice.SelectedIndex<0 || choice.SelectedIndex==initial) return;
                    uint sampler=(binding.Sampler&~(mask<<shift))|((uint)choice.SelectedIndex<<shift);
                    Try(()=>Change(graph.WithOpticalMap(index,binding with {Sampler=sampler})));
                };
                body.Children.Add(Across("55,*",Label(name,12,Muted),choice));
            }
            if (SourceOptics.ScalarInput(index))
                Sampler("Channel",SurfaceChannels.ChannelShift,7,OpticalChannels);
            Sampler("Stream",8,31,Enumerable.Range(0,SourceMappings.Count).Select(i=>$"UV{i}").ToArray());
            Sampler("U",0,3,["Repeat","Clamp","Mirror"]);
            Sampler("V",2,3,["Repeat","Clamp","Mirror"]);
            Sampler("Mag",4,1,["Linear","Nearest"]);
            Sampler("Min",5,7,["Trilinear","Nearest","Linear","Nearest / nearest mip","Linear / nearest mip",
                "Nearest / linear mip"]);
        }
        var card=new Expander {Header=Label(title,12,Muted),Content=body,IsExpanded=expandedOpticalMaps.Contains(index),
            HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Stretch};
        AutomationProperties.SetName(card,title);
        card.PropertyChanged+=(_,e)=>
        {
            if (e.Property!=Expander.IsExpandedProperty) return;
            if (card.IsExpanded) expandedOpticalMaps.Add(index);
            else expandedOpticalMaps.Remove(index);
        };
        return card;
    }

    internal async Task AttachOpticalTexture(int index,string file)
    {
        var graph=Graph;
        if (Instance!=0 || graph.Native?.Optics is not {} optics ||
            (uint)index>=OpticalMaps.Count || !optics.Has(SourceOptics.Input(index,optics.Mask).Layer))
            throw new InvalidOperationException("Choose a texture on the base material's active layer.");
        uint sampler=optics.Maps[index]?.Sampler ?? 0;
        await LoadTexture(file,digest=>graph.WithOpticalMap(index,new(digest,sampler)));
    }
}
