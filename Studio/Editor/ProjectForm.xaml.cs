using Cosmic.Tools;
using Microsoft.Win32;
using System.Globalization;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

namespace Cosmic.Studio;

internal partial class ProjectForm : UserControl,IDisposable
{
    private readonly ProjectJob work=new();
    private CancellationTokenSource? active;
    private Window? dialog;
    private bool disposed;
    internal bool Busy=>active!=null;
    internal GameWorkspace? Created { get; private set; }
    private bool Character=>Templates.SelectedItem==CharacterChoice;
    private bool Importing=>Character || Templates.SelectedItem==ImportChoice;

    internal ProjectForm()
    {
        InitializeComponent();
        int index=0;
        foreach (var template in GameStarter.All)
        {
            string? issue=template.Unavailable();
            Templates.Items.Insert(index++,new ComboBoxItem
            {
                Tag=template, Content=template.Name+"   ·   "+template.Description,
                IsEnabled=issue==null, ToolTip=issue
            });
        }
        Templates.SelectedIndex=0;
        ParentFolder.Text=Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments);
        Templates.SelectionChanged+=(_,_)=>Refresh();
        SourceFile.TextChanged+=(_,_)=>ModelName.Text=Path.GetFileName(SourceFile.Text.Trim());
        Dismiss.Click+=(_,_)=>CancelBuild();
        PreviewKeyDown+=(_,key)=>
        {
            if (Busy && key.Key==Key.Escape) { key.Handled=true; CancelBuild(); }
        };
        Refresh();
    }

    internal void Connect(Window window,Action<GameWorkspace> launch,CancellationToken shutdown)
    {
        dialog=window;
        Refresh();
        Browse.Click+=(_,_)=>
        {
            try
            {
                var pick=new OpenFolderDialog { Title="Choose the parent folder for a new project" };
                if (pick.ShowDialog(window)==true) ParentFolder.Text=pick.FolderName;
            }
            catch (Exception e) { Problem(e.Message); }
        };
        BrowseModel.Click+=(_,_)=>
        {
            try
            {
                if (ModelInput.Browse(window) is { } file)
                {
                    SourceFile.Text=file;
                    if (string.IsNullOrWhiteSpace(ProjectTitle.Text))
                        ProjectTitle.Text=Path.GetFileNameWithoutExtension(file);
                }
            }
            catch (Exception e) { Problem(e.Message); }
        };
        Submit.Click+=async (_,_)=>
        {
            if (await Apply(launch,shutdown) && !disposed && window.IsVisible) window.DialogResult=true;
        };
        window.Closing+=(_,e)=>
        {
            if (!Busy) return;
            e.Cancel=true;
            CancelBuild();
        };
    }

    private void Problem(string message)
    {
        Issue.Text=message;
        Issue.ToolTip=message.Length==0 ? null : message;
    }

    private void Refresh()
    {
        bool ready=Created!=null;
        Draft.Visibility=ready ? Visibility.Collapsed : Visibility.Visible;
        Results.Visibility=ready ? Visibility.Visible : Visibility.Collapsed;
        ImportPane.Visibility=Importing ? Visibility.Visible : Visibility.Collapsed;
        NodePanel.Visibility=ActorsPanel.Visibility=Character ? Visibility.Visible : Visibility.Collapsed;
        ChartPanel.Visibility=MeshLabel.Visibility=MeshNames.Visibility=Character ? Visibility.Collapsed : Visibility.Visible;
        ImportNote.Text=Character ? "Cosmic saves one skin and its clips. You can include rigid scenery. The project includes a C# playback script." :
            "Cosmic copies the model and required files into the new project.";
        Draft.IsEnabled=Submit.IsEnabled=!Busy;
        Activity.IsIndeterminate=Busy;
        Progress.Visibility=Busy ? Visibility.Visible : Visibility.Collapsed;
        Issue.Visibility=Busy ? Visibility.Collapsed : Visibility.Visible;
        Submit.Content=ready ? "Open project" : Importing ? "Import project" : "Create project";
        Dismiss.Content=ready ? "Close" : Busy ? "Cancel setup" : "Cancel";
        Dismiss.IsCancel=!Busy;
        Dismiss.IsEnabled=active?.IsCancellationRequested!=true;
        if (dialog==null) return;
        var area=SystemParameters.WorkArea;
        double height=Math.Min(ready ? 532 : Importing ? 794 : 488,area.Height*.96);
        double move=(dialog.Height-height)/2;
        if (dialog.IsVisible && dialog.Top>=area.Top && dialog.Top<area.Bottom && move!=0)
            dialog.Top=Math.Clamp(dialog.Top+move,area.Top,area.Bottom-height);
        dialog.Height=height;
    }

    private ModelImport ReadModel()
    {
        var selection=ModelInput.Read(SourceFile.Text,SceneIndex.Text,MeshNames.Text);
        if (!int.TryParse(TextureSize.Text.Trim(),NumberStyles.None,CultureInfo.InvariantCulture,out int pixels))
            throw new ArgumentException("Enter a texture size in pixels");
        if (!float.TryParse(Density.Text,NumberStyles.Float,CultureInfo.InvariantCulture,out float scale) &&
            !float.TryParse(Density.Text,NumberStyles.Float,CultureInfo.CurrentCulture,out scale))
            throw new ArgumentException("Enter the chart density as a number");
        return new ModelImport(selection.Source,pixels,scale,selection.Scene,Approximate.IsChecked==true,selection.Meshes);
    }

    private CharacterImport ReadCharacter()
    {
        var selection=ModelInput.Read(SourceFile.Text,SceneIndex.Text,"");
        if (!int.TryParse(TextureSize.Text.Trim(),NumberStyles.None,CultureInfo.InvariantCulture,out int pixels)
            || pixels is <4 or >4096)
            throw new ArgumentException("Choose a texture size from 4 to 4096 pixels");
        uint? node=null;
        if (!string.IsNullOrWhiteSpace(SkinNode.Text))
        {
            if (!uint.TryParse(SkinNode.Text.Trim(),NumberStyles.None,CultureInfo.InvariantCulture,out uint id))
                throw new ArgumentException("Choose a nonnegative skin node index or leave it blank");
            node=id;
        }
        var budget=GameAnimation.Default;
        if (!string.IsNullOrWhiteSpace(PoseSlots.Text))
        {
            if (!uint.TryParse(PoseSlots.Text.Trim(),NumberStyles.None,CultureInfo.InvariantCulture,out uint slots)
                || slots is 0 or >4096)
                throw new ArgumentException("Reserve 1 to 4096 pose slots or leave the field blank");
            budget=budget with { Slots=slots };
        }
        return new(selection.Source,pixels,selection.Scene,node,Approximate.IsChecked==true,budget,IncludeScenery.IsChecked==true);
    }

    private void Ready(GameWorkspace game,ModelProject? model,CharacterProject? actor=null)
    {
        Created=game;
        Heading.Text="Project created";
        Symbol.Text="\uE73E";
        Description.Text="Open in Studio to build the C# scripts.";
        ReadyTitle.Text=game.Name;
        ReadyFolder.Text=game.Root;
        Metrics.Visibility=NextStep.Visibility=model==null ? Visibility.Collapsed : Visibility.Visible;
        ReportHeading.Text="Files saved";
        Report.Text="The project is ready to open.";
        if (model!=null)
        {
            MeshCount.Text=model.Meshes.ToString("N0");
            MaterialCount.Text=model.Materials.ToString("N0");
            TexturePixels.Text=model.TextureSize+" px";
            string report=model.Summary;
            if (report.StartsWith("Sources ",StringComparison.Ordinal))
            {
                int end=report.IndexOf('\n');
                report=end<0 ? "" : report[(end+1)..].Trim();
            }
            ReportHeading.Text=report.Length==0 ? "Model imported" : "Review the import";
            Report.Text=report.Length==0 ? "The model and its dependencies are saved in Assets. The original files are unchanged." : report;
        }
        if (actor!=null)
        {
            Metrics.Visibility=NextStep.Visibility=Visibility.Visible;
            MeshHeading.Text="Joints";
            MaterialHeading.Text="Clips";
            TextureHeading.Text="Pose slots";
            MeshCount.Text=actor.Character.Joints.ToString("N0");
            MaterialCount.Text=actor.Character.Clips.Count.ToString("N0");
            TexturePixels.Text=game.Animation!.Slots==0 ? "Auto" : game.Animation.Slots.ToString("N0");
            string message=string.Join("\n",actor.Summary.Split('\n',StringSplitOptions.RemoveEmptyEntries |
                StringSplitOptions.TrimEntries).Where(line=>!line.StartsWith("Sources ms=",StringComparison.Ordinal)
                && !line.StartsWith("Pack ms=",StringComparison.Ordinal) &&
                !line.StartsWith("Character node=",StringComparison.Ordinal)).Distinct());
            ReportHeading.Text=message.Length==0 ? "Character imported" : "Review the import";
            string detail=actor.SceneryObjects==0 ? "The model and motion files are saved in Assets." :
                $"Added {actor.SceneryObjects:N0} scenery objects, including parent transforms.";
            Report.Text=detail+" Select Performer to browse the clips."+(message.Length==0 ? "" : "\n"+message);
            NextStep.Text=actor.Character.Clips.Count switch
            {
                0=>"This file has a skeleton without clips. Play will show the rest pose.",
                1=>"Press F5 to play, P to pause the clip and R to restart it.",
                _=>"Press F5 to play. Space and Q change clips, P pauses the clip and R restarts it."
            };
        }
        Scroll.ScrollToTop();
    }

    internal async Task<bool> Apply(Action<GameWorkspace> launch,CancellationToken shutdown)
    {
        if (Busy || disposed || shutdown.IsCancellationRequested) return false;
        Problem("");
        try
        {
            if (Created==null)
            {
                string name=ProjectTitle.Text.Trim(),parent=ParentFolder.Text;
                if (name.Length>80) throw new ArgumentException("Use at most 80 characters for the project name");
                if (name.Length==0 || name.IndexOfAny(Path.GetInvalidFileNameChars())>=0 ||
                    name.EndsWith('.') || !Path.IsPathFullyQualified(parent))
                    throw new ArgumentException("Enter a valid folder name and choose its parent folder");
                string path=Path.Combine(parent,name);
                var actor=Character ? ReadCharacter() : null;
                var model=Templates.SelectedItem==ImportChoice ? ReadModel() : null;
                var template=(Templates.SelectedItem as ComboBoxItem)?.Tag as GameStarter;
                if (actor==null && model==null && template==null)
                    throw new InvalidOperationException("Choose a starting scene");
                using var lifetime=new CancellationTokenSource();
                active=lifetime;
                try
                {
                    Status.Text=actor!=null ? "Importing the character and checking its clips…" :
                        model!=null ? "Importing the model and its dependencies…" : "Creating the project…";
                    Refresh();
                    if (actor!=null)
                    {
                        var result=await work.Start(token=>GameWorkspace.FromCharacter(path,name,actor,token),
                            lifetime.Token,shutdown);
                        if (!disposed && !shutdown.IsCancellationRequested) Ready(result.Workspace,null,result);
                        return false;
                    }
                    if (model!=null)
                    {
                        var result=await work.Start(token=>GameWorkspace.FromModel(path,name,model,token),
                            lifetime.Token,shutdown);
                        if (!disposed && !shutdown.IsCancellationRequested) Ready(result.Workspace,result);
                        return false;
                    }
                    var game=await work.Start(token=>template!.Create(path,name,token),
                        lifetime.Token,shutdown);
                    if (disposed || shutdown.IsCancellationRequested) return false;
                    Ready(game,null);
                }
                finally
                {
                    active=null;
                    if (!disposed) Refresh();
                }
            }
            if (Created==null || shutdown.IsCancellationRequested || disposed) return false;
            launch(Created);
            return true;
        }
        catch (OperationCanceledException) when (Created==null)
        {
            if (!disposed) Problem("Canceled. The project was not created.");
        }
        catch (Exception error)
        {
            if (!disposed) Problem((Created==null ? "" : "Saved the project. Could not launch it. ")+error.Message);
        }
        return false;
    }

    internal void CancelBuild()
    {
        if (active==null || disposed) return;
        Status.Text="Canceling setup…";
        Dismiss.IsEnabled=false;
        active.Cancel();
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed=true;
        active?.Cancel();
        work.Finish();
    }
}
