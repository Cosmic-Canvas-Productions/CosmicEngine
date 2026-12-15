using System.Windows.Controls;

namespace Cosmic.Studio;

public partial class Shell
{
    private Dictionary<ulong,int>? poolSizes;
    private LivePool? livePool;

    // One instance per inspector selection. Only age changes on a
    // steady-state tick. Avoid reformatting the other labels every poll.
    private sealed class LivePool
    {
        private readonly TextBlock status,use,age,capacity,pending;
        private SpawnInstance last;
        private SpawnStats counts;

        internal LivePool(Shell shell,in SpawnInstance instance,in SpawnStats stats)
        {
            var section=shell.Section("Spawn pool","\uE8B1");
            TextBlock Line(string name,string text="")
            {
                var cell=shell.Label(text,12,false);
                shell.Row(section,name,cell,80);
                return cell;
            }
            Line("Template","#"+Number(instance.TemplateId));
            Line("Root","#"+Number(instance.RootId)+"  ·  slot "+Number((ulong)instance.Ordinal+1)+
                 " of "+Number((ulong)stats.Capacity));
            status=Line("State");
            use=Line("Use");
            age=Line("Age");
            capacity=Line("Pool");
            pending=Line("Next tick");
            Update(in instance,in stats);
        }

        private static void Put(TextBlock label,string text)
        {
            label.Text=text;
            label.ToolTip=text;
        }

        internal void Update(in SpawnInstance item,in SpawnStats stats)
        {
            if (item.Status!=last.Status)
                Put(status,item.Status switch
                {
                    SpawnStatus.Queued=>"Queued", SpawnStatus.Active=>"Active",
                    SpawnStatus.Retiring=>"Retiring", _=>"Dormant"
                });
            if (item.Status!=last.Status || item.Serial!=last.Serial || item.Tag!=last.Tag)
                Put(use,item.Status==SpawnStatus.Dormant ? "—" : "#"+Number(item.Serial)+"  ·  tag "+Number(item.Tag));
            if (item.Status!=last.Status || item.AgeTicks!=last.AgeTicks)
                Put(age,item.Status is SpawnStatus.Active or SpawnStatus.Retiring
                    ? Number(item.AgeTicks)+(item.AgeTicks==1 ? " tick" : " ticks") : "—");
            if (stats!=counts)
            {
                Put(capacity,Number((ulong)stats.Active)+" active  ·  "+Number((ulong)stats.Available)+" free");
                Put(pending,Number((ulong)stats.Queued)+" in  ·  "+Number((ulong)stats.Retiring)+" out");
                counts=stats;
            }
            last=item;
        }
    }

    private void InspectSpawn(ulong id)
    {
        if (poolSizes==null || !project.TryReadSpawn(state.Revision,id,out var item,out var stats)) return;
        livePool=new LivePool(this,in item,in stats);
    }
}
