using System.Numerics;
using Avalonia.Platform.Storage;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class ProjectPane
{
    internal static string ReviewText(ModelReview review)
    {
        string warning=review.Warnings.Count==0 ? "No approximations reported." :
            string.Join("\n",review.Warnings.Take(80))+(review.Warnings.Count>80 ? $"\n… {review.Warnings.Count-80} more" : "");
        return $"{review.Name}     ·     {review.File}\n\n{review.Files} source files    ·    {review.Objects} objects    ·    "+
            $"{review.Meshes} meshes    ·    {review.Materials} materials\nTexture size {review.TextureSize} px   ·   "+
            $"Chart density {review.Density}   ·   {review.Milliseconds:N0} ms\n\n{warning}\n\nThe library will keep a recipe backup. "+
            "Place the model separately when ready.";
    }
    private async Task<string?> PickModel()
    {
        var items=await Owner.StorageProvider.OpenFilePickerAsync(new(){Title="Choose a glTF model",AllowMultiple=false,
            FileTypeFilter=[new FilePickerFileType("glTF 2.0"){Patterns=["*.gltf","*.glb"]}]});
        return items.FirstOrDefault()?.TryGetLocalPath();
    }
    internal async Task Import()
    {
        if (await PickModel() is { } path) await Import(path);
    }

    internal bool Importing {get;private set;}
    internal bool Reviewing {get;private set;}
    internal async Task Import(string path)
    {
        var owner=Owner;
        var dialog=new Window {Title="Import model",Width=490,SizeToContent=SizeToContent.Height,Background=PanelBg,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,ShowInTaskbar=false,CanResize=false};
        var name=Entry(Path.GetFileNameWithoutExtension(path),"Name");
        var scene=Entry(hint:"Default");
        var selection=Entry(hint:"All meshes in the selected scene");
        var error=Label("",12,ErrorBrush);
        var file=Label(path,12,Muted).Hint(path);
        var library=s.Project.Library;
        var options=Label($"{library.TextureSize} px    ·    {library.ChartDensity} texels/m    ·    "+
            (library.Approximate ? "Report approximations" : "Strict import"),12,Muted);
        (string Name,ModelSelection Model)? accepted=null;
        void Confirm()
        {
            try
            {
                string title=name.Text?.Trim() ?? "";
                if (title.Length==0) throw new InvalidDataException("Choose a model name.");
                uint? index=null;
                if (!string.IsNullOrWhiteSpace(scene.Text))
                {
                    if (!uint.TryParse(scene.Text,out var n)) throw new InvalidDataException("Enter a nonnegative scene number.");
                    index=n;
                }
                var meshes=selection.Text?.Split(',',StringSplitOptions.TrimEntries|StringSplitOptions.RemoveEmptyEntries);
                accepted=(title,new(path,index,meshes));
                dialog.Close();
            }
            catch (Exception e) {error.Text=e.Message;}
        }
        var buttons=Row(ActionButton("Cancel",dialog.Close),ActionButton("Review import",Confirm));
        buttons.HorizontalAlignment=HorizontalAlignment.Right;
        var body=Column(Label("glTF 2.0",15,Fore,true),file,Across("106,*",Label("Group name"),name),
            Across("106,*",Label("Scene index"),scene),Across("106,*",Label("Mesh names"),selection),
            Label("Separate exact mesh names with commas.",12,Dim),options,error,buttons);
        body.Spacing=10;
        dialog.Content=Surface(body,PanelBg,16);
        dialog.Opened+=(_,_)=>{name.Focus();name.SelectAll();};
        dialog.KeyDown+=(_,e)=>{if (e.Key==Key.Escape) dialog.Close();else if (e.Key==Key.Return) Confirm();};
        await dialog.ShowDialog(owner);
        if (accepted==null) return;
        Importing=true;
        try
        {
            var published=await Operations.Import(accepted.Value.Model,accepted.Value.Name,async r=>
            {
                Reviewing=true;
                try {return await Ask(owner,"Review imported resources",ReviewText(r),"Cancel","Import")==2;}
                finally {Reviewing=false;}
            },s.Token);
            if (published!=null) {Browse(Shelf.Models);Focus(checked((int)published.Model.Index));}
        }
        finally {Importing=false;}
    }

    internal async Task Check()
    {
        var next=await Operations.Check(s.Token);
        issues.Clear();
        foreach (var issue in next) issues[issue.Index]=issue.Problem;
        ReloadIndex();
        if (next.Length!=0)
        {
            host.Dock.Show("project");
            Browse(Shelf.Missing);
            s.Report($"{next.Length} source files need attention. Open a file to inspect its consumers.",true);
        }
        else s.Report("All expected files are present at their accepted sizes. Reimport to verify content.");
    }
    private void CurrentItem(BrowserItem item)
    {
        if (!all.Any(x=>ReferenceEquals(x,item))) throw new InvalidOperationException("The asset list changed. Select the item again.");
    }
    private async Task Move(BrowserItem item,bool link)
    {
        CurrentItem(item);
        var source=item.Source!;
        var file=link ? await PickModel() : null;
        if (link && file==null) return;
        string stem=Path.GetFileNameWithoutExtension(source.Path);
        var folder=await Prompt(Owner,link ? "Relink model" : "Move source with dependencies",
            "New folder below Assets","Models/"+stem,link ? "Review" : "Continue");
        if (folder==null) return;
        if (await Ask(Owner,"Review source change",
            $"{source.Path}\n→ {folder}/{Path.GetFileName(file ?? source.Path)}\n\n"+
            (link ? "The new source must resolve the existing mesh and material selections. The previous source stays in place." :
                "Unshared originals go into SourceHistory after the new library is active.")+
            "\nThe previous recipe stays in a separate backup. Scene Undo covers assignments and placement only.",
            "Cancel",link ? "Relink" : "Move")!=2) return;
        CurrentItem(item);
        var result=await Operations.Transfer(source.Index,folder,file,s.Token);
        if (result.Library.Warning!=null) s.Report(result.Library.Warning,true);
        else s.Report("Source updated · "+result.Destination);
        Browse(Shelf.All,folder);
    }
    private void Context(BrowserItem item,Control anchor)
    {
        var menu=new ContextMenu();
        string revision=s.Tools.Status().Revision;
        void Add(string title,Action run,bool available=true,bool checkScene=false)
        {
            var action=new MenuItem{Header=title,IsEnabled=available};
            action.Click+=(_,_)=>s.Try(()=>
            {
                CurrentItem(item);
                if (checkScene && s.Tools.Status().Revision!=revision) throw new InvalidOperationException("The selection or scene changed.");
                run();
            });
            menu.Items.Add(action);
        }
        Add("Preview and dependencies",()=>Details(item));
        Add(stars.Contains(item.Key) ? "Remove from favorites" : "Add to favorites",()=>Favorite(item));
        Add("Add to collection…",()=>_=s.TryAsync(()=>AddCollection(item)));
        if (group is {} collection) Add("Remove from "+collection,()=>Collect(collection,item,true));
        if (item.Shelf==Shelf.Files) Add("Open",()=>_=s.TryAsync(()=>OpenDocument(item)));
        if (item.Asset!=null || item.Model!=null)
        {
            Add(item.Shelf switch {Shelf.Materials=>"Assign to first slot",Shelf.Scripts=>"Attach to selected object",
                _=>"Place at origin"},()=>_=s.TryAsync(()=>Activate(item)),s.Ready && !s.State.Playing,true);
            if (item.Shelf is Shelf.Meshes or Shelf.Models)
                Add("Place at coordinates…",()=>_=s.TryAsync(()=>Place(item)),s.Ready && !s.State.Playing,true);
        }
        if (item.Source is {Index:>0} src && Path.GetExtension(src.Path).ToLowerInvariant() is ".gltf" or ".glb")
        {
            menu.Items.Add(new Separator());
            Add("Move source…",()=>_=s.TryAsync(()=>Move(item,false)),Operations.Editable && item.Issue==null);
            Add("Relink or replace…",()=>_=s.TryAsync(()=>Move(item,true)),Operations.Editable);
        }
        if (s.Project.HasLibrary)
            Add("Reimport library",()=>_=s.TryAsync(()=>Operations.Reload(s.Token)),!s.State.Playing);
        if (s.Game?.EditableLibrary==true) Add("Check for missing files",()=>_=s.TryAsync(Check));
        menu.Open(anchor);
    }

    internal async Task<ulong?> Place(BrowserItem item)
    {
        CurrentItem(item);
        string expected=s.Tools.Status().Revision;
        var copies=await new PlaceAssetWindow(item).ShowDialog<PrefabPlacement[]?>(Owner);
        if (copies==null) return null;
        CurrentItem(item);
        if (s.State.Playing || !s.Ready || expected!=s.Tools.Status().Revision)
            throw new InvalidOperationException("The scene changed during placement. Review it before placing again.");
        var first=item.Model is { } model ?
            await s.PlaceModels(item.Index!.Value,model.Id,copies,expected) :
            s.PlaceMeshes(item.Asset!,copies,expected);
        s.Select(first);
        s.Report(copies.Length==1 ? $"Placed {copies[0].Name}" : $"Placed {copies.Length} copies of {item.Name}");
        return first;
    }

    internal async Task Activate(BrowserItem item)
    {
        CurrentItem(item);
        if (item.Asset!=null) Use(item.Asset);
        else if (item.Model is { } model)
        {
            var id=await s.AddModel(item.Index!.Value,model.Id,Matrix4x4.Identity,s.Tools.Status().Revision);
            s.Select(id);
            host.Scene.FrameSelected();
        }
        else if (item.Shelf==Shelf.Files) await OpenDocument(item);
        else Details(item);
    }
    internal void Details()=>Details(Current ?? throw new InvalidOperationException("Select an asset first."));
    internal AssetWindow Details(BrowserItem item)
    {
        CurrentItem(item);
        var window=new AssetWindow(s,this,item,all);
        window.Show(Owner);
        return window;
    }
}
