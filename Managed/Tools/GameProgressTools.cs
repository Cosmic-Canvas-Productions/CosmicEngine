using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Tools;

internal sealed record ProgressValue(string StateId,string StateName,string FieldId,string Name,string Kind,string Value);
internal sealed record ProgressPage(Snapshot State,int Total,int Next,ProgressValue[] Fields);

internal sealed partial class SceneTools
{
    [McpServerTool(Name="play_game_state", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Inspect explicitly observed game-wide values at one play revision. Fields are ordered by state ID then field ID. IDs and values are invariant strings. Vector3 values use [x,y,z]. Next is zero at the end. Use the same revision for every page. Restart if the revision changed. Limit is 1 to 256.")]
    public ProgressPage GameProgress(string revision,int offset=0,int limit=64) => Access(() =>
    {
        var current=Expected(revision);
        if (!current.Playing) throw new McpException("Start play before reading game progress");
        var page=project.ObserveGameState(current.Revision,offset,limit);
        var values=new ProgressValue[page.Fields.Length];
        for (int i=0;i<values.Length;++i)
        {
            ref readonly var field=ref page.Fields[i];
            values[i]=new(Number(field.StateId),field.StateName,Number(field.FieldId),field.Name,field.Kind,field.Value);
        }
        return new ProgressPage(Describe(current),page.Total,page.Next,values);
    });
}
