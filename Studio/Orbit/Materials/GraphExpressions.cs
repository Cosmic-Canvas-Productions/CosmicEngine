using System.Globalization;
using Avalonia.Automation;
using Avalonia.Platform.Storage;

namespace Cosmic.Studio;

// A primary sample stays connected to the existing node, scalar input
// or optical map. Updating it through the layer editor must update the
// same binding, even when two inputs currently share an immutable image.
internal static class ExpressionEdits
{
    private static int Node(SurfaceGraph graph,int target)
    {
        var direct=SourceMaterial.Direct(graph,0);
        return target==0 ? direct.Color : target==1 ? direct.Finish : direct.Normal;
    }

    internal static SourceTexture? ExpressionImage(this SurfaceGraph graph,int index)
    {
        var native=graph.Native!;
        var step=native.Expressions!.Steps[index];
        if (step.Op!=SourceStep.Primary) return step.Image;
        var source=graph.Channels!.Source;
        if (step.Target<3)
        {
            int id=Node(graph,step.Target);
            if (id==0) return null;
            return new(graph.Current(id,0).Map!,step.Target==0 ? source.ColorSampler :
                step.Target==1 ? source.SurfaceSampler : source.NormalSampler);
        }
        if (step.Target is >=9 and <14)
        {
            var scalar=native.Scalars[step.Target-9]!;
            return new(scalar.Map,scalar.Sampler);
        }
        return step.Target switch
        {
            3=>new(native.Emission!,source.EmissionSampler),
            4=>new(native.Occlusion!,source.OcclusionSampler),
            5=>native.Film.StrengthMap,6=>native.Film.RoughnessMap,
            7=>native.Film.NormalMap,8=>native.Film.TransmissionMap,
            _=>native.Optics!.Maps[step.Target-14]
        };
    }

    internal static SurfaceGraph WithExpressionImage(this SurfaceGraph graph,int index,SourceTexture image)
    {
        var native=graph.Native!;
        var program=native.Expressions!;
        var step=program.Steps[index];
        var channels=graph.Channels!;
        var source=channels.Source;
        if (step.Op==SourceStep.Sample)
            native=native with {Expressions=program.Replace(index,step with {Image=image})};
        else if (step.Op!=SourceStep.Primary)
            throw new InvalidOperationException("Choose a texture input.");
        else if (step.Target<5)
        {
            if (step.Target<3)
            {
                int id=Node(graph,step.Target);
                if (id==0) throw new InvalidOperationException("Edit the connected graph output.");
                graph=graph.Set(0,graph.Current(id,0) with {Map=image.Map});
            }
            else native=step.Target==3 ? native with {Emission=image.Map} : native with {Occlusion=image.Map};
            source=step.Target switch
            {
                0=>source with {ColorSampler=image.Sampler},1=>source with {SurfaceSampler=image.Sampler},
                2=>source with {NormalSampler=image.Sampler},3=>source with {EmissionSampler=image.Sampler},
                _=>source with {OcclusionSampler=image.Sampler}
            };
        }
        else if (step.Target<9)
        {
            var f=native.Film;
            native=native with {Film=step.Target switch
            {
                5=>f with {StrengthMap=image},6=>f with {RoughnessMap=image},
                7=>f with {NormalMap=image},_=>f with {TransmissionMap=image}
            }};
        }
        else if (step.Target<14)
        {
            var s=native.Scalars;
            var input=s[step.Target-9]! with {Map=image.Map,Sampler=image.Sampler};
            native=native with {Scalars=step.Target switch
            {
                9=>s with {Roughness=input},10=>s with {Metallic=input},
                11=>s with {Opacity=input},12=>s with {Height=input},_=>s with {Shininess=input}
            }};
        }
        else return graph.WithOpticalMap(step.Target-14,image);
        return graph with {Channels=channels with {Native=native,Source=source}};
    }
}

internal sealed partial class MaterialPane
{
    private static readonly string[] BlendNames=[
        "Translucent","Additive","Multiply","Multiply × 2","Over","Replace","Dissolve","Darken",
        "Color burn","Linear burn","Darker color","Lighten","Screen","Color dodge","Linear dodge",
        "Lighter color","Soft light","Hard light","Vivid light","Linear light","Pin light","Hard mix",
        "Difference","Exclusion","Subtract","Divide","Hue","Saturation","Color","Luminosity","Overlay"];
    private int selectedExpression;

    private void ExpressionFields(SourceExpressions program,Func<string,string,Action<string>,TextBox> edit,
        Action<SourceExpressions> set)
    {
        var graph=Graph;
        void Select(string label,string[] choices,int original,Action<int> update)
        {
            var choice=new ComboBox {FontSize=12,MinHeight=27,HorizontalAlignment=HorizontalAlignment.Stretch,
                ItemsSource=choices,SelectedIndex=original};
            AutomationProperties.SetName(choice,label);
            choice.SelectionChanged+=(_,_)=>
            {
                if (graph!=Graph || Instance!=0 || choice.SelectedIndex<0 || choice.SelectedIndex==original) return;
                Try(()=>update(choice.SelectedIndex));
            };
            options.Children.Add(Across("55,*",Label(label,12,Muted),choice));
        }
        void Number(string name,float value,Action<float> apply)=>
            edit(name,value.ToString("R",CultureInfo.InvariantCulture),v=>apply(Float(v)));
        options.Children.Add(Label("Texture layers   ·   shared",12,Fore,true));
        if (program.Rotated)
        {
            Select("Angle",["R","G","B","A","Luminance"],(int)program.RotationChannel,
                x=>set(program with {RotationChannel=(uint)x}));
            Number("Rotation   ·   turns",program.RotationScale,x=>set(program with {RotationScale=x}));
            Number("Angle map base",program.RotationBias,x=>set(program with {RotationBias=x}));
            Number("Angle map gain",program.RotationGain,x=>set(program with {RotationGain=x}));
        }
        var controls=program.Refraction??SourceRefraction.Identity;
        void SetOptics(SourceRefraction value)=>set(program.WithRefraction(value));
        if (program.Has(SourceExpressions.Index))
        {
            Select("IOR",["R","G","B","A","Luminance"],(int)controls.IorChannel,
                x=>SetOptics(controls with {IorChannel=(uint)x}));
            Number("IOR map base",controls.IorBias,x=>SetOptics(controls with {IorBias=x}));
            Number("IOR map gain",controls.IorGain,x=>SetOptics(controls with {IorGain=x}));
        }
        if (controls.Mode!=0)
        {
            Select("Glass",["Tinted","Wavefront 6","Wavefront 7"],(int)controls.Mode-1,
                x=>SetOptics(controls with {Mode=(uint)x+1}));
            Number("Transmission filter   ·   red",controls.Red,x=>SetOptics(controls with {Red=x}));
            Number("Transmission filter   ·   green",controls.Green,x=>SetOptics(controls with {Green=x}));
            Number("Transmission filter   ·   blue",controls.Blue,x=>SetOptics(controls with {Blue=x}));
        }
        if (program.Has(SourceExpressions.Filter))
        {
            Select("Filter",["RGB","R","G","B","A","Luminance"],(int)controls.FilterChannel,
                x=>SetOptics(controls with {FilterChannel=(uint)x}));
            Number("Filter map base",controls.FilterBias,x=>SetOptics(controls with {FilterBias=x}));
            Number("Filter map gain",controls.FilterGain,x=>SetOptics(controls with {FilterGain=x}));
        }
        if (program.Steps.Length==0) return;
        int index=selectedExpression=Math.Clamp(selectedExpression,0,program.Steps.Length-1);
        var step=program.Steps[index];
        string LabelFor(SourceStep entry,int i)
        {
            string target=SourceExpressions.Name(entry.Target).Replace("Texture","");
            string kind=entry.Op==SourceStep.Primary ? "Primary" :
                entry.Op==SourceStep.Sample ? "Image" : BlendNames[entry.Blend-1];
            return $"{i+1}   ·   {target}   ·   {kind}";
        }
        Select("Input",program.Steps.Select(LabelFor).ToArray(),index,i=>
        {
            selectedExpression=i;
            Properties();
        });
        if (step.Op is not (SourceStep.Primary or SourceStep.Sample))
        {
            Select("Mode",BlendNames,(int)step.Blend-1,i=>set(program.Replace(index,
                step with {Op=(step.Op&~31u)|(uint)(i+1)})));
            Number($"Opacity   ·   layer {index+1}",step.Opacity,x=>set(program.Replace(index,step with {Opacity=x})));
            return;
        }
        if (graph.ExpressionImage(index) is not {} image)
        {
            options.Children.Add(Label("Edit the connected graph output.",12,Muted));
            return;
        }
        string title=LabelFor(step,index);
        var map=Document.Maps[image.Map];
        options.Children.Add(ActionButton($"Change   ·   {map.Width} × {map.Height}",()=>_=Run(async ()=>
        {
            var files=await Owner.StorageProvider.OpenFilePickerAsync(new(){Title=title,AllowMultiple=false,
                FileTypeFilter=[TextureFileType]});
            if (files.FirstOrDefault()?.TryGetLocalPath() is not {} file) return;
            if (graph!=Graph || Instance!=0) throw new InvalidOperationException("The graph changed while choosing a texture.");
            await LoadTexture(file,digest=>graph.WithExpressionImage(index,image with {Map=digest}));
        })));
        void Sampler(string name,int shift,uint mask,string[] choices)=>
            Select(name,choices,(int)((image.Sampler>>shift)&mask),i=>Change(graph.WithExpressionImage(index,
                image with {Sampler=(image.Sampler&~(mask<<shift))|((uint)i<<shift)})));
        if (step.Op==SourceStep.Sample)
            Select("Source",["Material slot","Mesh UV"],step.VertexStream.HasValue ? 1 : 0,x=>
                set(program.Replace(index,step with
                {
                    Image=image with {Sampler=image.Sampler&255u},
                    VertexStream=x==0 ? null : (ushort)((image.Sampler>>8)&31u)
                })));
        if (step.VertexStream is {} vertex)
            edit("UV stream",vertex.ToString(CultureInfo.InvariantCulture),value=>
            {
                if (!ushort.TryParse(value,NumberStyles.None,CultureInfo.InvariantCulture,out var id))
                    throw new InvalidDataException("Enter a mesh UV stream from 0 to 65535.");
                set(program.Replace(index,step with {VertexStream=id}));
            });
        else
        {
            int count=step.Op==SourceStep.Primary && step.Target<14 ? 14 : SourceMappings.Count;
            Sampler("Stream",8,31,Enumerable.Range(0,count).Select(i=>$"UV{i}").ToArray());
        }
        Sampler("U",0,3,["Repeat","Clamp","Mirror"]);
        Sampler("V",2,3,["Repeat","Clamp","Mirror"]);
        Sampler("Mag",4,1,["Linear","Nearest"]);
        Sampler("Min",5,7,["Trilinear","Nearest","Linear","Nearest / nearest mip","Linear / nearest mip",
            "Nearest / linear mip"]);
        if (step.Op==SourceStep.Sample)
        {
            var a=step.Affine ?? SourceAffine.Identity;
            void Transform(SourceAffine value)=>set(program.Replace(index,step with
                {Affine=value==SourceAffine.Identity ? null : value}));
            Number("U from U",a.Ux,x=>Transform(a with {Ux=x}));
            Number("U from V",a.Uy,x=>Transform(a with {Uy=x}));
            Number("U offset",a.UOffset,x=>Transform(a with {UOffset=x}));
            Number("V from U",a.Vx,x=>Transform(a with {Vx=x}));
            Number("V from V",a.Vy,x=>Transform(a with {Vy=x}));
            Number("V offset",a.VOffset,x=>Transform(a with {VOffset=x}));
        }
    }
}
