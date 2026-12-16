using Cosmic.Tools;
using System.IO;
using System.Numerics;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Media;

namespace Cosmic.Studio;

// Imported hierarchies are also immutable, placeable assemblies. Keep
// selection by ID. Display names alone need not be unique for models.
internal partial class PrefabForm
{
    private sealed record ModelRow(uint Index,ModelAsset Asset)
    {
        public override string ToString()=>$"{Index+1}    {Asset.Name}";
    }
    private sealed record ShelfData(LibraryInfo Settings,ModelRow[] Rows);
    private ModelRow[] items=[];
    private ModelRow? current;
    private readonly Guid? initialModel;
    private string? catalog;
    private ModelReviewSession? pendingModel;
    internal bool Models { get; }
    internal ModelAsset? Model=>current?.Asset;
    internal ModelReview? Proposal { get; private set; }
    internal bool ReviewingModel=>pendingModel!=null && !stale;

    private void WireModels()
    {
        ShelfTitle.Text="Models";
        FilterHint.Text="Find models";
        AutomationProperties.SetName(Filter,"Find models");
        AutomationProperties.SetName(Library,"Project models");
        AutomationProperties.SetName(Details,"Model status");
        NewAction.Text="Import model…";
        NewPrefab.ToolTip="Review a glTF or GLB model for this library";
        UpdatePrefab.Visibility=Visibility.Collapsed;
        BrowseModel.Click+=(_,_)=>
        {
            try
            {
                if (ModelInput.Browse(dialog) is { } file) ImportFile.Text=file;
            }
            catch (Exception error) { Message(error.Message,true); }
        };
        ImportFile.TextChanged+=(_,_)=>
        {
            string previous=Path.GetFileNameWithoutExtension(FileLabel.Text);
            FileLabel.Text=Path.GetFileName(ImportFile.Text.Trim());
            ImportFile.ToolTip=ImportFile.Text;
            if (string.IsNullOrWhiteSpace(ImportName.Text) || ImportName.Text==previous)
                ImportName.Text=Path.GetFileNameWithoutExtension(FileLabel.Text);
            Buttons();
        };
        foreach (var box in new[]{ImportName,ImportMeshes,ImportScene,ImportFile})
            box.TextChanged+=(_,_)=>
            {
                if (!Busy && validation && !stale) DescribeState();
                Buttons();
            };
    }

    private static string Settings(uint size,float density,bool approximate)
    {
        string charts=density==0 ? "Charts off" : $"{density.ToString("R",inv)} texels/m";
        return $"{size:N0} px textures    ·    {charts}    ·    "+(approximate ? "Allow approximations" : "Strict import");
    }

    private static string SceneIndex(uint? index)=>index.HasValue ? $"Scene {index}" : "Default scene";
    private static string MeshCount(uint n)=>n==1 ? "1 mesh" : $"{n:N0} meshes";

    private void FilterModels(string query)
    {
        var visible=query.Length==0 ? items : items.Where(m=>
            m.Asset.Name.Contains(query,StringComparison.OrdinalIgnoreCase)).ToArray();
        switching=true;
        try
        {
            Library.ItemsSource=visible;
            Library.SelectedItem=current;
            if (Library.SelectedItem is ModelRow row) Library.ScrollIntoView(row);
        }
        finally { switching=false; }
        NoMatch.Text=items.Length==0 ? "No models yet" : visible.Length==0 ? "No matches" : "";
        FilterHint.Visibility=Filter.Text.Length==0 ? Visibility.Visible : Visibility.Collapsed;
        Total.Text=items.Length.ToString("N0");
    }

    private void ShowModel(ModelRow? next,bool keep=false)
    {
        current=next;
        FilterList();
        if (next!=null)
        {
            var model=next.Asset;
            AssetName.Text=model.Name;
            AssetName.ToolTip=$"{model.Name}\n{model.Id:D}";
            AssetInfo.Text=$"{Plural(model.Objects,"object")}    ·    {MeshCount(model.Meshes)}    ·    "+
                $"{Plural(model.Materials,"material")}    ·    {SceneIndex(model.Scene)}";
            Show(Mode.Place);
            Configure(new(model.Name,model.Objects,false,Matrix4x4.Identity,[]),keep);
        }
        else
        {
            layout=null;
            Intro.Text="Import a model to place its hierarchy in this project. To reuse objects already in the scene, capture a prefab with Ctrl+P.";
            Show(Mode.Welcome);
        }
        DescribeState();
    }

    private static ShelfData ListModels(SceneTools tools,GameWorkspace game,string revision,CancellationToken cancel)
    {
        var page=tools.Models(game,revision);
        var library=page.Library;
        var rows=new ModelRow[library.Models];
        for (;;)
        {
            cancel.ThrowIfCancellationRequested();
            for (int i=0;i<page.Items.Length;++i)
            {
                uint index=page.Offset+(uint)i;
                rows[index]=new(index,page.Items[i]);
            }
            if (page.Next==0) break;
            page=tools.Models(game,revision,page.Next);
        }
        return new(library,rows);
    }

    private async Task ReadModels(Guid? preferred,bool draft,CancellationToken cancel)
    {
        string revision=scene.Revision;
        Message("Reading the model library…");
        var data=await shell.PrefabWork(this,(game,tools,ct)=>Task.FromResult(ListModels(tools,game,revision,ct)),cancel);
        if (disposed) return;
        var settings=data.Settings;
        bool unchanged=catalog==settings.Digest;
        catalog=settings.Digest;
        ModelSettings.Text=Settings(settings.TextureSize,settings.ChartDensity,settings.Approximate);
        items=data.Rows;
        stale=false;
        if (shell.PrefabSelection(this).Revision!=revision) InvalidateScene();
        var next=items.FirstOrDefault(m=>m.Asset.Id==preferred) ?? items.FirstOrDefault();
        ShowModel(next,unchanged && next!=null && next==current);
        if (draft && !stale) EditImport();
    }

    internal void AddModel()
    {
        if (!Models || Busy || stale || Picking || pendingModel!=null) return;
        EditImport();
    }

    private void EditImport()
    {
        Show(Mode.Add);
        ModelPage.ScrollToTop();
        DescribeState();
        ImportFile.Focus();
        ImportFile.SelectAll();
    }

    private void DescribeReview(ModelReview model)
    {
        Proposal=model;
        ReviewSource.Text=$"{model.File}    ·    {SceneIndex(model.Scene)}    ·    {Plural(model.Files,"source file")}";
        ReviewSource.ToolTip=ImportFile.Text;
        ReviewName.Text=model.Name;
        ReviewName.ToolTip=$"{model.Id:D}\n{model.Digest}";
        CountNodes.Text=model.Objects.ToString("N0");
        CountMeshes.Text=model.Meshes.ToString("N0");
        CountMaterials.Text=model.Materials.ToString("N0");
        ReviewDetails.Text=$"{Plural(model.Instances,"mesh instance")} including repeats. One group at the origin.\n"+
            Settings(model.TextureSize,model.Density,model.Approximate);
        bool issues=model.Warnings.Count!=0;
        WarningHeading.Text=issues ? Plural(model.Warnings.Count,"import warning") : "No import warnings";
        WarningHeading.Foreground=issues ? warning : (Brush)FindResource("Mint");
        ImportWarnings.ItemsSource=model.Warnings;
        ImportWarnings.Visibility=issues ? Visibility.Visible : Visibility.Collapsed;
        Show(Mode.Confirm);
        ConfirmPage.ScrollToTop();
        DescribeState();
    }

    private async Task PrepareModel(CancellationToken cancel)
    {
        var source=ModelInput.Read(ImportFile.Text,ImportScene.Text,ImportMeshes.Text);
        string name=ImportName.Text;
        string revision=scene.Revision;
        Message("Checking source files and preparing the model…");
        var candidate=new ModelReviewSession(shell,this,revision,name,source,cancel);
        try
        {
            var review=await candidate.Ready();
            if (disposed) return;
            cancel.ThrowIfCancellationRequested();
            if (stale || shell.PrefabSelection(this).Revision!=revision)
                throw new InvalidOperationException("The scene changed during review");
            DescribeReview(review);
            pendingModel=candidate;
        }
        finally
        {
            if (pendingModel!=candidate) await candidate.Discard();
        }
    }

    private ModelReviewSession? TakeModel()
    {
        var value=pendingModel;
        pendingModel=null;
        Proposal=null;
        ImportWarnings.ItemsSource=null;
        return value;
    }

    private async Task ReleaseModel()
    {
        if (TakeModel() is not { } value) return;
        Message("Releasing staged files…");
        await value.Discard();
    }

    internal Task DiscardModel()=>Run(false,async _=>
    {
        await ReleaseModel();
        if (disposed) return;
        Show(Mode.Add);
        DescribeState();
    });

    private async Task CloseAfterRelease(Window window)
    {
        await DiscardModel();
        if (!disposed && !Busy) await window.Dispatcher.InvokeAsync(()=>
        {
            if (!disposed && !Busy && window.IsVisible) window.Close();
        });
    }

    private async Task PublishModel(CancellationToken cancel)
    {
        string digest=Proposal!.Digest;
        var request=TakeModel()!;
        Message("Verifying files and adding the model…");
        ModelPublished result;
        try { result=await request.Accept(digest,cancel); }
        catch
        {
            if (!disposed) Show(Mode.Add);
            throw;
        }
        if (disposed) return;
        string notice=result.Warning ?? $"Added “{result.Model.Name}”. Backup saved as {result.Backup}.";
        // Once the recipe is installed, a refresh failure or cancellation
        // must never look like a failed import. Never offer to submit twice.
        stale=true;
        ShowModel(null);
        ImportFile.Clear();
        ImportName.Clear();
        ImportMeshes.Clear();
        ImportScene.Clear();
        Filter.Clear();
        shell.PrefabMessage(this,notice,result.Warning!=null);
        try
        {
            if (result.Warning==null)
            {
                SetScene(shell.PrefabSelection(this));
                await ReadModels(result.Model.Id,false,CancellationToken.None);
            }
        }
        catch (Exception error) { notice+=" "+error.Message; stale=true; }
        if (!disposed) Message(notice+(stale ? " Refresh before continuing." : ""),stale);
    }

    private async Task PlaceModel(CancellationToken cancel)
    {
        var row=current!;
        string revision=scene.Revision;
        var places=Placements(layout!);
        Message("Reading the model and placing copies…");
        var edit=await shell.PrefabWork(this,(game,tools,ct)=>
            tools.PlaceModel(game,revision,row.Index,row.Asset.Id,places,ct),cancel);
        if (!disposed) ReportPlacement(edit,row.Asset.Name,places.Length,row.Asset.Objects);
    }
}
