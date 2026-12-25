using System.Globalization;
using Avalonia.Platform.Storage;
namespace Cosmic.Studio;
internal sealed partial class MaterialPane
{
    private static readonly FilePickerFileType TextureFileType=new("PNG, JPEG, WebP, Basis KTX2 or DDS")
        {Patterns=["*.png","*.jpg","*.jpeg","*.webp","*.ktx2","*.dds"]};
    private readonly Dictionary<(int Instance,int Node,string Property),string> drafts=[];
    internal ComboBox[] Pins {get;private set;}=[];
    internal ComboBox? SurfaceChoice {get;private set;}
    internal TextBox? Absorption {get;private set;}
    private static float Float(string text)=>float.TryParse(text,NumberStyles.Float,CultureInfo.InvariantCulture,out float n) &&
        float.IsFinite(n) ? n : throw new InvalidDataException("Use a finite number.");
    private void SurfaceFields(SurfaceGraph graph,int instance,Func<string,string,Action<string>,TextBox> edit)
    {
        var profile=graph.Profile(instance);
        var choice=SurfaceChoice=new ComboBox{FontSize=12,MinHeight=27,HorizontalAlignment=HorizontalAlignment.Stretch,
            ItemsSource=Enum.GetValues<SurfaceModel>().Where(model=>
                !graph.SpecularGlossiness && graph.Native?.Optics==null ||
                !SurfaceProfile.New(model).IsUnlit).ToArray(),SelectedItem=profile.Model};
        options.Children.Add(Across("85,*",Label("Surface",12,Muted),choice));
        choice.SelectionChanged+=(_,_)=>
        {
            if (Graph!=graph || Instance!=instance || choice.SelectedItem is not SurfaceModel model || model==profile.Model) return;
            Try(()=>
            {
                if (drafts.Keys.Any(k=>k.Instance==instance && k.Node==Selected))
                    throw new InvalidOperationException("Press Enter or Escape to finish the current field.");
                Change(graph.WithProfile(instance,SurfaceProfile.New(model)));
            });
            if (Graph==graph) choice.SelectedItem=profile.Model;
        };
        if (profile.Model==SurfaceModel.Glass)
        {
            Value=edit("Index of refraction   ·   1 to 3",EditService.Number(profile.Ior),
                v=>Change(graph.WithProfile(instance,profile with {Ior=Float(v)})));
            Absorption=edit("Optical depth   ·   0 is clear",EditService.Number(profile.OpticalDepth),
                v=>Change(graph.WithProfile(instance,profile with {OpticalDepth=Float(v)})));
        }
        else if (profile.Model==SurfaceModel.Emitter)
        {
            Value=edit("White luminance   ·   cd/m²",EditService.Number(profile.Weight),
                v=>Change(graph.WithProfile(instance,profile with {Weight=Float(v)})));
        }
        else if (!profile.IsUnlit)
        {
            string label=profile.Model switch
            {
                SurfaceModel.Textile=>"Transmission",
                SurfaceModel.Foliage=>"Thickness map scale",
                _=>"Wettable fraction"
            };
            Value=edit(label+"   ·   0 to 1",EditService.Number(profile.Weight),
                v=>Change(graph.WithProfile(instance,profile with {Weight=Float(v)})));
        }
        if (instance==0 && profile.Model is not (SurfaceModel.Emitter or SurfaceModel.Glass))
            edit("Alpha cutoff   ·   0 disables",EditService.Number(graph.Cutoff),v=>Change(graph with {Cutoff=Float(v)}));
        if (instance==0 && profile.Model==SurfaceModel.Solid)
        {
            var both=new CheckBox{Content="Double-sided   ·   shared",IsChecked=graph.DoubleSided(0),FontSize=12,
                IsEnabled=!graph.SolidVolume};
            if (graph.SolidVolume) both.Hint("Volumes with thickness use front faces.");
            both.Click+=(_,_)=>Try(()=>Change(graph.WithFrontOnly(both.IsChecked!=true)));
            options.Children.Add(both);
        }
        string note=profile.Model switch
        {
            SurfaceModel.Unlit=>"Display base color with vertex tint from either side. This surface creates no light source.",
            SurfaceModel.UnlitFront=>"Display base color with vertex tint on front faces only. This surface creates no light source.",
            SurfaceModel.Emitter=>"A one-sided area light. The mean base color tints the whole emitter. Use a separate object per light.",
            SurfaceModel.Glass=>"Use one sheet per pane. The graph keeps its maps for other surfaces. Glass ignores them.",
            SurfaceModel.Textile=>"The metal thread input replaces the dyed weave. Lower it for softer cloth.",
            SurfaceModel.Foliage=>"White transmits more light. Black blocks it. Use base alpha and a cutoff for cutouts.",
            _=>graph.Cutoff>0 ? "Cutouts stay dry." : "Use Lighting → Weather to see water on upward surfaces."
        };
        if (graph.SpecularGlossiness && profile.Model is not (SurfaceModel.Emitter or SurfaceModel.Glass))
        {
            uint uv=graph.Channels!.Source.SurfaceSampler>>8;
            note=$"Diffuse uses UV{graph.Channels.Source.ColorSampler>>8}. Specular RGB and glossiness share UV{uv}. "+
                "Publishing keeps both samplers and uses glossiness as the specular texture’s alpha.";
        }
        var description=Label(note,12,Muted);
        description.TextWrapping=TextWrapping.Wrap;
        description.TextTrimming=TextTrimming.None;
        options.Children.Add(description);
        if (instance==0 && graph.Native is {} original)
        {
            // These factors multiply all instances after sampling. A color
            // edit must never paint over a texture or change its dimensions.
            void Set(SourceMaterial updated)=>Change(graph with {Channels=graph.Channels! with {Native=updated}});
            static string Number(float value)=>value.ToString("R",CultureInfo.InvariantCulture);
            static string Components(SourceFactor factor,bool pair=false)=>pair ?
                $"{Number(factor.X)} {Number(factor.Y)}" :
                $"{Number(factor.X)} {Number(factor.Y)} {Number(factor.Z)} {Number(factor.W)}";
            static SourceFactor Factor(string text,bool pair=false)
            {
                var values=text.Split(' ',StringSplitOptions.RemoveEmptyEntries);
                if (values.Length!=(pair ? 2 : 4))
                    throw new InvalidDataException("Enter each factor separately, with spaces between values.");
                return new(Float(values[0]),Float(values[1]),pair ? 1 : Float(values[2]),pair ? 1 : Float(values[3]));
            }
            options.Children.Add(Label("Source factors   ·   shared",12,Fore,true));
            edit(graph.SpecularGlossiness ? "Diffuse RGBA   ·   linear" : "Base RGBA   ·   linear",
                Components(original.Color),v=>Set(original with {Color=Factor(v)}));
            if (!profile.IsUnlit)
            {
                bool pair=!graph.SpecularGlossiness;
                edit(pair ? "Roughness and metallic" : "Specular RGB and glossiness",
                    Components(original.Finish,pair),v=>Set(original with {Finish=Factor(v,pair)}));
                var scalars=original.Scalars;
                if (scalars.RoughnessFactor is {} roughness)
                    edit("Roughness override",Number(roughness),v=>Set(original with {Scalars=scalars with {RoughnessFactor=Float(v)}}));
                if (scalars.MetallicFactor is {} metallic)
                    edit("Metallic override",Number(metallic),v=>Set(original with {Scalars=scalars with {MetallicFactor=Float(v)}}));
                edit("Normal scale",Number(original.NormalScale),v=>Set(original with {NormalScale=Float(v)}));
                if (original.Occlusion!=null)
                    edit("Occlusion strength",Number(original.Visibility),v=>Set(original with {Visibility=Float(v)}));
                var film=original.Film;
                if (film.HasCoat)
                {
                    edit("Clearcoat strength",Number(film.Coat),v=>Set(original with {Film=film with {Coat=Float(v)}}));
                    bool gloss=((film.RoughnessMap?.Sampler ?? 0)&SurfaceChannels.Complement)!=0;
                    edit(gloss ? "Clearcoat glossiness" : "Clearcoat roughness",Number(film.Roughness),
                        v=>Set(original with {Film=film with {Roughness=Float(v)}}));
                    if (film.NormalMap!=null) edit("Coat normal scale",Number(film.NormalScale),
                        v=>Set(original with {Film=film with {NormalScale=Float(v)}}));
                }
                if (film.Transmits) edit("Transmission",Number(film.Transmission),
                    v=>Set(original with {Film=film with {Transmission=Float(v)}}));
                edit("Source IOR   ·   0 is infinite",Number(film.Ior),
                    v=>Set(original with {Film=film with {Ior=Float(v)}}));
                if (original.Optics is {} optics)
                    OpticalFields(optics,edit,v=>Set(original with {Optics=v}));
            }
            if (original.Expressions is {} layers)
                ExpressionFields(layers,edit,v=>Set(original with {Expressions=v}));
        }
        if (instance>0)
        {
            if (Current.Surface!=null) options.Children.Add(ActionButton("Inherit base surface",
                ()=>Try(()=>Change(graph.WithProfile(instance,null)))));
            else options.Children.Add(Label("Inheriting base surface",12,Muted));
        }
    }
    private void Properties()
    {
        options.Children.Clear();
        Value=Absorption=null;
        SurfaceChoice=null;
        var graph=Graph;
        int instance=Instance;
        var node=graph.Current(Selected,instance);
        bool original=instance==0;
        var head=Across("*,Auto",Label($"#{node.Id}   {node.Op}",13,Fore,true),
            Label(original ? "Base" : "Instance",12,Muted));
        head.Margin=new(0,6,0,2);
        options.Children.Add(head);
        TextBox Edit(string property,string text,Action<string> apply)
        {
            var key=(instance,node.Id,property);
            var input=Entry(drafts.GetValueOrDefault(key,text),property);
            void Accept()
            {
                if (Graph!=graph || Instance!=instance) throw new InvalidOperationException("Review this node again.");
                string value=input.Text?.Trim() ?? "";
                drafts.Remove(key);
                try {apply(value);}
                catch {drafts[key]=value;Buttons();throw;}
            }
            input.TextChanged+=(_,_)=>
            {
                if (Graph!=graph || Instance!=instance || node.Id!=Selected) return;
                if (input.Text==text) drafts.Remove(key);else drafts[key]=input.Text ?? "";
                Buttons();
            };
            input.KeyDown+=(_,e)=>
            {
                if (e.Key==Key.Escape) {input.Text=text;drafts.Remove(key);e.Handled=true;}
                if (e.Key==Key.Return) {e.Handled=true;Try(Accept);}
            };
            options.Children.Add(Label(property,12,Muted));
            options.Children.Add(Across("*,30",input,IconButton("check","Set "+property,()=>Try(Accept))));
            return input;
        }
        if (node.Op==SurfaceOp.Output) SurfaceFields(graph,instance,Edit);
        if (original)
            Edit("Label",node.Label,v=>Change(Graph.Change(node with {Label=SurfaceGraph.Name(v)}),draw:false));
        if (node.Op==SurfaceOp.Color)
            Value=Edit("Color   ·   #RRGGBB or #RRGGBBAA",node.Tint,v=>Change(Graph.Set(instance,node with {Tint=v})));
        if (node.Op==SurfaceOp.Number)
            Value=Edit("Number   ·   0 to 1",EditService.Number(node.Value),v=>Change(Graph.Set(instance,node with {Value=Float(v)})));
        if (original && node.Op is SurfaceOp.Checker or SurfaceOp.Texture or SurfaceOp.Channel or SurfaceOp.Gradient)
        {
            var label=node.Op switch {SurfaceOp.Channel=>"Channel   ·   0 R, 1 G, 2 B, 3 A",
                SurfaceOp.Gradient=>"Angle   ·   0° to 360°",_=>"Repeat   ·   0.125 to 128"};
            Value=Edit(label,EditService.Number(node.Value),v=>Change(Graph.Change(node with {Value=Float(v)})));
        }
        if (node.Op==SurfaceOp.Texture)
        {
            string caption=node.Map!=null && Document.Maps.TryGetValue(node.Map,out var map) ?
                $"Change   ·   {map.Width} × {map.Height}" : "Choose texture…";
            var linear=new CheckBox{Content="Linear data (PBR or normal)",IsChecked=node.Linear,FontSize=12};
            linear.Click+=(_,_)=>Try(()=>Change(Graph.Change(node with {Linear=linear.IsChecked==true})));
            options.Children.Add(ActionButton(caption,()=>_=Run(async ()=>
            {
                var files=await Owner.StorageProvider.OpenFilePickerAsync(new(){Title="Texture",AllowMultiple=false,
                    FileTypeFilter=[TextureFileType]});
                if (files.FirstOrDefault()?.TryGetLocalPath() is {} file) await AttachTexture(node.Id,file);
            })));
            if (original) options.Children.Add(linear);
        }
        var ports=graph.Ports(node.Op,instance);
        var candidates=graph.Nodes.Where(n=>n.Op!=SurfaceOp.Output && n.Id!=node.Id).ToArray();
        Pins=new ComboBox[ports.Length];
        for (int i=0;i<ports.Length;i++)
        {
            int port=i;
            var input=Pins[i]=new ComboBox{FontSize=12,MinHeight=27,HorizontalAlignment=HorizontalAlignment.Stretch,
                ItemsSource=candidates.Select(n=>$"#{n.Id}  {n.Label}").Prepend("Unlinked").ToArray(),
                SelectedIndex=Array.FindIndex(candidates,n=>n.Id==node.Inputs[port])+1,IsEnabled=original};
            input.SelectionChanged+=(_,_)=>
            {
                if (Graph!=graph || !original || input.SelectedIndex<0) return;
                var source=input.SelectedIndex==0 ? 0 : candidates[input.SelectedIndex-1].Id;
                if (source==node.Inputs[port]) return;
                Wire(node.Id,port,source);
                if (Graph==graph) input.SelectedIndex=Array.FindIndex(candidates,n=>n.Id==node.Inputs[port])+1;
            };
            options.Children.Add(Across("85,*",Label(ports[port],12,Muted),input));
        }
        if (Current.Overrides.Any(o=>o.Node==node.Id))
            options.Children.Add(ActionButton("Inherit base value",()=>Try(()=>Change(Graph.Set(instance,node,true)))));
        if (original && node.Op!=SurfaceOp.Output)
            options.Children.Add(ActionButton("Remove node",Remove));
    }
    internal async Task AttachTexture(int node,string file)
    {
        var graph=Graph;
        var entry=graph.Nodes.Single(x=>x.Id==node && x.Op==SurfaceOp.Texture);
        await LoadTexture(file,digest=>graph.Set(Instance,entry with {Map=digest}));
    }
    private async Task LoadTexture(string file,Func<string,SurfaceGraph> update)
    {
        int instance=Instance;
        var graph=Graph;
        var maps=Document.Maps;
        using var inputs=new GraphInputs(space:s.Activity.Budget,resident:maps.Values.Sum(m=>m.ResidentBytes));
        var cancel=s.Token;
        var map=await Task.Run(()=>
        {
            var input=inputs.Read(file,graph.Native!=null,cancel);
            if (input.Deferred) input.ReadBytes(data=>Host.MaterialInput(data,0,0,false,false));
            return input;
        },cancel);
        cancel.ThrowIfCancellationRequested();
        if (closed || Busy || graph!=Graph || instance!=Instance || maps!=Document.Maps)
            throw new InvalidOperationException("The graph changed while loading the texture.");
        var next=update(map.Digest);
        if (!maps.TryAdd(map.Digest,map)) {Change(next);return;}
        try {Change(next);}
        finally
        {
            if (Graph!=graph) inputs.Take();
            else maps.Remove(map.Digest);
        }
    }
}
