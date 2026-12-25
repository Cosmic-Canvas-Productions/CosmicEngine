using Cosmic.Tools;
using Cosmic.Tools.Packages;

namespace Cosmic.Studio;

internal sealed record ModelRequest(ModelWorker Worker,Dictionary<string,string> Settings);

internal sealed class DecoderForm
{
    private readonly List<ModelWorker?> providers=[];
    private readonly ComboBox picker=new();
    private readonly StackPanel options=Column();
    private readonly Dictionary<string,Func<string>> values=[];
    internal readonly StackPanel Root=Column();
    internal DecoderForm(IEnumerable<ModelWorker> available,string extension,bool builtin,DecoderRecipe? previous=null)
    {
        if (builtin) providers.Add(null);
        providers.AddRange(available.Where(x=>x.Decoder.Extensions.Contains(extension,StringComparer.Ordinal)));
        if (providers.Count==0)
            throw new InvalidOperationException("No approved importer for "+extension+". Check its Worker grant in Packages.");
        if (providers.Count==1 && builtin) {Root.IsVisible=false;return;}
        picker.ItemsSource=providers.Select(x=>x?.Label ?? "Built-in model importer").ToArray();
        int selected=previous==null ? 0 : providers.FindIndex(x=>x?.Id==previous.Package && x.Store.Scope==previous.Scope);
        picker.SelectedIndex=Math.Max(0,selected);
        picker.HorizontalAlignment=HorizontalAlignment.Stretch;
        Root.Children.Add(Across("106,*",Label("Importer"),picker));
        Root.Children.Add(new ScrollViewer {MaxHeight=205,Content=options});
        void Show()
        {
            values.Clear();
            options.Children.Clear();
            if (picker.SelectedIndex<0 || providers[picker.SelectedIndex] is not { } worker) return;
            var spec=worker.Decoder;
            options.Children.Add(Label($"Isolated · {spec.InputBytes:N0} B input · {spec.OutputBytes:N0} B GLB · "+
                $"{spec.TimeoutMilliseconds:N0} ms",12,Muted));
            var saved=previous!=null && previous.Release==worker.Hash && previous.Scope==worker.Store.Scope &&
                previous.Package==worker.Id;
            if (previous!=null && !saved)
                options.Children.Add(Label("Importer changed. Review the current defaults.",12,Warn));
            foreach (var option in spec.Options)
            {
                string value=saved ? previous!.Options.GetValueOrDefault(option.Id,option.Default) : option.Default;
                Control field;
                if (option.Type=="boolean")
                {
                    var box=new CheckBox {IsChecked=value=="true"};
                    field=box;
                    values.Add(option.Id,()=>box.IsChecked==true ? "true" : "false");
                }
                else if (option.Type=="choice")
                {
                    var list=new ComboBox {ItemsSource=option.Choices,SelectedItem=value};
                    field=list;
                    values.Add(option.Id,()=>list.SelectedItem as string ?? "");
                }
                else
                {
                    var text=Entry(value).Hint(FormattableString.Invariant($"{option.Min} … {option.Max} · decimal point"));
                    field=text;
                    values.Add(option.Id,()=>text.Text ?? "");
                }
                options.Children.Add(Across("195,*",Label(option.Title).Hint(option.Title),field));
            }
        }
        picker.SelectionChanged+=(_,_)=>Show();
        Show();
    }
    internal ModelRequest? Read()
    {
        if (!Root.IsVisible) return null;
        if (picker.SelectedIndex<0) throw new InvalidOperationException("Choose a model importer.");
        var worker=providers[picker.SelectedIndex];
        return worker==null ? null : new(worker,worker.Decoder.Normalize(values.ToDictionary(x=>x.Key,x=>x.Value())));
    }
}

internal sealed partial class ProjectPane
{
    internal async Task ReimportDecoded(BrowserItem item,bool replace)
    {
        CurrentItem(item);
        if (!Operations.Editable || s.Game==null) throw new InvalidOperationException("Open an editable project and stop Play.");
        var source=item.Source!;
        var (recipe,original)=DecoderRecipe.Read(s.Game,source);
        var path=replace ? await Pick(Owner,"Choose a replacement input","*"+recipe.Extension) : original;
        if (path==null) return;
        var form=new DecoderForm(host.Packages.ModelWorkers,recipe.Extension,false,recipe);
        var dialog=new Window {Title="Reimport model",Width=535,SizeToContent=SizeToContent.Height,Background=PanelBg,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,ShowInTaskbar=false,CanResize=false};
        var error=Label("",12,ErrorBrush);
        ModelRequest? request=null;
        void Confirm()
        {
            try { request=form.Read();dialog.Close(); }
            catch (Exception e) {error.Text=e.Message;}
        }
        var body=Column(Label(replace ? path : "Retained input · "+recipe.Name,13,Fore).Hint(path),
            Label("Previous importer · "+recipe.Package+" "+recipe.Version,12,Muted),form.Root,error,
            Row(ActionButton("Cancel",dialog.Close),ActionButton("Review conversion",Confirm)));
        body.Spacing=10;
        dialog.Content=Surface(body,PanelBg,16);
        await dialog.ShowDialog(Owner);
        if (request==null) return;
        CurrentItem(item);
        string revision=s.Tools.Status().Revision;
        Importing=true;
        try
        {
            using var draft=await Operations.Decode(request.Worker,path,request.Settings,s.Token,replace ? null : recipe);
            Reviewing=true;
            if (await Ask(Owner,"Review model replacement",draft.Summary+"\n\nReplace "+source.Path+
                " while preserving its library references. The previous source and settings are retained.",
                "Cancel","Reimport")!=2) return;
            Reviewing=false;
            if (s.Tools.Status().Revision!=revision || s.Project.SourceAt(source.Index)!=source)
                throw new InvalidOperationException("The selected source changed during review.");
            var outcome=await Operations.Transfer(source.Index,"Model-"+Guid.NewGuid().ToString("N"),
                draft.Model,s.Token,decoded:draft);
            s.Report(outcome.Library.Warning ?? "Reimported · "+draft.Summary,outcome.Library.Warning!=null);
        }
        finally {Importing=Reviewing=false;}
    }
}
