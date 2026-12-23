using System.Globalization;
using Avalonia.Platform.Storage;
namespace Cosmic.Studio;
internal sealed partial class MaterialPane
{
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
            ItemsSource=Enum.GetValues<SurfaceModel>(),SelectedItem=profile.Model};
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
        else
        {
            string label=profile.Model switch
            {
                SurfaceModel.Textile=>"Transmission",
                SurfaceModel.Foliage=>"Thickness map scale",
                _=>"Wettable fraction"
            };
            Value=edit(label+"   ·   0 to 1",EditService.Number(profile.Weight),
                v=>Change(graph.WithProfile(instance,profile with {Weight=Float(v)})));
            if (instance==0) edit("Alpha cutoff   ·   0 disables",EditService.Number(graph.Cutoff),
                v=>Change(graph with {Cutoff=Float(v)}));
        }
        string note=profile.Model switch
        {
            SurfaceModel.Emitter=>"A one-sided area light. The mean base color tints the whole emitter. Use a separate object per light.",
            SurfaceModel.Glass=>"Use one sheet per pane. The graph keeps its maps for other surfaces. Glass ignores them.",
            SurfaceModel.Textile=>"The metal thread input replaces the dyed weave. Lower it for softer cloth.",
            SurfaceModel.Foliage=>"White transmits more light. Black blocks it. Use base alpha and a cutoff for cutouts.",
            _=>graph.Cutoff>0 ? "Cutouts stay dry." : "Use Lighting → Weather to see water on upward surfaces."
        };
        var description=Label(note,12,Muted);
        description.TextWrapping=TextWrapping.Wrap;
        description.TextTrimming=TextTrimming.None;
        options.Children.Add(description);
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
        if (original && node.Op==SurfaceOp.Texture)
        {
            string caption=node.Map!=null && Document.Maps.TryGetValue(node.Map,out var map) ?
                $"Change   ·   {map.Width} × {map.Height}" : "Choose PNG or JPEG…";
            var linear=new CheckBox{Content="Linear data (PBR or normal)",IsChecked=node.Linear,FontSize=12};
            linear.Click+=(_,_)=>Try(()=>Change(Graph.Change(node with {Linear=linear.IsChecked==true})));
            options.Children.Add(ActionButton(caption,()=>_=Run(async ()=>
            {
                var files=await Owner.StorageProvider.OpenFilePickerAsync(new(){Title="Texture",AllowMultiple=false,
                    FileTypeFilter=[new FilePickerFileType("PNG or JPEG"){Patterns=["*.png","*.jpg","*.jpeg"]}]});
                if (files.FirstOrDefault()?.TryGetLocalPath() is {} file) await AttachTexture(node.Id,file);
            })));
            options.Children.Add(linear);
        }
        var ports=SurfaceNode.Ports(node.Op,graph.Profile(instance).Model);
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
        if (Instance!=0) throw new InvalidOperationException("Choose the base material to replace a map.");
        var graph=Graph;
        var entry=graph.Nodes.Single(x=>x.Id==node && x.Op==SurfaceOp.Texture);
        var map=await Task.Run(()=>GraphMap.Read(file),s.Token);
        if (closed || graph!=Graph || Instance!=0) throw new InvalidOperationException("The graph changed while loading the texture.");
        var maps=Document.Maps;
        if (!maps.ContainsKey(map.Digest) && maps.Values.Sum(m=>m.Bytes)+map.Bytes>GraphLibrary.MapLimit)
            throw new InvalidOperationException("Preview input memory limit reached. Publish and reopen this graph to retire unused inputs.");
        maps.TryAdd(map.Digest,map);
        Change(graph.Change(entry with {Map=map.Digest}));
    }
}
