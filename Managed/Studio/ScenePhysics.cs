using Cosmic.Tools;
using System.Numerics;
using System.Windows;

namespace Cosmic.Studio;

public partial class Shell
{
    private PhysicsForm? physicsForm;
    internal bool PhysicsPanelOpen=>physicsForm!=null;
    internal bool PhysicsPending=>physicsForm?.Changed==true;

    private void CheckPhysicsEditor()
    {
        if (closed || Preparing || filePending || reloadPending || draftReview || gesture!=null || project.State.Playing)
            throw new InvalidOperationException("Finish the current operation and return to edit mode");
    }

    private void OpenPhysics() => Act(()=>
    {
        using var form=BeginPhysicsForm();
        var dialog=Popup(form,"Scene physics",690,610,true);
        dialog.ShowDialog();
    });

    internal PhysicsForm BeginPhysicsForm()
    {
        Dispatcher.VerifyAccess();
        if (physicsForm!=null) throw new InvalidOperationException("Scene physics is already open");
        PhysicsSettings? current;
        lock (tools.Commands)
        {
            CheckPhysicsEditor();
            current=project.GetScenePhysics(project.State.Revision);
        }
        return physicsForm=new(this,caption,current);
    }

    internal void EndPhysicsForm(PhysicsForm form)
    {
        Dispatcher.VerifyAccess();
        if (physicsForm==form) physicsForm=null;
    }

    // Merge values independently. Releasing ownership and restoring
    // defaults deliberately affect the whole block. A concurrent change
    // to either action requires explicit review.
    private static PhysicsSettings? MergeSettings(PhysicsSettings? before,PhysicsSettings? current,
        PhysicsSettings? draft,bool all,ReviewFields review)
    {
        if (draft==current || current==before) return draft;
        if (!all && before==draft) return current;
        if (draft is not { } next)
        {
            review.Add("Solver settings","Changed in the scene","Remove saved values");
            return null;
        }
        if (current is not { } live)
        {
            review.Add("Solver settings","Game configuration","Use saved values");
            return next;
        }
        var basis=before ?? new PhysicsSettings();
        T Member<T>(string label,T a,T b,T c) where T:IEquatable<T> =>
            !all && a.Equals(c) ? b : review.Changed(label,a,b,c);
        var gravity=live.Gravity;
        for (int i=0;i<3;++i)
            gravity[i]=Member("Gravity "+"XYZ"[i],basis.Gravity[i],live.Gravity[i],next.Gravity[i]);
        return new PhysicsSettings
        {
            Gravity=gravity,
            Workers=Member("Workers",basis.Workers,live.Workers,next.Workers),
            Substeps=Member("Substeps",basis.Substeps,live.Substeps,next.Substeps),
            MaxPairs=Member("Body pairs",basis.MaxPairs,live.MaxPairs,next.MaxPairs),
            MaxConstraints=Member("Contact constraints",basis.MaxConstraints,live.MaxConstraints,next.MaxConstraints),
            MaxContactEvents=Member("Contact events",basis.MaxContactEvents,live.MaxContactEvents,next.MaxContactEvents),
            MaxCommands=Member("Commands",basis.MaxCommands,live.MaxCommands,next.MaxCommands),
            ScratchBytes=Member("Scratch bytes",basis.ScratchBytes,live.ScratchBytes,next.ScratchBytes)
        };
    }

    internal bool ApplyPhysicsForm(PhysicsForm form,PhysicsSettings? draft)
    {
        Dispatcher.VerifyAccess();
        if (physicsForm!=form) throw new InvalidOperationException("Reopen scene physics");
        var version=form.Version;
        var review=new ReviewFields();
        PhysicsSettings? result;
        Snapshot current;
        lock (tools.Commands)
        {
            CheckPhysicsEditor();
            current=tools.Status();
            var active=project.GetScenePhysics(project.State.Revision);
            result=MergeSettings(form.Initial,active,draft,form.ResetAll,review);
        }

        if (review.Summary is { } conflicts)
        {
            bool accepted;
            draftReview=true;
            try
            {
                string message="Physics settings changed while you were editing.\n\n"+conflicts+
                    "\n\nReplace the current values with your draft?";
                accepted=ConfirmReplacement?.Invoke(message) ??
                    MessageBox.Show(Window.GetWindow(form),message,"Review concurrent edit",
                        MessageBoxButton.YesNo,MessageBoxImage.Warning,MessageBoxResult.No)==MessageBoxResult.Yes;
            }
            finally { draftReview=false; }
            if (!accepted) return false;
        }

        // A modal review pumps the dispatcher. Check the draft, current
        // edit mode and the approved scene revision again at publication.
        lock (tools.Commands)
        {
            CheckPhysicsEditor();
            if (physicsForm!=form || version!=form.Version)
                throw new InvalidOperationException("The draft changed. Review it again.");
            tools.SetSettings(current.Revision,result);
            if (project.State!=state) RefreshScene(false);
        }
        Note("Physics",result.HasValue ? "Applied scene settings" : "Released scene settings to the game");
        return true;
    }
}
