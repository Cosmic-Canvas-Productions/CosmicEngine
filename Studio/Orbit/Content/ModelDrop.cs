using System.Numerics;
using System.Text;
using Avalonia.Platform.Storage;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class ProjectPane
{
    internal bool CanImport=>!Importing && Operations.Editable;

    // Storage items belong to the native drag operation. Capture only
    // local paths before yielding and leave sidecar selection to the importer.
    internal string[] DroppedModels(DragEventArgs e)
    {
        if (!CanImport || e.DataTransfer.TryGetFiles() is not {Length:>0} files) return [];
        return files.OfType<IStorageFile>().Select(file=>file.TryGetLocalPath()).OfType<string>()
            .Where(file=>ModelSource.Supports(file) || host.Packages.ModelWorkers.Any(worker=>
                worker.Decoder.Extensions.Contains(Path.GetExtension(file),StringComparer.OrdinalIgnoreCase)))
            .Distinct(OperatingSystem.IsWindows() ? StringComparer.OrdinalIgnoreCase : StringComparer.Ordinal).ToArray();
    }

    private void ModelDropTarget()
    {
        DragDrop.SetAllowDrop(Root,true);
        void Handle(DragEventArgs e,bool drop)
        {
            var paths=DroppedModels(e);
            e.DragEffects=paths.Length>0 ? DragDropEffects.Copy : DragDropEffects.None;
            e.Handled=true;
            if (drop && paths.Length>0) _=s.TryAsync(()=>ImportFiles(paths));
        }
        DragDrop.AddDragOverHandler(Root,(_,e)=>s.Try(()=>Handle(e,false)));
        DragDrop.AddDropHandler(Root,(_,e)=>s.Try(()=>Handle(e,true)));
    }

    private static string ModelName(string path)
    {
        var label=Path.GetFileNameWithoutExtension(path).Trim().Normalize();
        if (label.Length==0) return "Model";
        if (Encoding.UTF8.GetByteCount(label)<=Prefab.MaxNameBytes) return label;
        var name=new StringBuilder();
        int bytes=0;
        foreach (var rune in label.EnumerateRunes())
        {
            if ((bytes+=rune.Utf8SequenceLength)>Prefab.MaxNameBytes) break;
            name.Append(rune);
        }
        return name.ToString().TrimEnd();
    }

    private async Task<DecodedImport?> DecodeDefault(string path)
    {
        if (ModelSource.Supports(path)) return null;
        var extension=Path.GetExtension(path).ToLowerInvariant();
        var worker=host.Packages.ModelWorkers.FirstOrDefault(x=>x.Decoder.Extensions.Contains(extension,StringComparer.Ordinal))
            ?? throw new InvalidOperationException("No approved importer for "+extension+". Check its Worker grant in Packages.");
        var defaults=worker.Decoder.Options.ToDictionary(x=>x.Id,x=>x.Default);
        return await Operations.Decode(worker,path,defaults,s.Token);
    }

    internal async Task ImportFiles(string[] paths,Vector3? placement=null)
    {
        if (!CanImport) throw new InvalidOperationException("Open a trusted editable project and finish the active edit before importing.");
        Importing=true;
        ModelReview? last=null;
        int imported=0,placed=0;
        int failed=0;
        try
        {
            string revision=s.Tools.Status().Revision;
            foreach (var path in paths)
            {
                s.Token.ThrowIfCancellationRequested();
                if (!Operations.Editable || s.Tools.Status().Revision!=revision)
                    throw new InvalidOperationException("The project changed. Remaining models were left untouched.");
                try
                {
                    using var decoded=await DecodeDefault(path);
                    if (s.Tools.Status().Revision!=revision)
                        throw new InvalidOperationException("The project changed during conversion.");
                    var result=await Operations.Import(new(decoded?.Model ?? path),ModelName(path),null,s.Token,decoded);
                    if (result==null) throw new OperationCanceledException(s.Token);
                    last=result.Model;
                    ++imported;
                    revision=result.State.Revision;
                    if (last.Warnings.Count!=0 || decoded?.Recipe.Warning==true)
                    {
                        var details=string.Join(Environment.NewLine,last.Warnings);
                        if (decoded?.Recipe.Warning==true) details=decoded.Summary+Environment.NewLine+details;
                        s.Activity.Record("Studio","Import details · "+last.Name,details,target:path);
                    }
                    if (placement is { } local)
                    {
                        var id=await s.DropModel(last.Index,last.Id,local,revision);
                        s.Select(id);
                        revision=s.Tools.Status().Revision;
                        ++placed;
                    }
                }
                catch (Exception ex) when (ex is not (OperationCanceledException or OutOfMemoryException))
                {
                    s.Error(ex);
                    ++failed;
                }
            }
            if (last!=null && placement==null)
            {
                Browse(Shelf.Models);
                Focus(Array.FindIndex(matches,item=>item.Model?.Id==last.Id));
            }
            if (failed>0 && paths.Length>1)
                s.Report($"{failed} of {paths.Length} files need attention. See Activity for details.",true);
            else if (failed==0 && imported>0)
                s.Report(placement==null ? imported==1 ? $"Imported {last!.Name}." : $"Imported {imported} models." :
                    placed==1 ? $"Imported and placed {last!.Name}. Undo removes the placement." :
                    $"Imported and placed {placed} models. Undo removes one placement at a time.");
        }
        finally {Importing=false;}
    }
}
