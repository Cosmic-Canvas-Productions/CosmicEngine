using System.Numerics;
using Avalonia.Platform.Storage;
using Avalonia.VisualTree;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class ProjectPane
{
    internal static string[] MeshNames(string? text)=>
        (text ?? "").ReplaceLineEndings("\n").Split('\n',StringSplitOptions.RemoveEmptyEntries);

    internal static string ReviewText(ModelReview review)
    {
        static string Size(ulong bytes)=>bytes>=1UL<<20 ? $"{bytes/1048576d:N2} MiB" : $"{bytes:N0} B";
        var storage=review.Budget;
        string policy=review.Approximate ? "The library allows approximations." : "Strict import.";
        string warning=review.Warnings.Count==0 ? "No approximations reported." :
            (review.Warnings.Count==1 ? "1 import warning" : $"{review.Warnings.Count} import warnings")+
            "\n"+string.Join("\n",review.Warnings);
        return $"{review.Name}     ·     {review.File}\n{policy}\n\n{warning}\n\n"+
            $"{review.Files} source files    ·    {review.Objects} objects    ·    "+
            $"{review.Meshes} meshes    ·    {review.Instances} mesh instances    ·    {review.Materials} materials\n"+
            $"{review.Lights} local lights per placement\n"+
            (review.ImageLight!=0 ? "Includes an environment light. Find it under Lighting → Sun & sky.\n" : "")+
            $"Working layers {review.TextureSize} px   ·   Native textures keep their source dimensions\n"+
            $"Chart density {review.Density}   ·   {review.Milliseconds:N0} ms\n\n"+
            $"Library payload    {Size(storage.PreviousPayloadBytes)} → {Size(storage.PayloadBytes)} after sharing\n"+
            $"{Size(storage.CookedBytes)} before sharing    ·    {storage.GeometryStreams:N0} geometry streams    ·    "+
            $"{storage.PixelStreams:N0} texture layers\n"+
            $"Cooked resources    {Size(storage.ResourceBytes)} of {Size(storage.ResourceCapacity)}\n"+
            $"Lighting charts    {Size(storage.ChartBytes)} of {Size(storage.ChartCapacity)}\n\n"+
            "The library will keep a recipe backup. "+
            "Place the model separately when ready.";
    }
    private async Task<string[]> PickModels(bool workers,bool multiple,
        Func<FilePickerOpenOptions,Task<IReadOnlyList<IStorageFile>>> pick)
    {
        string[] native=["*.gltf","*.glb","*.fbx","*.obj"];
        List<FilePickerFileType> filters=[new FilePickerFileType("glTF 2.0, FBX or OBJ"){Patterns=native}];
        if (workers && host.Packages.ModelWorkers.Count!=0)
        {
            foreach (var worker in host.Packages.ModelWorkers)
                filters.Add(new(worker.Title){Patterns=worker.Decoder.Extensions.Select(ext=>"*"+ext).ToArray()});
            filters.Insert(0,new("All supported models"){Patterns=filters.SelectMany(x=>x.Patterns!).Distinct().ToArray()});
        }
        var items=await pick(new(){Title=multiple ? "Choose models" : "Choose a model",AllowMultiple=multiple,
            FileTypeFilter=filters});
        return items.Select(item=>item.TryGetLocalPath() ?? throw new IOException("Choose a local model."))
            .Distinct(Metadata.Paths).ToArray();
    }
    private async Task<string?> PickModel(bool workers=false)=>
        (await PickModels(workers,false,Owner.StorageProvider.OpenFilePickerAsync)).FirstOrDefault();
    internal Task Import()=>ImportFromPicker(Owner.StorageProvider.OpenFilePickerAsync);
    internal async Task ImportFromPicker(Func<FilePickerOpenOptions,Task<IReadOnlyList<IStorageFile>>> pick)
    {
        var files=await PickModels(true,true,pick);
        if (files.Length!=0) await ImportFiles(files);
    }

    internal async Task ImportWithOptions()
    {
        if (await PickModel(true) is { } path) await Import(path);
    }

    internal bool Importing {get;private set;}
    internal bool Reviewing {get;private set;}
    internal async Task Import(string path)
    {
        var owner=Owner;
        var extension=Path.GetExtension(path).ToLowerInvariant();
        var decoder=new DecoderForm(host.Packages.ModelWorkers,extension,ModelSource.Supports(path));
        var dialog=new Window {Title="Import model",Width=490,SizeToContent=SizeToContent.Height,Background=PanelBg,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,ShowInTaskbar=false,CanResize=false};
        var name=Entry(ModelName(path),"Name");
        var scene=Entry(hint:"Default");
        var selection=Entry(hint:"All meshes in the selected scene");
        selection.AcceptsReturn=true;
        selection.Height=76;
        var error=Label("",12,ErrorBrush);
        var file=Label(path,12,Muted).Hint(path);
        var library=s.Project.Library;
        var options=Label($"{library.TextureSize} px    ·    {library.ChartDensity} texels/m    ·    Strict import",12,Muted);
        (string Name,uint? Index,string[] Meshes,ModelRequest? Decoder)? accepted=null;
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
                accepted=(title,index,MeshNames(selection.Text),decoder.Read());
                dialog.Close();
            }
            catch (Exception e) {error.Text=e.Message;}
        }
        var buttons=Row(ActionButton("Cancel",dialog.Close),ActionButton("Review import",Confirm));
        buttons.HorizontalAlignment=HorizontalAlignment.Right;
        var body=Column(Label(extension switch {".fbx"=>"FBX · convert to editable glTF",".obj"=>"OBJ · convert to editable glTF",
            ".glb" or ".gltf"=>"glTF 2.0",
            _=>extension+" · convert to embedded GLB"},15,Fore,true),file,decoder.Root,Across("106,*",Label("Group name"),name),
            Across("106,*",Label("Scene index"),scene),Across("106,*",Label("Mesh names"),selection),
            Label("One exact name per line. Leave empty for the scene with lights.",12,Dim),options,error,buttons);
        body.Spacing=10;
        dialog.Content=Surface(body,PanelBg,16);
        dialog.Opened+=(_,_)=>{name.Focus();name.SelectAll();};
        dialog.KeyDown+=(_,e)=>{if (e.Key==Key.Escape) dialog.Close();else if (e.Key==Key.Return && !selection.IsKeyboardFocusWithin) Confirm();};
        await dialog.ShowDialog(owner);
        if (accepted==null) return;
        Importing=true;
        try
        {
            var input=accepted.Value;
            using var decoded=input.Decoder is { } worker ?
                await Operations.Decode(worker.Worker,path,worker.Settings,s.Token) : null;
            var model=new ModelSelection(decoded?.Model ?? path,input.Index,input.Meshes);
            var published=await Operations.Import(model,input.Name,async r=>
            {
                Reviewing=true;
                string text=decoded==null ? ReviewText(r) : decoded.Summary+"\n\n"+ReviewText(r);
                try {return await Ask(owner,"Review imported resources",text,"Cancel","Import")==2;}
                finally {Reviewing=false;}
            },s.Token,decoded);
            if (published!=null) {Browse(Shelf.Models);Focus(checked((int)published.Model.Index));}
        }
        finally {Importing=false;}
    }

    internal Task Check()=>Check(false);
    internal Task Verify()=>Check(true);
    private async Task Check(bool verify)
    {
        var next=await Operations.Check(s.Token,verify);
        issues.Clear();
        foreach (var issue in next) issues[issue.Index]=issue.Problem;
        ReloadIndex();
        if (next.Length!=0)
        {
            host.Dock.Show("project");
            Browse(Shelf.Missing);
            s.Report($"{next.Length} source files need attention. Open a file to inspect its consumers.",true);
        }
        else s.Report(verify ? "All source digests match the accepted library." :
            "All expected files are present at their accepted sizes. Use Verify source content to compare digests.");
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
        if (item.Shelf==Shelf.Sounds)
            Add("Manage game audio…",()=>_=s.TryAsync(ImportAudio),s.Game!=null && s.Ready && !s.State.Playing,true);
        else if (item.Asset!=null || item.Model!=null)
        {
            Add(item.Shelf switch {Shelf.Materials=>"Assign to first slot",Shelf.Scripts=>"Attach to selected object",
                _=>"Place at origin"},()=>_=s.TryAsync(()=>Activate(item)),s.Ready && !s.State.Playing,true);
            if (item.Shelf is Shelf.Meshes or Shelf.Models)
                Add("Place at coordinates…",()=>_=s.TryAsync(()=>Place(item)),s.Ready && !s.State.Playing,true);
        }
        if (item.Source is {Index:>0} src && !GraphLibrary.PublishedSource(src.Path) &&
            Path.GetExtension(src.Path).ToLowerInvariant() is ".gltf" or ".glb")
        {
            menu.Items.Add(new Separator());
            Add("Move source…",()=>_=s.TryAsync(()=>Move(item,false)),Operations.Editable && item.Issue==null);
            if (ModelSourceLink.Available(s,src))
                Add("Reimport original",()=>_=s.TryAsync(()=>ReimportOriginal(item)),CanImport);
            if (ModelSourceLink.Decoded(s,src))
            {
                Add("Reimport with decoder…",()=>_=s.TryAsync(()=>ReimportDecoded(item,false)),Operations.Editable);
                Add("Replace decoder input…",()=>_=s.TryAsync(()=>ReimportDecoded(item,true)),Operations.Editable);
            }
            Add("Relink or replace…",()=>_=s.TryAsync(()=>Move(item,true)),Operations.Editable);
            Add("Migrate model in a copy…",()=>_=s.TryAsync(async ()=>
            {
                CurrentItem(item);
                if (await PickModel() is not {} path) return;
                CurrentItem(item);
                await AssetCopyDialog.Run(s,Owner,new(1,Model:new(src.Path,path)));
            }),Operations.Editable);
        }
        if (s.Project.HasLibrary)
            Add(s.State.Playing ? "Preview artwork until Stop" : "Reimport library",()=>_=s.TryAsync(()=>Operations.Reload(s.Token)),s.Ready);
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
            var scene=host.Dock.Panels.Select(p=>p.Owner).OfType<WorldView>()
                .Where(v=>!v.Game && v.Area.IsAttachedToVisualTree() && v.Area.IsEffectivelyVisible)
                .MaxBy(v=>v.LastPresented) ?? host.Scene;
            var viewpoint=scene.ViewpointVersion;
            var id=await s.AddModel(item.Index!.Value,model.Id,Matrix4x4.Identity,s.Tools.Status().Revision);
            s.Select(id);
            // Activation places a new root, outside every branch in an
            // existing isolation set. Keep the visible subject in view.
            if (scene.Isolated)
                s.Report($"Placed {item.Name} outside the isolated selection. Leave isolation to see it.");
            else if (viewpoint==scene.ViewpointVersion) scene.FrameSelected();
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
