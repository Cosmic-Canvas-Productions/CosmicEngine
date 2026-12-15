using Cosmic.Studio;
using System.IO;
using System.Numerics;
using System.Collections.Specialized;
using System.Text;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void VisibilityChecks()
    {
        var rng=new Random(2123);
        foreach (int length in new int[]{0,1,2,63,64,65,127,128,129,195,1023,8193,262144})
        {
            foreach (int mask in new int[]{0,1,2,3,7,64,257,1024,int.MaxValue})
            {
                var hits=new VisibleRanks(length);
                var inverse=new int[length];
                int count=0;
                for (int i=0;i<length;++i)
                {
                    if (mask==0 || rng.Next(mask)!=0) { inverse[i]=-1; continue; }
                    hits.Include(i);
                    inverse[i]=count++;
                }
                Require(hits.Complete().Count==count,"Incorrect result set size");
                for (int i=0;i<length;++i)
                {
                    int row=hits.IndexOf(i);
                    Require(row==inverse[i] && (row<0 || hits.At(row)==i),"Incorrect rank or inverse for filtered row");
                }
            }
        }
    }

    private static void OutlineChanges(string output)
    {
        VisibilityChecks();
        if (Directory.Exists(output)) throw new IOException("Use a new changes directory");
        Directory.CreateDirectory(output);
        string scene=Path.Combine(output,"Tree.scene.json");
        // Parents appear *after* children. The final top-level branch is
        // a chain and the first branch has many siblings at the same depth.
        const int n=8192,root=n/2;
        using (var stream=new StreamWriter(new FileStream(scene,FileMode.CreateNew),new UTF8Encoding(false)))
        {
            stream.Write("{\"cosmicScene\":1,\"lastId\":\""+n+"\",\"objects\":[");
            for (int i=1;i<=n;++i)
            {
                if (i!=1) stream.Write(',');
                int parent=i<root ? root : i==root || i==n ? 0 : i+1;
                stream.Write("{\"id\":\""+i+"\",\"parent\":\""+parent+
                    "\",\"name\":\"Entry "+i+"\",\"local\":[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]}");
            }
            stream.Write("]}");
        }
        using var project=new Project(scene);
        var original=Outline.Load(project);
        Require(original.RootCount==2 && original.GroupCount==n/2 && original.Order(n-1).Depth==n/2-1,
            "Incorrect depth-first traversal");
        var data=File.ReadAllBytes(scene);
        using var candidate=project.PrepareScene(project.State.Revision,data);
        var view=Outline.Prepare(candidate,default);
        for (int i=0;i<n;++i)
            Require(view.At(i)==original.At(i) && view.Order(i)==original.Order(i) && view.Rank(i)==original.Rank(i),
                "Pending scene outline differs");
        project.CommitScene(candidate);
        Require(!original.Refresh(project,Outline.Read(project)),"Reused a previous document's rows");
        view.Adopt(Outline.Read(project));
        var all=new Hierarchy(view,[],"");
        var collapsed=new Hierarchy(view,[root,n-1],"");
        Require(collapsed.Items.Count==3 && collapsed.Find(1)<0 && collapsed.Find(n-1)==2,"Invalid collapsed chain");
        Require(new Hierarchy(view,[root],"#1").Find(1)==0,"Explicit ID did not find a hidden child");
        Require(new Hierarchy(view,[],"#18446744073709551615").Items.Count==0,"Unknown ID matched a row");
        var numeric=new Hierarchy(view,[],"4096");
        Require(numeric.Items.Count==1 && numeric.Find(root)==0,"An ID and name produced duplicate results");
        var obsolete=new NameSearch(view,"Entry");
        obsolete.Cancel();
        Require(obsolete.Run()==null,"An obsolete search was published");
        int replaced=0;
        all.Items.CollectionChanged+=(_,change)=>
        {
            Require(change.Action==NotifyCollectionChangedAction.Replace,"Spurious list reset");
            ++replaced;
        };
        var first=all.Items[all.Find(1)];
        void Renumber()
        {
            Require(view.Refresh(project,Outline.Read(project)),"Lost a valid row update");
            foreach (int slot in view.Modified)
            {
                var node=view.At(slot);
                all.Items.Update(all.Find(node.Id));
            }
            view.Consumed();
        }
        project.Rename(project.State.Revision,1,"Visible \u03a9");
        Renumber();
        Require(replaced==1 && all.Items.Realized==1 && all.Items.IndexOf(first)<0 &&
            all.Items[all.Find(1)].Label=="Visible \u03a9","Bad cached label");
        project.Rename(project.State.Revision,2,"Not materialized");
        Renumber();
        Require(replaced==1 && all.Items.Realized==1,"Updated a hidden item eagerly");
        project.SetScripts(project.State.Revision,1,[128]);
        Renumber();
        Require(view.At(0).Scripts && replaced==2,"Attachment icon stayed stale");
        project.SetComponents(project.State.Revision,1,null,new(.95f),null);
        Renumber();
        Require(view.At(0).Camera && replaced==3,"Camera icon stayed stale");
        for (int i=0;i<2;++i) project.Undo(project.State.Revision);
        Renumber();
        Require(!view.At(0).Scripts && view.At(0).Flags==0,"Stale icons after undo");
        var visible=new Hierarchy(view,[],"visible \u03c9");
        Require(visible.Find(1)==0 && visible.Items.Count==1 && visible.Items[0].Label=="Visible \u03a9",
            "Rename did not update the search index");
        for(int i=0;i<2;++i) project.Redo(project.State.Revision);
        Renumber();

        var random=new Random(771);
        int changed=0;
        for(int pass=0;pass<96;++pass)
        {
            int length=pass==0 ? 64 : random.Next(1,65);
            for (int i=0;i<length;++i)
            {
                ulong id=(ulong)random.Next(1,n+1);
                project.Rename(project.State.Revision,id,$"Field \u03b1 {pass} / {i}");
            }
            changed+=length;
            Renumber();
            var fresh=Outline.Load(project);
            for(int i=0;i<n;++i)
                Require(fresh.At(i)==view.At(i) && fresh.Order(i)==view.Order(i) &&
                    fresh.Labels[i]==view.Labels[i],"Incremental hierarchy mismatch");
        }
        for (int i=0;i<65;++i) project.Rename(project.State.Revision,1,"Full "+i);
        Require(!view.Refresh(project,Outline.Read(project)),"Lost changes across ring wrap");
        view=Outline.Load(project);
        project.Transform(project.State.Revision,1,0,Matrix4x4.Identity);
        Require(!view.Refresh(project,Outline.Read(project)),"Reparent did not rebuild the tree");
        view=Outline.Load(project);
        project.Create(project.State.Revision,"Added");
        Require(!view.Refresh(project,Outline.Read(project)),"Insertion used an invalid slot index");
        view=Outline.Load(project);
        project.Undo(project.State.Revision);
        Require(!view.Refresh(project,Outline.Read(project)),"Removal used an invalid slot index");
        Console.WriteLine($"Outline compared {changed} label edits in 96 batches to full reads of {n} objects. Lazy updates, camera, scripts, undo, redo, new generations, structural changes, overflow and deep trees passed.");
    }
}
