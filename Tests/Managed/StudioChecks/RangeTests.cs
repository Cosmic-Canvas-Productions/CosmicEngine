using Cosmic.Studio;
using System.IO;
using System.Numerics;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Test membership against a completely independent scan after every
    // change. Include both forward parent links and out-of-order removals.
    private static void RangeChecks(string output)
    {
        if (Directory.Exists(output)) throw new IOException("Use a new changes directory");
        Directory.CreateDirectory(output);
        string file=Path.Combine(output,"Source.scene.json");
        WriteHierarchy(file,256);
        using var project=new Project(file);
        var index=Outline.Load(project);
        var random=new Random(703841);
        int delta=0,patches=0,labels=0,rebuilt=0,parents=0,realized=0;
        void Validate(string action,bool compareRows=false)
        {
            var version=Outline.Read(project);
            var prior=new Hierarchy(index,[],"");
            if (version.Outline==index.Version.Outline) return;
            bool reconcile=compareRows && prior.Prepare((int)project.State.Count);
            if (reconcile)
                for (int i=0;i<prior.Items.Count;i++) _=prior.Items[i];
            if (index.Refresh(project,version))
            {
                ++labels;
                index.Consumed();
                Require(prior.Uses(index),action+" changed slots during a metadata update");
            }
            else if (index.RefreshRange(project,version))
            {
                ++delta;
                Require(!prior.Uses(index),action+" retained a stale hierarchy");
            }
            else if (index.RefreshPatch(project,version))
            {
                ++patches;
                Require(!prior.Uses(index),action+" reused the view after a patch");
                if (reconcile)
                {
                    prior.Reconcile(true);
                    var current=new Hierarchy(Outline.Load(project),[],"");
                    Require(prior.Items.Count==current.Items.Count,action+" item count");
                    for (int i=0;i<prior.Items.Count;i++)
                    {
                        var row=prior.Items[i];
                        Require(row==current.Items[i] && prior.Find(row.Id)==i,action+" mismatched hierarchy row "+i);
                        ++realized;
                    }
                }
            }
            else
            {
                ++rebuilt;
                index=Outline.Load(project);
            }
            var expected=Outline.Load(project);
            Require(index.Objects.Count==expected.Objects.Count && index.GroupCount==expected.GroupCount &&
                index.RootCount==expected.RootCount && index.Version==expected.Version,action+" level counters");
            for (int i=0;i<index.Objects.Count;i++)
            {
                var wanted=expected.At(i);
                if (index.At(i)!=wanted || index.Objects[wanted.Id]!=wanted ||
                    index.Order(i)!=expected.Order(i) || index.Labels[i]!=expected.Labels[i] ||
                    index.Rank(i)!=expected.Rank(i) || index.Group(i)!=expected.Group(i))
                    throw new InvalidOperationException(action+" bad node, rank or group at "+i);
            }
        }

        int Edit(Outline live,int i)
        {
            ulong Id(int slot)=>live.At(slot).Id;
            ulong Any()=>Id(random.Next(live.Objects.Count));
            var state=project.State;
            var expected=state.Revision;
            int n=live.Objects.Count;
            int mode=random.Next(14);
            if (n<100 || (n<384 && mode<3))
            {
                ulong anchor=random.Next(3)==0 || n==0 ? 0 : Any();
                var group=new NewObject[random.Next(1,10)];
                for (int j=0;j<group.Length;j++)
                {
                    bool forward=j+1<group.Length && random.Next(3)!=0;
                    group[j]=forward ? new("R "+i,ParentIndex:random.Next(j+1,group.Length)) :
                        new("Top "+i,mode==0 && n!=0 ? Any() : anchor);
                }
                project.CreateBatch(expected,group);
            }
            else if (mode==3 && n<320) project.Duplicate(expected,Any());
            else if (mode==4 && state.CanUndo) project.Undo(expected);
            else if (mode==5 && state.CanRedo) project.Redo(expected);
            else if (mode==6) project.Rename(expected,Any(),"Moved Ω "+i);
            else if (mode==7) project.SetComponents(expected,Any(),null,new(1.0f),null);
            else if (mode>=8 && mode<=11 && n<448)
            {
                int slot=random.Next(n);
                ulong child=Id(slot);
                ulong to=random.Next(4)==0 ? 0 : Any();
                for (ulong probe=to;probe!=0;probe=live.Objects[probe].Parent)
                    if (probe==child) { to=0; break; }
                if (live.At(slot).Parent!=to) ++parents;
                project.Transform(expected,child,to,Matrix4x4.Identity);
            }
            else project.Erase(expected,Any());
            return mode;
        }
        for (int i=0;i<4096;i++)
        {
            int mode=Edit(index,i);
            Validate($"Pass {i} mode {mode}");
        }
        // Two creations in succession must not masquerade
        // as a one-row delta. A new scene also invalidates the slot map.
        project.Create(project.State.Revision,"One");
        project.Create(project.State.Revision,"Two");
        Require(!index.RefreshRange(project,Outline.Read(project)),"Reused a two-command range");
        Validate("Missed edits");
        using var fresh=project.PrepareScene(project.State.Revision,File.ReadAllBytes(file));
        project.CommitScene(fresh);
        Require(!index.RefreshRange(project,Outline.Read(project)),"Reused rows from a different document");
        Validate("Replace scene");
        Require(delta>2000 && parents>480 && labels>160 && patches>200 && rebuilt>0,"Insufficient structural coverage");
        int singles=patches,edits=4096;
        for (int group=0;group<256;group++)
        {
            int count=random.Next(2,34);
            for (int i=0;i<count;i++) Edit(i==0 ? index : Outline.Load(project),edits++);
            Validate("Group "+group,true);
        }
        Require(patches-singles>160 && realized>1000,"Too few combined changes or realized rows");
        // Exercise both history boundaries and the valid zero-row patch.
        var before=project.State;
        project.Create(before.Revision,"Temporary");
        project.Undo(project.State.Revision);
        int start=patches;
        Validate("Create followed by undo",true);
        Require(patches==start+1,"Canceled creation triggered a full scan");
        for (int j=0;j<129;j++) project.Rename(project.State.Revision,index.At(0).Id,"Beyond the log "+j);
        int scans=rebuilt;
        Validate("Overflow",true);
        Require(rebuilt==scans+1,"Outdated rows survived a history overflow");
        Console.WriteLine($"{edits} mixed edits. {delta} ranges, {parents} parent changes, {labels} metadata batches, {patches} patches, {rebuilt} full scans. All ranks, labels, parents, counts and {realized} realized rows agreed.");
    }
}
