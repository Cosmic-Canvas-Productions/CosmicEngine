using Cosmic.Studio;
using System.Diagnostics;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static async Task WithAgent(StudioWindow host,string output)
    {
        string At(string name)=>Path.Combine(output,name);
        void Send(string stage)=>File.WriteAllText(At(stage+".ready"),"Ready");
        Task Wait(string stage)=>Until(()=>File.Exists(At(stage+".ready")),"Protocol stage "+stage,125);
        void Save(string name,object value)=>File.WriteAllText(At(name+".json"),JsonSerializer.Serialize(value,Json));
        void Click(Control panel,string label)
        {
            var button=panel.GetVisualDescendants().OfType<Button>().Single(x=>x.IsVisible && x.Content as string==label);
            Require(button.IsEnabled,"Disabled control · "+label);
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        }
        try
        {
            var s=host.Session;
            var link=host.Link!;
            var input=new Property(PropertyKind.Position,0);
            TextBox Box()=>(TextBox)host.Inspector.Fields[input];
            s.Select(13);
            await Flush();
            Box().Focus();
            Box().Text="0.12-";
            await Flush();
            var focus=host.FocusManager?.GetFocusedElement();
            var shape=host.Workspaces.Capture().Shape();
            string preset=host.Workspaces.Active;
            var camera=host.Scene.CameraVersion;
            Require(s.Edits.Pending==1 && focus==Box(),"Missing local draft or keyboard focus.");
            var watched=Box();
            var events=new List<object>();
            var clock=Stopwatch.StartNew();
            void Trace(string stage)
            {
                var current=host.FocusManager?.GetFocusedElement();
                events.Add(new{stage,ms=clock.ElapsedMilliseconds,window=host.WindowState.ToString(),host.IsActive,
                    attached=watched.IsAttachedToVisualTree(),visible=watched.IsEffectivelyVisible,watched.IsFocused,
                    type=current?.GetType().Name,same=focus==current,unchanged=watched.Text=="0.12-",s.Edits.Pending});
            }
            void Detected(object? sender,RoutedEventArgs args)=>Trace("lost");
            void Removed(object? sender,Avalonia.VisualTreeAttachmentEventArgs args)=>Trace("detached");
            void Deactivated(object? sender,EventArgs args)=>Trace("deactivated");
            watched.LostFocus+=Detected;
            watched.DetachedFromVisualTree+=Removed;
            host.Deactivated+=Deactivated;
            Trace("before");
            host.Scene.Area.UpdateLayout();
            Send("Draft");
            await Wait("Private");
            Trace("after");
            watched.LostFocus-=Detected;
            watched.DetachedFromVisualTree-=Removed;
            host.Deactivated-=Deactivated;
            Save("Focus",new{events,sameBox=watched==Box(),unchanged=Box().Text=="0.12-"});
            Require(link.OwnsWorkspace && host.Scene.CameraVersion==camera && host.Workspaces.Active==preset &&
                host.Workspaces.Capture().Shape()==shape && s.Selection.SequenceEqual([13ul]),"Private inspection changed the active layout or selection.");
            Require(focus==host.FocusManager?.GetFocusedElement() && Box().Text=="0.12-" && s.Edits.Pending==1,
                "Private inspection interrupted keyboard input.");
            StudioWindow.Capture(host.Shell,At("Preserved.png"));
            Send("Preserved");
            await Wait("Conflict");
            await Flush();
            Require(s.Project.Find(13).Local.M41==.375f && s.Edits.Pending==1,"Incoming edit dropped a draft.");
            Box().Text="0.75";
            KeyPress(Box(),Key.Return);
            Require(s.Edits.Pending==1 && s.Project.Find(13).Local.M41==.375f,"Stale local edit overwrote incoming state.");
            KeyPress(Box(),Key.Escape);
            Box().Text="0.25";
            KeyPress(Box(),Key.Return);
            Require(s.Edits.Pending==0 && s.Project.Find(13).Local.M41==.25f,"Rebinding failed.");
            Send("Human");
            await Wait("Blocked");
            Require(s.Project.Find(13).Local.M41==.25f && s.Dirty,"Agent reverted or saved our changes.");
            await s.Save();
            Send("HumanSaved");
            await Wait("Proposed");
            var activity=s.Activity;
            var ticket=activity.Entries().Single(x=>x.State==ActivityState.Proposed);
            var baseline=s.Project.Find(14).Local;
            Require(link.Pending(ticket.Id) && s.Project.Find(13).Local.M41==.25f,"Unapproved proposal already applied.");
            host.Dock.Show("agents","project");
            host.Dock.Float("agents");
            await Flush();
            host.Agents.Refresh();
            var pane=host.Agents.Root;
            var list=pane.GetVisualDescendants().OfType<ListBox>().Single();
            void SelectTicket()
            {
                list.SelectedItem=list.Items.OfType<ActivityItem>().Single(x=>x.Id==ticket.Id);
            }
            SelectTicket();
            Click(pane,"Mark reviewed");
            Require(link.Pending(ticket.Id) && activity.Review(true).Pending==1 && activity.Review(true).Issues>0,
                "Review silently approved a decision or resolved an error.");
            await Flush();
            StudioWindow.Capture(pane,At("Review.png"));
            SelectTicket();
            Click(pane,"Apply proposal");
            Require(!link.Pending(ticket.Id) && s.Project.Find(13).Local.M41==.5f && s.Project.Find(14).Local.M41==-1f,
                "Approval did not apply both reviewed changes.");
            await Flush();
            SelectTicket();
            Click(pane,"Undo change");
            Require(s.Project.Find(13).Local.M41==.25f && s.Project.Find(14).Local==baseline && !s.Dirty,"Review undo was incomplete.");
            Send("Reviewed");
            await Wait("Cancel");
            async Task<ActivityItem> Stage()
            {
                await Until(()=>activity.Entries().Any(x=>x.Live && x.Title=="Export Windows player" && x.Completed>=2),
                    "Missing export stage.",50);
                return activity.Entries().First(x=>x.Live && x.Title=="Export Windows player" && x.Completed>=2);
            }
            var cancel=await Stage();
            Require(cancel.Parent!=null && cancel.Actor==link.Actor,"Detached export job.");
            link.CancelActivity(cancel.Parent!.Value);
            await WaitStopped(cancel);
            async Task WaitStopped(ActivityItem target)
            {
                await Until(()=>!activity.Entries().Any(x=>x.Live && (x.Id==target.Id || x.Id==target.Parent)),
                    "Cancellation did not settle.",45);
                var outcome=activity.Entries().Single(x=>x.Id==target.Id);
                Require(outcome.State is ActivityState.Cancelled or ActivityState.Failed &&
                    !Path.Exists(target.Target),"Cancelled export left a published result.");
                Save("Cancellation"+target.Id,outcome);
            }
            Send("Cancelled");
            await Wait("Success");
            var valid=activity.Entries().First(x=>x.Title=="studio_export_game");
            Require(valid.State==ActivityState.Saved && valid.Target!.StartsWith("Builds/"),"Export receipt missing.");
            host.Agents.Manage();
            await Flush();
            var dialog=host.Agents.Management!;
            StudioWindow.Capture((Control)dialog.Content!,At("Controls.png"));
            Send("RevokeReady");
            var revoke=await Stage();
            link.Revoke(AgentAccess.Export);
            link.Revoke(AgentAccess.EditorSource);
            link.Revoke(AgentAccess.Scene);
            await WaitStopped(revoke);
            Send("Revoked");
            await Wait("Pause");
            Click(dialog,"Pause new requests");
            Require(link.Describe().Paused,"Could not pause.");
            Send("Paused");
            await Wait("Resume");
            Click(dialog,"Resume");
            Require(!link.Describe().Paused,"Could not resume.");
            s.Select(13);
            await Flush();
            Box().Focus();
            Box().Text="12e-";
            Require(s.Edits.Pending==1,"Missing pending shutdown draft.");
            var samples=new List<double>();
            long last=Stopwatch.GetTimestamp();
            int publications=activity.Publications;
            long allocated=GC.GetTotalAllocatedBytes();
            Send("Resumed");
            while (!File.Exists(At("Finish.ready")))
            {
                await Task.Delay(10);
                long now=Stopwatch.GetTimestamp();
                samples.Add(Stopwatch.GetElapsedTime(last,now).TotalMilliseconds);
                last=now;
                if (samples.Count>3000) throw new TimeoutException("Activity read load.");
            }
            var summary=activity.Review(true);
            var journal=activity.Entries().Where(x=>x.Actor==link.Actor).ToArray();
            var recent=summary.Entries.Where(x=>x.Actor==link.Actor).ToArray();
            var counts=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(At("Counts.json")));
            Require(journal.Any(x=>x.Title=="scene_status" && x.Repeats>=256) && journal.Length<200,
                "Read traffic displaced significant activity.");
            Require(journal.Any(x=>x.State==ActivityState.Denied) && journal.Any(x=>x.Receipt is {Details.Length:>0}) &&
                journal.Any(x=>x.State==ActivityState.Applied) && journal.Any(x=>x.State==ActivityState.Cancelled) &&
                !JsonSerializer.Serialize(journal,Json).Contains("secret payload"),"Outcomes or privacy mismatch.");
            Require(counts.GetProperty("changes").GetInt32()==recent.Count(x=>x.State is ActivityState.Applied or ActivityState.Saved) &&
                counts.GetProperty("issues").GetInt32()==recent.Count(x=>x.Issue) &&
                counts.GetProperty("completed").GetInt32()==recent.Count(x=>x.State==ActivityState.Completed) &&
                counts.GetProperty("pending").GetInt32()==recent.Count(x=>x.Live || x.State==ActivityState.Proposed),"Return counts differ.");
            Save("ReadLoad",new{reads=256,updates=activity.Publications-publications,elapsedIntervals=samples,
                allocatedBytes=GC.GetTotalAllocatedBytes()-allocated,workingSet=Environment.WorkingSet});
            Save("Journal",journal);
            StudioWindow.Capture(pane,At("Activity.png"));
            Require(link.OwnsWorkspace,"Lost private view before disconnect.");
            Click(dialog,"Disconnect");
            Require(!link.OwnsWorkspace && !link.Describe().Connected && s.Edits.Pending==1 && Box().Text=="12e-" &&
                activity.Entries().Any(x=>x.Title=="MCP disconnected"),"Disconnect affected local work.");
            Send("Closed");
        }
        catch (Exception e)
        {
            File.WriteAllText(At("Failure.txt"),e.ToString());
            throw;
        }
    }
}
