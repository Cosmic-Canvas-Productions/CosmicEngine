using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Protocol;
using System.Globalization;
using System.Text.Json;

namespace Cosmic.Studio;

internal sealed partial class AgentLink
{
    private sealed class Request(long id,string tool,AgentAccess grant,CancellationTokenSource stop)
    {
        internal readonly long Id=id;
        internal readonly string Tool=tool;
        internal readonly AgentAccess Grant=grant;
        internal readonly CancellationTokenSource Stop=stop;
        internal volatile bool Done;
        internal long Record;
        internal string Target="";
        internal readonly Dictionary<ulong,ulong> Objects=[];
        internal readonly Dictionary<ulong,string> Before=[];
        internal readonly List<string> Changes=[];
        internal Snapshot? Initial,Final;
        internal (SceneLighting Settings,bool Saved)? Lighting;
        internal (ulong Content,ulong LastId) Stamp;
        internal int Omitted;
        internal bool Applied,Undoable;
        internal volatile bool Published,Committing;
        internal void Cancel()
        {
            if (Done || Published || Committing) return;
            try {Stop.Cancel();}
            catch (ObjectDisposedException) {}
        }
        internal AgentReceipt? Receipt()
        {
            if (Initial==null && Changes.Count==0) return null;
            return new(Initial?.Revision ?? "",Final?.Revision ?? "",Undoable,Changes.Take(16).ToArray(),
                Omitted+Math.Max(0,Changes.Count-16));
        }
    }

    private (ulong Content,ulong LastId)? owned;
    private string? latest;
    private (string Edit,ulong Run,(ulong Content,ulong LastId) Stamp)? suspended;
    private int undo,redo;
    internal long? Parent=>Active?.Record;
    internal void Target(string value)
    {
        if (Active is {} request) request.Target=value;
    }
    internal void Published(string destination)
    {
        if (Active is not {} request) return;
        request.Target=destination;
        request.Published=true;
    }
    internal void Publishing()
    {
        if (Active is not {} request) return;
        Check(request);
        request.Committing=true;
        bool export=request.Tool=="studio_export_game";
        s.Activity.Progress(request.Record,"Final publication · cancellation unavailable",export ? 5 : 0,export ? 5 : 0,ActivityState.Running);
    }
    internal void ConfirmSave(string revision)
    {
        var game=s.Game ?? throw new McpException("Open a trusted game.");
        var edit=s.Tools.EditLevels(game.Id,revision);
        if (game.RegisteredDocument(edit,s.Document?.FileName)!=edit.Document)
            throw new McpException("Only a registered game document may be saved by this connection.");
        var stamp=Outline.Read(s.Project).SavedState;
        if (s.Tools.Status().Revision!=revision || !s.Saved(stamp) && owned!=stamp)
            throw new McpException("The document contains other edits. Ask its owner to review and save it in Studio.");
    }

    // Only numeric identities and validated relative file names enter the
    // journal. Text fields, source, paths outside the game and arguments stay private.
    private static string Label(string? name)
    {
        if (string.IsNullOrEmpty(name) || name.Length>70 ||
            name.Any(c=>!char.IsAsciiLetterOrDigit(c) && c is not ('.' or '_' or '-' or ' '))) return "Unnamed client";
        return name;
    }
    private static ulong Key(JsonElement value)=>value.ValueKind==JsonValueKind.String &&
        ulong.TryParse(value.GetString(),NumberStyles.None,CultureInfo.InvariantCulture,out ulong number) ? number : 0;
    private static void Identify(Request r,IDictionary<string,JsonElement>? args)
    {
        if (args==null) return;
        JsonElement Get(string key)=>args.TryGetValue(key,out var v) ? v : default;
        void Include(ulong id,ulong script=0)
        {
            if (id==0) return;
            if (r.Objects.Count<64) r.Objects.TryAdd(id,script);
            else r.Omitted++;
        }
        Include(Key(Get("id")),Key(Get("script")));
        foreach (var key in new[]{"changes","members","ids","objects","edits"})
        {
            var list=Get(key);
            if (list.ValueKind!=JsonValueKind.Array) continue;
            if (list.GetArrayLength()>4096) break;
            foreach (var entry in list.EnumerateArray())
            {
                if (entry.ValueKind==JsonValueKind.Object)
                {
                    if (entry.TryGetProperty("id",out var id))
                        Include(Key(id),entry.TryGetProperty("script",out var script) ? Key(script) : 0);
                }
                else Include(Key(entry));
            }
        }
        if (r.Objects.Count>0) r.Target="Objects "+string.Join(", ",r.Objects.Keys.Take(16));
        if (r.Tool is "studio_write_script" or "studio_create_script" or "studio_write_editor" or "studio_write_screen" or
            "studio_publish_screen" or "model_review" or "studio_import_audio" or "prefab_capture")
        {
            var element=Get(r.Tool=="studio_write_script" ? "path" : r.Tool is "model_review" or "studio_import_audio" ? "file" : "name");
            if (element.ValueKind!=JsonValueKind.String) return;
            var name=element.GetString()!;
            if (name.Length>120 || name.Contains("..") || name.StartsWith('/') ||
                name.Any(c=>!char.IsAsciiLetterOrDigit(c) && c is not ('.' or '_' or '-' or '/' or ' '))) return;
            r.Target=r.Tool switch
            {
                "studio_create_script"=>"Scripts/"+name+".cs",
                "studio_write_editor"=>"Editor/"+name+".cs",
                "studio_write_screen" or "studio_publish_screen"=>"Assets/UI/"+name+".cui",
                _=>name
            };
        }
    }
    private static string TrimValue(string value,int length=155)=>value.Length<=length ? value : value[..length]+"…";
    private string Values(ulong id,ulong script)
    {
        try
        {
            var item=s.Project.Find(id);
            if (script!=0 && item.Scripts.Contains(script))
            {
                var fields=s.Project.GetScriptFields(id,script).Select(SceneTools.DescribeField).Select(f=>
                    $"{f.Field}="+(f.Text!=null ? "[text]" : f.Target!=null ? "#"+f.Target :
                    f.Vector!=null ? string.Join(",",f.Vector) : f.Boolean?.ToString() ?? f.Integer?.ToString() ?? f.Number?.ToString()));
                return TrimValue($"script {script}  "+string.Join("  ",fields));
            }
            var p=item.Local;
            string summary=FormattableString.Invariant($"parent {item.Parent}  xyz {p.M41:G6}, {p.M42:G6}, {p.M43:G6}");
            if (item.Mesh is {} model) summary+="  mesh "+model.Asset+" ["+string.Join(",",model.Materials.Take(8))+"]";
            if (item.Camera!=null) summary+="  camera";
            if (item.LightProfile is { } light) summary+="  light "+SceneProposal.Beam(light);
            if (item.Body!=null) summary+="  body";
            if (item.Scripts.Length>0) summary+="  scripts "+string.Join(",",item.Scripts.Take(4));
            return TrimValue(summary);
        }
        catch (Exception e) when (e is InvalidOperationException or ArgumentException or KeyNotFoundException)
        {return "absent";}
    }
    private void Observe(bool after)
    {
        if (Active is not {} r) return;
        var state=s.Tools.CurrentUnderLock();
        if (!after)
        {
            if (r.Tool is "scene_undo" or "scene_redo" &&
                (latest!=state.Revision || (r.Tool=="scene_undo" ? undo : redo)==0))
                throw new McpException("Only this connection's consecutive edits can be undone or redone. Review history in Studio.");
            r.Initial??=state;
            if (r.Tool is "play_begin" or "studio_create_level" or "studio_rename_level" or "studio_build_scripts" &&
                !state.Playing && latest==state.Revision)
                r.Stamp=Outline.Read(s.Project).SavedState;
            if (state.Playing || !r.Grant.HasFlag(AgentAccess.Scene)) return;
            r.Stamp=Outline.Read(s.Project).SavedState;
            if (r.Tool=="scene_set_environment") r.Lighting=s.Tools.Lighting(state.Revision);
            foreach (var (id,script) in r.Objects.Take(16)) r.Before[id]=Values(id,script);
            return;
        }
        r.Final=state;
        // A temporary play level changes the revision, but the edit
        // history is frozen. Only carry this connection's own cursor
        // across the same successful run back to the exact edit state.
        if (r.Tool=="play_begin" && state.Playing && r.Initial is {Playing:false} edit)
            suspended=edit.Revision==latest ? (edit.Revision,s.Tools.RunIdentity,r.Stamp) : null;
        if (r.Tool=="play_end" && !state.Playing && r.Initial?.Playing==true)
        {
            if (suspended is {} origin && origin.Run==s.Tools.RunIdentity && latest==origin.Edit &&
                Outline.Read(s.Project).SavedState==origin.Stamp) latest=state.Revision;
            suspended=null;
        }
        // Publishing a level index changes the session token. Activating
        // scripts can migrate field values in place, including the undo stack.
        // Neither creates a new scene edit. Carry only the exact cursor that
        // this client already held when the command committed under the lock.
        if (r.Tool is "studio_create_level" or "studio_rename_level" or "studio_build_scripts" &&
            r.Initial is {Playing:false} before && !state.Playing && before.Revision==latest)
        {
            var updated=Outline.Read(s.Project).SavedState;
            if (updated==r.Stamp || r.Tool=="studio_build_scripts")
            {
                latest=state.Revision;
                if (owned==r.Stamp) owned=updated;
            }
            return;
        }
        if (state.Playing || r.Initial?.Playing!=false || !r.Grant.HasFlag(AgentAccess.Scene)) return;
        var stamp=Outline.Read(s.Project).SavedState;
        if (stamp==r.Stamp) return;
        r.Applied=true;
        if (s.Saved(r.Stamp) || owned==r.Stamp) owned=stamp;
        else owned=null;
        if (r.Initial.Revision!=latest) undo=redo=0;
        latest=state.Revision;
        if (r.Tool=="scene_undo") {undo--;redo++;}
        else if (r.Tool=="scene_redo") {undo++;redo--;}
        else {undo++;redo=0;}
        r.Undoable=state.CanUndo && undo>0 && r.Tool!="scene_undo";
        if (stamp.LastId>r.Stamp.LastId)
        {
            ulong count=stamp.LastId-r.Stamp.LastId;
            for (ulong i=1;i<=Math.Min(16ul,count);i++) r.Objects.TryAdd(r.Stamp.LastId+i,0);
            r.Omitted+=(int)Math.Min(int.MaxValue,count-Math.Min(16ul,count));
        }
        if (r.Objects.Count>0)
        {
            r.Target="Objects "+string.Join(", ",r.Objects.Keys.Take(16));
            r.Omitted+=Math.Max(0,r.Objects.Count-16);
        }
        foreach (var (id,script) in r.Objects.Take(16))
            r.Changes.Add($"#{id}  {r.Before.GetValueOrDefault(id,"absent")} → {Values(id,script)}");
        if (r.Lighting is { } prior)
        {
            var next=s.Tools.Lighting(state.Revision);
            r.Target="Environment";
            if (prior.Saved!=next.Saved) r.Changes.Add(next.Saved ? "Author environment settings" : "Restore renderer defaults");
            r.Changes.AddRange(SceneProposal.EnvironmentChanges(prior.Settings,next.Settings));
        }
        else if (r.Objects.Count==0) r.Changes.Add($"Objects {r.Initial.ObjectCount} → {state.ObjectCount}");
    }

    private static CallToolResult Error(string message)=>new(){IsError=true,Content=[new TextContentBlock{Text=message}]};
    private static string Failure(string? error)
    {
        if (error==null) return "Request failed";
        if (error.Contains("stale",StringComparison.OrdinalIgnoreCase) || error.Contains("changed",StringComparison.OrdinalIgnoreCase))
            return "Conflict · inspect the current revision and target before retrying";
        if (error.Contains("permission",StringComparison.OrdinalIgnoreCase) || error.Contains("access revoked",StringComparison.OrdinalIgnoreCase))
            return "Permission unavailable";
        if (error.Contains("draft",StringComparison.OrdinalIgnoreCase) || error.Contains("other edits",StringComparison.OrdinalIgnoreCase))
            return "Review pending local work";
        return "Request failed · check the tool result";
    }

    private async Task<CallToolResult> DispatchTool(string tool,string? clientName,IDictionary<string,JsonElement>? args,
        Func<CancellationToken,Task<CallToolResult>> invoke,CancellationToken cancel)
    {
        var grant=Required(tool);
        using var stop=CancellationTokenSource.CreateLinkedTokenSource(cancel,Token,s.Token);
        var r=new Request(Interlocked.Increment(ref next),grant==0 ? "Unregistered operation" : tool,grant,stop);
        Identify(r,args);
        string? denied;
        lock(gate)
        {
            client=Label(clientName);
            denied=disconnected ? "Disconnected" : paused ? "New requests are paused in Studio" :
                grant==0 || !Has(grant) ? "Tool unavailable or permission denied" :
                calls.Count>=8 ? "Too many active requests" : null;
            if (denied==null) calls.Add(r.Id,r);
        }
        if (denied!=null)
        {
            s.Activity.Record(Actor,r.Tool,denied,ActivityState.Denied,target:r.Target,combine:true);
            return Error(denied);
        }
        bool read=grant is AgentAccess.Inspect or AgentAccess.ReadSource or AgentAccess.Workspace or AgentAccess.Propose or AgentAccess.RepositoryRead ||
            tool is "studio_editor_source" or "studio_editor_status" or "studio_export_info" or "model_review" or
                "model_review_warnings" or "studio_package_preview" or "studio_review_audio" or "studio_workspace_tool";
        var prior=current.Value;
        current.Value=r;
        string detail=read ? "Inspected" : "Completed";
        var outcome=ActivityState.Completed;
        if (!read)
        {
            string? before=args!=null && args.TryGetValue("revision",out var revision) &&
                revision.ValueKind==JsonValueKind.String ? revision.GetString() : null;
            if (before!=null && (before.Length>120 || before.Any(c=>!char.IsAsciiHexDigit(c) && c!='.'))) before=null;
            r.Record=s.Activity.Record(Actor,tool,"Running · "+grant,ActivityState.Running,revision:before,target:r.Target);
        }
        try
        {
            Check(r);
            var result=await invoke(stop.Token).ConfigureAwait(false);
            if (result.IsError!=true && result.StructuredContent is {ValueKind:JsonValueKind.Object} response)
            {
                if (tool=="scene_save_copy" && response.TryGetProperty("file",out var saved) &&
                    saved.ValueKind==JsonValueKind.String && saved.GetString() is {} file) Published(Path.GetFileName(file));
                if (tool=="model_import") Published("Assets/Game.library.json");
                if (tool=="studio_package_apply") Published("Packages");
            }
            if (result.IsError==true)
            {
                outcome=stop.IsCancellationRequested ? ActivityState.Cancelled : ActivityState.Failed;
                detail=outcome==ActivityState.Cancelled ? "Cancelled" : Failure(result.Content.OfType<TextContentBlock>().FirstOrDefault()?.Text);
            }
            else if (result.StructuredContent is {ValueKind:JsonValueKind.Object} data &&
                data.TryGetProperty("succeeded",out var ok) && ok.ValueKind==JsonValueKind.False)
            {
                outcome=ActivityState.Failed;
                detail="Check failed · inspect diagnostics";
            }
            else if (r.Published || tool is "scene_save_copy" or "studio_save" or "prefab_capture" or "model_import" or
                "checkpoint_save" or "studio_write_script" or "studio_create_script" or "studio_package_apply" or
                "studio_create_level" or "studio_rename_level" or "studio_save_level" or "studio_export_game" or
                "studio_write_screen" or "studio_publish_screen" or "studio_import_audio" or "studio_write_editor" or "studio_write_profiles")
            {
                outcome=ActivityState.Saved;
                detail="Published · "+grant;
            }
            else if (r.Applied || !read && r.Final?.Revision!=r.Initial?.Revision)
            {
                outcome=ActivityState.Applied;
                detail=r.Undoable ? "Applied · one undo step" : "Applied";
            }
            return result;
        }
        catch (OperationCanceledException)
        {
            outcome=ActivityState.Cancelled;
            detail="Cancelled";
            throw;
        }
        catch (Exception e)
        {
            outcome=ActivityState.Failed;
            detail=Failure(e.GetBaseException().Message);
            throw;
        }
        finally
        {
            lock(gate) {r.Done=true;calls.Remove(r.Id);}
            current.Value=prior;
            if (outcome is ActivityState.Failed or ActivityState.Cancelled && (r.Applied || r.Published))
                detail+=" · earlier changes committed";
            if (!read) s.Activity.Finish(r.Record,detail,outcome,r.Target,r.Receipt());
            else if (tool is not ("studio_session" or "studio_activity" or "studio_propose" or "studio_propose_scene") || outcome!=ActivityState.Completed)
                s.Activity.Record(Actor,tool,detail,outcome,target:r.Target,combine:true);
        }
    }
}
