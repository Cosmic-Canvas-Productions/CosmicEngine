using Cosmic.Tools;
using System.Numerics;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;

namespace Cosmic.Studio;

public partial class Shell
{
    private BodyEditor? bodyEditor;
    private Button? bodyButton;
    private TextBlock? liveBody, liveSpeed, liveSpin;

    private void OfferBody()
    {
        if (bodyButton==null || inspected==null) return;
        var item=inspected;
        bool direct=item.CanHostBody;
        bodyButton.Content=direct ? "+ Rigid body" : "+ Physics root";
        bodyButton.ToolTip=direct ? "Set up a collider and motion. Apply to add the component." :
            "Place this branch under a new rigid root, preserving its world pose and object IDs.";
    }

    private void StartBody() => Act(() =>
    {
        if (state.Playing || InspectorPending || bodyEditor!=null || inspected is not { } item) return;
        bindingInspector=true;
        try { bodyEditor=new(this,item); }
        finally { bindingInspector=false; }
        UpdateDraft(true);
        PreviewBody();
        bodyEditor.Reveal();
    });

    private void ShowMotion(SceneObject item)
    {
        if (!project.TryReadBody(state.Revision,item.Id,out var pose)) return;
        var panel=Section("Rigid body","\uE916");
        if (item.Body is { } definition)
        {
            Row(panel,"Motion",Label(definition.Motion+"   ·   "+ContactMode(definition.Flags),12,false));
            Row(panel,"Collider",Label(Dimensions(definition.Shape),12,false));
        }
        else Row(panel,"Source",Label("C# behaviour",12,false));
        Row(panel,"State",liveBody=Label("",12,false));
        Row(panel,"m/s",liveSpeed=Label("",12,false));
        Row(panel,"rad/s",liveSpin=Label("",12,false));
        RefreshMotion(in pose);
    }

    private void RefreshMotion(in BodyPose pose)
    {
        if (liveBody==null) return;
        static void Set(TextBlock target,string text)
        {
            if (target.Text==text) return;
            target.Text=text;
            target.ToolTip=text;
        }
        Set(liveBody,pose.Suspended ? "Suspended" : pose.Active ? "Active" : "Inactive");
        Set(liveSpeed!,Triplet(pose.LinearVelocity));
        Set(liveSpin!,Triplet(pose.AngularVelocity));
    }

    // One section holds a local edit until Apply. Only its immutable
    // initial values and object ID are needed across remote revisions.
    private sealed class BodyEditor
    {
        private readonly Shell owner;
        private readonly StackPanel panel, dynamicFields, boxFields, roundFields, capsuleFields, advanced;
        private readonly ComboBox motion, shape, layer;
        private readonly InspectorValue[] box, linear, spin;
        private readonly InspectorValue radius, length, mass, friction, bounce, gravity, drag, angularDrag;
        private readonly ToggleButton[] mask=new ToggleButton[8];
        private readonly ToggleButton sensor, continuous, awake, locked, suspended;
        private readonly InspectorSection form;
        private readonly BodyDefinition basis;
        private readonly bool adding;
        private readonly BodyPivot? pivot;
        private bool expanded;
        internal ulong Id { get; }

        internal BodyEditor(Shell owner,SceneObject item)
        {
            this.owner=owner;
            Id=item.Id;
            adding=item.Body==null;
            basis=item.Body??BodyDefinition.Dynamic(Collider.Box(new(.5f)));
            bool wrap=adding && !item.CanHostBody;
            panel=owner.Section(wrap ? "New physics root" : adding ? "New rigid body" : "Rigid body","\uE916");
            form=new(wrap ? "Physics root" : "Rigid body",panel,Changed,Prepare);
            if (wrap) pivot=new(owner,panel,item,Apply);
            motion=Menu([new(0,"Static"),new(1,"Kinematic"),new(2,"Dynamic")],(uint)basis.Motion);
            motion.ToolTip="Static stays fixed. Scripts move kinematic bodies. Forces move dynamic bodies.";
            owner.Row(panel,"Motion",motion);
            shape=Menu([new(1,"Box"),new(2,"Sphere"),new(3,"Capsule")],(uint)basis.Shape.Type);
            owner.Row(panel,"Collider",shape);
            var s=basis.Shape.Size;
            boxFields=Group(panel);
            box=owner.Triple(boxFields,"Half size",basis.Shape.Type==ColliderKind.Box ? s : new(s.X),Apply);
            var initialBox=basis.Shape.Type==ColliderKind.Box ? s : new Vector3(s.X);
            for (int i=0;i<3;i++) box[i].Reset(initialBox[i].ToString("R",Inv));
            boxFields.ToolTip="Half extents in metres, along local X, Y and Z";
            string placement=wrap ? " Center the new pivot on these meshes." : " Keep the existing pivot.";
            Buttons(boxFields,ButtonFor("Fit mesh",()=>Fit(false),"Use this object's mesh."+placement),
                ButtonFor("Fit branch",()=>Fit(true),"Include this object's children."+placement));
            roundFields=Group(panel);
            radius=Field(roundFields,"Radius",s.X,"Sphere or capsule radius in metres");
            capsuleFields=Group(panel);
            length=Field(capsuleFields,"Half length",basis.Shape.Type==ColliderKind.Capsule ? s.Y : .5f,
                "Half the cylinder length along local Y, in metres. The two caps extend beyond it.");

            dynamicFields=Group(panel);
            mass=Field(dynamicFields,"Mass (kg)",basis.Motion==BodyMotion.Dynamic ? basis.Mass : 1,
                "Mass in kilograms, from 0.001 to 1,000,000");
            friction=Field(panel,"Friction",basis.Friction,"Coefficient of friction, from 0 to 10");
            bounce=Field(panel,"Bounce",basis.Restitution,"Restitution, from 0 to 1");

            var modes=Grid(panel,2);
            sensor=Option(modes,"Sensor","Report contact events without a collision response",BodyFlags.Sensor);
            continuous=Option(modes,"Continuous","Cast a moving solid between ticks to reduce tunnelling",BodyFlags.Continuous);
            awake=Option(modes,"Keep awake","Keep an idle dynamic body active",BodyFlags.NeverSleep);
            locked=Option(modes,"Lock rotation","Prevent rotation. Initial spin is cleared on Apply.",BodyFlags.LockRotation);

            suspended=Option(panel,"Start suspended",
                "Keep the object visible without collisions or simulation until a script calls Resume. Apply clears both velocities.",
                BodyFlags.StartSuspended);

            layer=Menu(Enumerable.Range(0,8).Select(i=>new Choice((ulong)i,"Layer "+i)),basis.Layer);
            owner.Row(panel,"Layer",layer);
            var filters=new UniformGrid { Rows=1, Columns=8, Margin=new(-1,0,-1,0) };
            for (int i=0;i<8;i++)
            {
                var bit=Option(filters,i.ToString(Inv),"Collide with layer "+i+" if the other mask also allows this layer");
                bit.IsChecked=(basis.Mask&(1u<<i))!=0;
                AutomationProperties.SetName(bit,"Collide with layer "+i);
                mask[i]=bit;
            }
            owner.Row(panel,"Mask",filters,48);

            advanced=new StackPanel();
            var toggle=new Button { Content="Velocity and damping   ▾", MinHeight=26,FontSize=12 };
            toggle.Click+=(_,_)=>Toggle();
            toggle.Margin=new(0,6,0,2);
            panel.Children.Add(toggle);
            panel.Children.Add(advanced);
            linear=owner.Triple(advanced,"m/s",basis.LinearVelocity,Apply);
            spin=owner.Triple(advanced,"rad/s",basis.AngularVelocity,Apply);
            gravity=Field(advanced,"Gravity",basis.GravityFactor,"Gravity multiplier from −100 to 100");
            drag=Field(advanced,"Linear drag",basis.LinearDamping,"Linear damping from 0 to 1");
            angularDrag=Field(advanced,"Spin drag",basis.AngularDamping,"Angular damping from 0 to 1");
            void Toggle()
            {
                expanded=!expanded;
                toggle.Content=expanded ? "Velocity and damping   ▴" : "Velocity and damping   ▾";
                advanced.Visibility=Show(expanded);
            }
            void Display()
            {
                var type=Shape;
                bool moving=Motion==BodyMotion.Dynamic;
                dynamicFields.Visibility=toggle.Visibility=Show(moving);
                advanced.Visibility=Show(moving && expanded);
                boxFields.Visibility=Show(type==ColliderKind.Box);
                roundFields.Visibility=Show(type!=ColliderKind.Box);
                capsuleFields.Visibility=Show(type==ColliderKind.Capsule);
                awake.Visibility=locked.Visibility=continuous.Visibility=Show(moving);
                continuous.IsEnabled=sensor.IsChecked!=true;
                bool launch=suspended.IsChecked!=true;
                foreach (var cell in linear) cell.IsEnabled=launch;
                foreach (var cell in spin) cell.IsEnabled=launch && locked.IsChecked!=true;
            }
            Display();
            motion.SelectionChanged+=(_,_)=>Display();
            shape.SelectionChanged+=(_,_)=>Display();
            sensor.Checked+=(_,_)=>{ continuous.IsChecked=false; Display(); };
            sensor.Unchecked+=(_,_)=>Display();
            locked.Checked+=(_,_)=>Display();
            locked.Unchecked+=(_,_)=>Display();
            suspended.Checked+=(_,_)=>Display();
            suspended.Unchecked+=(_,_)=>Display();

            var apply=ButtonFor(wrap ? "Create root" : adding ? "Add body" : "Apply body",Apply);
            if (adding) Buttons(panel,apply,ButtonFor("Cancel",Cancel));
            else
            {
                string expected=owner.stamp.Revision;
                Buttons(panel,apply,owner.RemoveControl("Remove",()=>
                    owner.Change(()=>owner.tools.SetBody(expected,Id,null),"Removed rigid body")));
            }
            owner.Register(form);
        }

        private static Visibility Show(bool show)=>show ? Visibility.Visible : Visibility.Collapsed;
        private static StackPanel Group(Panel parent)
        {
            var group=new StackPanel();
            parent.Children.Add(group);
            return group;
        }

        private static UniformGrid Grid(Panel parent,int columns)
        {
            var group=new UniformGrid { Columns=columns, Margin=new(-1,4,-1,3) };
            parent.Children.Add(group);
            return group;
        }

        private ToggleButton Option(Panel parent,string title,string hint,BodyFlags flag=0)
        {
            var control=new ToggleButton
            {
                Content=title,ToolTip=hint,IsChecked=(basis.Flags&flag)!=0,
                Style=(Style)owner.FindResource("Option"),Margin=new(1,2,1,1)
            };
            AutomationProperties.SetName(control,title);
            parent.Children.Add(control);
            return control;
        }

        internal void Reveal()
        {
            // The new section follows all of the existing components. Wait
            // for its first layout and ignore forms replaced in the meantime.
            panel.Dispatcher.InvokeAsync(() =>
            {
                if (!ReferenceEquals(owner.bodyEditor,this) || owner.closed ||
                    !panel.IsDescendantOf(owner.Properties)) return;
                owner.PropertiesScroll.ScrollToVerticalOffset(
                    Math.Max(0,panel.TranslatePoint(new Point(0,-12),owner.Properties).Y));
            },System.Windows.Threading.DispatcherPriority.Loaded);
        }

        private InspectorValue Field(Panel group,string title,float initial,string tip)
        {
            var field=new InspectorValue(title,Num(initial),Apply) { ToolTip=tip };
            owner.Row(group,title,field);
            return field;
        }

        private BodyMotion Motion => motion.SelectedItem is Choice choice ? (BodyMotion)choice.Id : basis.Motion;
        private ColliderKind Shape => shape.SelectedItem is Choice choice ? (ColliderKind)choice.Id : basis.Shape.Type;
        private uint Layer => layer.SelectedItem is Choice choice ? (uint)choice.Id : basis.Layer;
        private uint Mask
        {
            get
            {
                uint value=0;
                for (int i=0;i<mask.Length;i++) if (mask[i].IsChecked==true) value|=1u<<i;
                return value;
            }
        }
        private BodyFlags Flags
        {
            get
            {
                bool sensing=sensor.IsChecked==true;
                var flags=sensing ? BodyFlags.Sensor : BodyFlags.None;
                if (suspended.IsChecked==true) flags|=BodyFlags.StartSuspended;
                if (Motion!=BodyMotion.Dynamic) return flags;
                if (!sensing && continuous.IsChecked==true) flags|=BodyFlags.Continuous;
                if (awake.IsChecked==true) flags|=BodyFlags.NeverSleep;
                if (locked.IsChecked==true) flags|=BodyFlags.LockRotation;
                return flags;
            }
        }

        private static bool Edited(InspectorValue[] parts) =>
            parts[0].Modified || parts[1].Modified || parts[2].Modified;
        private static float Read(InspectorValue value,float original) => value.Modified ? Scalar(value.Text) : original;

        private bool Changed()
        {
            if (adding || Shape!=basis.Shape.Type || Motion!=basis.Motion ||
                Layer!=basis.Layer || Mask!=basis.Mask || Flags!=basis.Flags || friction.Modified || bounce.Modified)
                return true;
            if (Shape==ColliderKind.Box ? Edited(box) : radius.Modified || Shape==ColliderKind.Capsule && length.Modified)
                return true;
            return Motion==BodyMotion.Dynamic && (mass.Modified || gravity.Modified || drag.Modified ||
                angularDrag.Modified || suspended.IsChecked!=true &&
                    (Edited(linear) || locked.IsChecked!=true && Edited(spin)));
        }

        private Collider ReadCollider()
        {
            var size=basis.Shape.Size;
            return Shape switch
            {
                ColliderKind.Box=>Collider.Box(Parse(box,basis.Shape.Type==ColliderKind.Box ? size : new(size.X))),
                ColliderKind.Sphere=>Collider.Sphere(Read(radius,size.X)),
                ColliderKind.Capsule=>Collider.Capsule(Read(radius,size.X),
                    Read(length,basis.Shape.Type==ColliderKind.Capsule ? size.Y : .5f)),
                _=>throw new ArgumentException("Choose a collider")
            };
        }

        internal bool Preview(ref Matrix4x4 world,out Collider collider,out bool sensing)
        {
            sensing=sensor.IsChecked==true;
            // Editing a decimal point or exponent is a valid intermediate
            // operation. A draft can be incomplete until Apply.
            collider=default;
            if (pivot!=null && !pivot.Preview(ref world)) return false;
            try { collider=ReadCollider(); }
            catch (ArgumentException) { return false; }
            return true;
        }

        private BodyDefinition ReadBody()
        {
            var collider=ReadCollider();
            var value=Motion switch
            {
                BodyMotion.Static=>BodyDefinition.Static(collider),
                BodyMotion.Kinematic=>BodyDefinition.Kinematic(collider),
                BodyMotion.Dynamic=>BodyDefinition.Dynamic(collider,Read(mass,basis.Motion==BodyMotion.Dynamic ? basis.Mass : 1)),
                _=>throw new ArgumentException("Choose a motion type")
            };
            bool moving=Motion==BodyMotion.Dynamic;
            bool launch=moving && suspended.IsChecked!=true;
            return value with
            {
                Layer=Layer, Mask=Mask, Flags=Flags,
                Friction=Read(friction,basis.Friction), Restitution=Read(bounce,basis.Restitution),
                LinearVelocity=launch ? Parse(linear,basis.LinearVelocity) : Vector3.Zero,
                AngularVelocity=launch && locked.IsChecked!=true ? Parse(spin,basis.AngularVelocity) : Vector3.Zero,
                LinearDamping=moving ? Read(drag,basis.LinearDamping) : basis.LinearDamping,
                AngularDamping=moving ? Read(angularDrag,basis.AngularDamping) : basis.AngularDamping,
                GravityFactor=moving ? Read(gravity,basis.GravityFactor) : basis.GravityFactor
            };
        }

        private readonly record struct Fitted(Revision Stamp,bool Branch,BoxFit Box);
        private Fitted? fitted;

        private MeasuredBox Measure(SceneObject item,Revision stamp,bool branch)
        {
            var frame=pivot?.Frame(item.World)??item.World;
            return owner.project.FitBox(stamp,Id,branch,frame,pivot!=null);
        }

        private void Fit(bool branch)=>owner.Act(()=>
        {
            if (owner.closed || owner.draftReview || !ReferenceEquals(owner.bodyEditor,this)) return;
            if (owner.general?.PosePending==true)
                throw new InvalidOperationException("Apply or revert the transform before fitting the box.");
            Revision stamp;
            MeasuredBox measurement;
            lock (owner.tools.Commands)
            {
                var current=owner.project.State;
                if (current.Playing) throw new InvalidOperationException("Stop play before fitting the box.");
                stamp=current.Revision;
                var latest=owner.project.Find(Id);
                measurement=Measure(latest,stamp,branch);
            }
            if (!measurement.Bounds.HasGeometry)
                throw new InvalidOperationException(branch ? "There are no meshes in this branch." :
                    "This object has no mesh. Try Fit branch to include its children.");
            if (measurement.Fit is not { } boxFit)
                throw new InvalidOperationException("The box would exceed the physics size or position limits.");

            // This changes only the preview. Commit through the same
            // conflict checks and history entry as a manual body edit.
            owner.bindingInspector=true;
            try
            {
                fitted=new(stamp,branch,boxFit);
                for (int i=0;i<3;i++) box[i].Propose(boxFit.HalfExtents[i].ToString("R",Inv));
                pivot?.PlaceCenter(boxFit.Offset);
            }
            finally { owner.bindingInspector=false; }
            ++owner.inputVersion;
            owner.UpdateDraft(true);
            owner.PreviewBody();
            owner.Note("Physics","Box fit   ·   "+Number(measurement.Bounds.MeshCount)+" mesh instances   ·   "+
                Triplet(boxFit.HalfExtents*2)+" m");
        });

        private void VerifyFit(SceneObject item,Collider shape)
        {
            if (shape.Type!=ColliderKind.Box || fitted is not { } proposal ||
                shape.Size!=proposal.Box.HalfExtents) return;
            var stamp=owner.project.State.Revision;
            if (stamp==proposal.Stamp) return;
            var next=Measure(item,stamp,proposal.Branch);
            if (next.Fit is not { } updated || updated.HalfExtents!=proposal.Box.HalfExtents ||
                updated.Offset!=proposal.Box.Offset)
                throw new InvalidOperationException("The visual bounds changed. Fit the box again or enter a new size.");
        }

        private void Cancel()
        {
            if (!ReferenceEquals(owner.bodyEditor,this) || owner.draftReview || !adding ||
                form.Applied || !owner.sections.Remove(form)) return;
            owner.bodyEditor=null;
            owner.Properties.Children.Remove((UIElement)panel.Parent);
            owner.UpdateDraft(true);
            owner.PreviewBody();
        }

        internal bool Pending=>form.Dirty;
        private void Apply()=>owner.ApplySection(form);
        private Proposal Prepare(SceneObject latest)
        {
            if (latest.Id!=Id || adding==latest.Body.HasValue)
                throw new InvalidOperationException(adding ?
                    "A body was added while editing. Discard this draft to inspect it." :
                    "The body was removed. Undo the removal or copy your values before discarding.");
            var next=ReadBody();
            VerifyFit(latest,next.Shape);
            if (pivot!=null) return pivot.Prepare(latest,next);
            if (adding && !latest.CanHostBody)
                throw new InvalidOperationException("The visual now needs a separate physics root. Restore its pose or copy your values before discarding.");
            var review=new ReviewFields();
            if (latest.Body is { } current) next=MergeBody(basis,current,next,review);
            return new(token=>owner.tools.SetBody(token,Id,next),review.Summary);
        }
    }
}
