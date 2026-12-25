namespace Cosmic.Studio;

internal sealed partial class StudioWindow
{
    internal async Task ReviewBindings()
    {
        const int pageSize=64;
        var s=Session;
        var stamp=s.Project.State.Revision;
        ulong offset=0;
        while (!s.Closed)
        {
            var report=await Task.Run(()=>s.Project.ReviewScripts(stamp,offset:offset,capacity:pageSize),s.Token);
            if (s.Closed) return;
            if (report.Total==0)
            {
                await Ask(this,"Review script bindings",
                    "All stored script IDs and field schemas in the scene and retained history match the active assembly. "+
                    "Script validation and asset availability are still checked at launch.","Close");
                return;
            }

            var detail=$"{report.Current:N0} current issues · {report.Historical:N0} in retained undo and redo entries\n"+
                "Current issues block Play. History issues can block a script replacement. "+
                "Restore the missing script or use a compatible former field. A different assembly may still resolve these IDs.\n\n"+
                $"Showing {offset+1:N0}–{offset+(ulong)report.Issues.Length:N0} of {report.Total:N0}\n"+
                string.Join("\n",report.Issues.Select(i=>i.ToString()));
            var choices=new List<string>{"Close"};
            var first=report.Issues.FirstOrDefault(i=>i.Action==0);
            if (first.Object!=0) choices.Add($"Select #{first.Object}");
            if (offset>0) choices.Add("Previous");
            if (report.HasMore) choices.Add("Next");
            int choice=await Ask(this,"Review script bindings",detail,choices.ToArray());
            if (choice<=1 || s.Closed) return;
            if (s.Project.State.Revision!=stamp)
                throw new InvalidOperationException("The scene changed during review. Inspect it again.");
            switch (choices[choice-1])
            {
                case "Previous": offset-=pageSize; break;
                case "Next": offset+=pageSize; break;
                default: s.Select(first.Object); return;
            }
        }
    }
}
