using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Protocol;
using ModelContextProtocol.Server;
using System.Text.Json;

namespace Cosmic.Studio;

[Flags]
internal enum AgentAccess
{
    None=0, Inspect=1, Scene=2, Play=4, Copies=8, Save=16, Levels=32, Prefabs=64,
    Models=128, Checkpoint=256, ReadSource=512, WriteSource=1024, Build=2048,
    Packages=4096, Export=8192, Workspace=16384, EditorSource=32768, Propose=65536, Audio=131072,
    Materials=262144, RepositoryRead=524288, Settings=1048576
}

internal sealed record ConnectionInfo(string Id,string ClientLabel,bool Paused,bool Connected,
    string[] Grants,string[] Active,int AwaitingReview,bool CanActivatePackages=false);
// The format-1 studio_status contract reports the selected installation
// separately from this connection's effective permissions.
internal sealed record SessionGrants(bool Authoring,bool Copies,bool Export,bool Levels,bool Prefabs,
    bool Models,bool ReadCheckpoints,bool WriteCheckpoints);
internal sealed record StudioRuntime(string Version,string Channel,string? ContentId,int ScriptAbi,
    int McpSchema,string[] Capabilities,string Selection,SessionGrants Granted);
internal sealed record AgentReceipt(string Before,string After,bool Undoable,string[] Details,int Omitted);
internal sealed record AgentRequestInfo(long Id,string Action,string Scope,string Target,bool Cancelling,bool Publishing);

// One connection, one set of host-issued grants. No tool can enable or
// restore a grant. Safe mode and local trust always override launch flags.
internal sealed partial class AgentLink
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly object gate=new();
    private readonly Dictionary<long,Request> calls=[];
    private readonly CancellationTokenSource disconnect=new();
    private readonly AsyncLocal<Request?> current=new();
    private readonly EngineInstallation? kit;
    private readonly string selection;
    private AgentAccess permissions;
    private bool paused,disconnected;
    private long next;
    private string client="Awaiting first request";
    internal string Id {get;}=Guid.NewGuid().ToString("N");
    internal string Actor=>"MCP "+Id[..8];
    internal CancellationToken Token=>disconnect.Token;
    private Request? Active=>current.Value is {Done:false} request ? request : null;
    internal AgentLink(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        var o=s.Options;
        kit=ProjectVersion.ActiveKit;
        var pin=o.Workspace==null ? null : ProjectVersion.ReadFor(o.Workspace);
        selection=o.Workspace==null ? "scene" : pin==null ? "legacy" :
            kit==null ? "development" : pin.Matches(kit) ? "exact" : "compatible-patch";
        permissions=AgentAccess.Inspect;
        if (o.AllowProposals) permissions|=AgentAccess.Propose;
        if (o.AllowWorkspaces) permissions|=AgentAccess.Workspace;
        if (o.AllowSourceRead) permissions|=AgentAccess.ReadSource;
        if (o.AllowRepositoryRead) permissions|=AgentAccess.RepositoryRead;
        if (!o.AgentReadOnly)
        {
            permissions|=AgentAccess.Scene|AgentAccess.Play;
            if (o.AllowProjectCopies || o.Workspace==null && s.Tools.CanSave) permissions|=AgentAccess.Copies;
            if (o.AllowSave) permissions|=AgentAccess.Save;
            if (o.AllowLevelWrites) permissions|=AgentAccess.Levels;
            if (o.AllowPrefabWrites) permissions|=AgentAccess.Prefabs;
            if (o.AllowModelImports) permissions|=AgentAccess.Models;
            if (o.AllowAudio) permissions|=AgentAccess.Audio;
            if (o.AllowMaterials) permissions|=AgentAccess.Materials;
            if (o.AllowSettings) permissions|=AgentAccess.Settings;
            if (o.AllowProjectAuthoring) permissions|=AgentAccess.WriteSource;
            if (o.AllowBuild) permissions|=AgentAccess.Build;
            if (o.AllowPackageChanges) permissions|=AgentAccess.Packages;
            if (o.AllowProjectExport) permissions|=AgentAccess.Export;
            if (o.AllowEditorAuthoring && o.TrustEditorCode) permissions|=AgentAccess.EditorSource;
            if (o.AllowCheckpointWrites) permissions|=AgentAccess.Checkpoint;
        }
        s.Tools.CheckAccess=Guard;
        s.Tools.ObserveChange=Observe;
        s.Activity.Record(Actor,"MCP transport","Studio stdio started");
    }
    private AgentAccess Effective
    {
        get
        {
            if (disconnected) return AgentAccess.None;
            var grants=permissions;
            if (host.Extensions.Safe) grants&=AgentAccess.Inspect|AgentAccess.Workspace;
            if (!host.Extensions.Trusted || host.Extensions.Safe) grants&=~AgentAccess.EditorSource;
            if ((grants&AgentAccess.Build)==0) grants&=~AgentAccess.WriteSource;
            if ((grants&AgentAccess.ReadSource)==0) grants&=~(AgentAccess.RepositoryRead|AgentAccess.Settings);
            return grants;
        }
    }
    internal bool Has(AgentAccess required)
    {
        lock (gate) return required!=AgentAccess.None && (Effective&required)==required;
    }
    internal StudioRuntime Runtime()
    {
        lock (gate)
        {
            var profile=kit?.Engine ?? ReleaseProfile.Current;
            var grants=Effective;
            bool Allowed(AgentAccess flag)=>(grants&flag)==flag;
            return new(profile.Version,profile.Channel,kit?.ContentId,profile.ScriptAbi,profile.McpSchema,
                profile.Capabilities,selection,new(Allowed(AgentAccess.WriteSource),Allowed(AgentAccess.Copies),
                    Allowed(AgentAccess.Export),Allowed(AgentAccess.Levels),Allowed(AgentAccess.Prefabs),
                    Allowed(AgentAccess.Models),s.Options.CheckpointSlot!=null && Allowed(AgentAccess.Inspect),
                    Allowed(AgentAccess.Checkpoint)));
        }
    }

    internal ConnectionInfo Describe()
    {
        lock(gate)
        {
            var allowed=Effective;
            return new(Id,client,paused,!disconnected,Enum.GetValues<AgentAccess>().Where(x=>x!=0 && (allowed&x)!=0)
                .Select(x=>x.ToString()).ToArray(),calls.Values.Select(x=>x.Tool).ToArray(),proposals.Count);
        }
    }
    internal AgentRequestInfo[] Requests()
    {
        lock(gate) return calls.Values.Select(x=>new AgentRequestInfo(x.Id,x.Tool,x.Grant.ToString(),x.Target,x.Stop.IsCancellationRequested,x.Published || x.Committing)).ToArray();
    }
    internal void Pause(bool value)
    {
        lock(gate) {if (disconnected || paused==value) return;paused=value;}
        s.Activity.Record(Actor,value ? "Requests paused" : "Requests resumed","Local session control");
    }
    internal void Cancel(long id)
    {
        Request? request;
        lock(gate) calls.TryGetValue(id,out request);
        request?.Cancel();
    }
    internal void Revoke(AgentAccess revoked)
    {
        Request[] cancel;
        lock(s.Tools.Commands)
        lock(gate)
        {
            if (disconnected || revoked==AgentAccess.None) return;
            permissions&=~revoked;
            cancel=calls.Values.Where(r=>(Effective&r.Grant)!=r.Grant).ToArray();
        }
        foreach (var request in cancel) request.Cancel();
        s.Activity.Record(Actor,"Permission revoked",revoked.ToString());
        if (!Has(AgentAccess.Workspace)) CloseWorkspace();
        if (!Has(AgentAccess.Propose)) CloseProposals();
    }
    internal void Disconnect()
    {
        Request[] cancel;
        lock(s.Tools.Commands)
        lock(gate)
        {
            if (disconnected) return;
            disconnected=true;
            cancel=calls.Values.ToArray();
        }
        foreach (var request in cancel) request.Cancel();
        disconnect.Cancel();
        CloseWorkspace();
        CloseProposals();
        s.Activity.Record(Actor,"MCP disconnected","Requests stopped · committed changes retained");
    }
    private void Guard()
    {
        if (Active is {} request) Check(request);
    }
    private void Check(Request request)
    {
        if (!Has(request.Grant)) throw new McpException("Studio access revoked or disconnected.");
        request.Stop.Token.ThrowIfCancellationRequested();
    }
    // The dispatcher may run with a different ExecutionContext. Immediately
    // revalidate on entry, including calls queued before a local revocation.
    internal Func<T> Bind<T>(Func<T> action)
    {
        if (Active is not {} request) return action;
        return ()=>
        {
            if (request.Done) throw new McpException("The request expired.");
            Check(request);
            var prior=current.Value;
            current.Value=request;
            try {return action();}
            finally {current.Value=prior;}
        };
    }

    private static AgentAccess Required(string name)=>name switch
    {
        "scene_status" or "scene_get" or "scene_list" or "scene_environment" or "scene_assets" or "scene_asset_details" or "scene_asset_sources"
        or "scene_asset_users" or "scene_source_users" or "scene_bounds" or "scene_import_warnings" or "scene_physics_settings"
        or "scene_review_scripts" or "scene_script_fields" or "scene_script_status" or "scene_script_types" or "scene_preview" or "model_incoming" or "model_list"
        or "play_actions" or "play_audio" or "play_game_state" or "play_inputs" or "play_levels" or "play_logs" or "play_observe"
        or "play_observe_batch" or "play_physics" or "play_pools" or "play_query_shapes" or "play_raycast" or "play_test_moves"
        or "play_timing_summary" or "play_timings" or "play_trace" or "play_trace_capsule" or "play_ui" or "checkpoint_status"
        or "prefab_inspect" or "prefab_list" or "studio_status" or "studio_debug" or "studio_frame" or "studio_packages"
        or "studio_storage" or "studio_session" or "studio_activity" or "studio_panels" or "studio_commands" or "studio_levels"
        or "studio_pick" or "studio_screens" or "studio_project" or "studio_tuning" or "studio_animations"
        or "studio_material_template" or "studio_timeline_template" or "studio_timelines" or "studio_review_timeline"
        or "studio_profile_summary" or "studio_profile_frames"=>AgentAccess.Inspect,
        "scene_position" or "scene_components" or "scene_set_environment" or "scene_set_light_profile"
        or "scene_create" or "scene_create_batch" or "scene_delete" or "scene_duplicate"
        or "scene_group" or "scene_patch_script_fields" or "scene_redo" or "scene_rename" or "scene_reparent"
        or "scene_scripts" or "scene_select" or "scene_set_bodies" or "scene_set_physics_settings" or "scene_set_script_fields"
        or "scene_set_script_fields_batch" or "scene_transform_batch" or "scene_undo" or "prefab_instantiate" or "model_instantiate"
        or "studio_camera" or "studio_branches" or "studio_assign" or "studio_attach_screen" or "studio_attach_timeline"=>AgentAccess.Scene,
        "play_begin" or "play_end" or "play_step" or "play_replay" or "play_set_profiling" or "play_set_trace"
        or "checkpoint_restore" or "studio_pause" or "studio_resume" or "studio_replay" or "studio_tune"
        or "studio_tune_value"=>AgentAccess.Play,
        "play_load_level" or "scene_save_copy" or "studio_open_copy"=>AgentAccess.Copies,
        "studio_propose" or "studio_propose_scene"=>AgentAccess.Propose,
        "studio_save"=>AgentAccess.Save,
        "studio_create_level" or "studio_rename_level" or "studio_open_level" or "studio_save_level"=>AgentAccess.Levels,
        "prefab_capture"=>AgentAccess.Prefabs,
        "model_import" or "model_review" or "model_review_warnings"=>AgentAccess.Models,
        "studio_audio_sources" or "studio_review_audio" or "studio_import_audio"=>AgentAccess.Audio,
        "studio_publish_material"=>AgentAccess.Materials,
        "scene_reload_assets"=>AgentAccess.Scene,
        "scene_reload_scripts"=>AgentAccess.Build,
        "checkpoint_save"=>AgentAccess.Checkpoint,
        "studio_project_status" or "studio_script_source" or "studio_screen_source" or "studio_material" or "studio_timeline" or "studio_health"=>AgentAccess.ReadSource,
        "studio_repository"=>AgentAccess.RepositoryRead,
        "studio_build_profiles"=>AgentAccess.ReadSource,
        "studio_write_profiles"=>AgentAccess.Settings,
        "studio_build_scripts"=>AgentAccess.Build,
        "studio_stage_scripts"=>AgentAccess.Build|AgentAccess.Play,
        "studio_create_script" or "studio_write_script" or "studio_write_screen" or "studio_publish_screen" or "studio_publish_timeline"=>AgentAccess.WriteSource,
        "studio_package_preview" or "studio_package_apply"=>AgentAccess.Packages,
        "studio_export_info" or "studio_export_game"=>AgentAccess.Export,
        "studio_workspace" or "studio_workspace_frame" or "studio_workspace_pick"=>AgentAccess.Workspace,
        "studio_workspace_tool"=>AgentAccess.Workspace|AgentAccess.EditorSource,
        "studio_editor_source" or "studio_write_editor" or "studio_reload_editor" or "studio_editor_status"=>AgentAccess.EditorSource,
        _=>AgentAccess.None
    };

    internal void Configure(McpServerOptions options)
    {
        // Remove unavailable tools from discovery. The filter also guards
        // cached tool names, calls in flight and requests issued after revoke.
        var collection=options.ToolCollection!;
        foreach (var tool in collection.ToArray())
        {
            string name=tool.ProtocolTool.Name;
            if (!Has(Required(name)) || s.Game==null && name is "studio_project" or "studio_screens" or "studio_levels"
                or "studio_packages" or "studio_attach_screen" or "studio_timeline_template" or "studio_timelines"
                or "studio_review_timeline" or "studio_attach_timeline" ||
                s.Game?.EditableLibrary!=true && name is "studio_material" or "studio_material_template") collection.Remove(tool);
        }
        options.Filters.Request.ListToolsFilters.Add(next=>async (context,token)=>
        {
            var result=await next(context,token);
            // A client may refresh discovery after losing a grant. Never mutate
            // the SDK's shared registrations or another in-flight listing.
            result.Tools=result.Tools.Where(t=>Has(Required(t.Name))).ToList();
            return result;
        });
        options.Filters.Request.CallToolFilters.Add(next=>async (context,token)=>
        {
            string name=context.Params?.Name ?? "";
            return await DispatchTool(name,context.Server.ClientInfo?.Name,context.Params?.Arguments,
                async cancel=>await next(context,cancel),token);
        });
    }
}
