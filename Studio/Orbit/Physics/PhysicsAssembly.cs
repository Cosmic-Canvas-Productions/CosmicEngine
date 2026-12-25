using System.Globalization;
using System.Numerics;

namespace Cosmic.Studio;

internal sealed partial class PhysicsForm
{
    // One live inspector per selected item. Switching rows retains unfinished
    // text, including an invalid intermediate value. Untouched rows keep the
    // original immutable shape, even in a compound with many mesh instances.
    private sealed class Editors<T>
    {
        private sealed class Draft(T value)
        {
            internal readonly T Value=value;
            internal PhysicsForm? Form;
            internal Func<T>? Read;
        }
        private readonly List<Draft> values=[];
        private readonly ComboBox selector=new() { MinHeight=26,FontSize=13,HorizontalAlignment=HorizontalAlignment.Stretch };
        private readonly Border details=new();
        private readonly Button add,remove;
        private readonly int maximum;
        private readonly Action changed;
        private readonly Func<PhysicsForm,T,Func<T>> build;
        private readonly Func<T,string> label;
        private bool updating;
        internal readonly StackPanel Root=Column();
        internal int Count=>values.Count;
        internal PhysicsForm? Current=>selector.SelectedIndex is >=0 and var i && i<values.Count ? values[i].Form : null;

        internal Editors(string noun,int limit,Func<T> create,Func<PhysicsForm,T,Func<T>> editor,
                         Func<T,string> title,Action dirty)
        {
            maximum=limit;
            build=editor;
            changed=dirty;
            label=title;
            add=ActionButton("Add "+noun,()=>Append(create()));
            remove=ActionButton("Remove",()=>
            {
                int i=selector.SelectedIndex;
                if (i<0 || i>=values.Count) return;
                values.RemoveAt(i);
                Refresh(Math.Min(i,values.Count-1));
                changed();
            });
            selector.SelectionChanged+=(_,_)=>{if (!updating) Show();};
            Root.Children.Add(Across("*,Auto,Auto",selector,add,remove));
            Root.Children.Add(details);
        }
        private void Show()
        {
            int index=selector.SelectedIndex;
            remove.IsEnabled=index>=0 && index<values.Count;
            if (!remove.IsEnabled) { details.Child=null;return; }
            var draft=values[index];
            if (draft.Form==null)
            {
                draft.Form=new PhysicsForm();
                draft.Read=build(draft.Form,draft.Value);
                draft.Form.Edited+=changed;
            }
            details.Child=draft.Form.Root;
        }
        private void Refresh(int index)
        {
            updating=true;
            selector.ItemsSource=values.Select((x,i)=>$"{i+1} · {label(x.Value)}").ToArray();
            selector.SelectedIndex=index;
            updating=false;
            add.IsEnabled=values.Count<maximum;
            Show();
        }
        internal void Reset(IEnumerable<T> items)
        {
            values.Clear();
            foreach (var item in items) values.Add(new(item));
            Refresh(values.Count==0 ? -1 : 0);
        }
        internal void Append(T value)
        {
            if (values.Count==maximum) throw new InvalidOperationException("The body has reached the item limit");
            values.Add(new(value));
            Refresh(values.Count-1);
            changed();
        }
        internal T[] ReadAll()
        {
            var result=new T[values.Count];
            for (int i=0;i<result.Length;++i)
            {
                var item=values[i];
                result[i]=item.Read==null || item.Form?.Changed!=true ? item.Value : item.Read();
            }
            return result;
        }
    }

    private PhysicsForm() { }
    private Editors<ColliderPart>? parts;
    private Editors<BodyJoint>? joints;
    private Collider? hull,surface;
    private TextBlock? geometrySummary;
    private readonly CharacterSource? directSource;
    private readonly AnimationClip[] fitClips=[];
    private const string ComponentSize="Part half size";
    private const string ComponentAxis="Axis · local";
    internal PhysicsForm? CurrentPart=>parts?.Current;
    internal PhysicsForm? CurrentJoint=>joints?.Current;
    internal void AddPart(ColliderPart value)=>parts!.Append(value);
    internal void AddJoint(BodyJoint value)=>joints!.Append(value);

    private static Func<ColliderPart> PartEditor(PhysicsForm ui,ColliderPart value)
    {
        var shape=value.Shape;
        bool primitive=shape.Type<=ColliderKind.Capsule;
        if (primitive)
        {
            ui.Select("Part type",["Box","Sphere","Capsule"],(int)shape.Type-1);
            var d=shape.Size;
            ui.Vector(ComponentSize,shape.Type==ColliderKind.Box ? d : new Vector3(d.X));
            ui.Scalar("Part radius",d.X);
            ui.Scalar("Part length / 2",shape.Type==ColliderKind.Capsule ? d.Y : .5f);
            void ShowShape()
            {
                int type=ui.Choices["Part type"].SelectedIndex;
                ui.rows[ComponentSize].IsVisible=type==0;
                ui.rows["Part radius"].IsVisible=type!=0;
                ui.rows["Part length / 2"].IsVisible=type==2;
            }
            ui.Edited+=ShowShape;
            ShowShape();
        }
        else ui.Root.Children.Add(Label(DescribeGeometry(shape),12,Muted));
        ui.Vector("Center · m",value.Position);
        var q=value.Rotation;
        ui.Add("Rotation XYZW",Across("*,*,*,*",new[]{q.X,q.Y,q.Z,q.W}
            .Select((v,i)=>ui.Input("Quat "+"XYZW"[i],v.ToString("R",Inv))).ToArray()));
        return ()=>
        {
            var rotation=new Quaternion(ui.Read("Quat X"),ui.Read("Quat Y"),ui.Read("Quat Z"),ui.Read("Quat W"));
            if (rotation.LengthSquared() is not (>=.999f and <=1.001f))
                throw new ArgumentException("Enter a unit quaternion for the part rotation.");
            var child=!primitive ? shape : ui.Choices["Part type"].SelectedIndex switch
            {
                0=>Collider.Box(new(ui.Triple(ComponentSize))),
                1=>Collider.Sphere(ui.Read("Part radius")),
                _=>Collider.Capsule(ui.Read("Part radius"),ui.Read("Part length / 2"))
            };
            return new(child,new(ui.Triple("Center · m")),rotation);
        };
    }

    private static Func<BodyJoint> JointEditor(PhysicsForm ui,BodyJoint value)
    {
        ui.Select("Joint type",["Hinge","Slider","Point","Fixed"],(int)value.Kind-1);
        ui.Add("Other ID · 0 world",ui.Input("Other",value.Other.ToString(Inv)));
        ui.Root.Children.Add(ui.Toggle("Collide connected",value.CollideConnected));
        ui.Vector("Pivot · local",value.Pivot);
        ui.Vector(ComponentAxis,value.Axis==Vector3.Zero ? Vector3.UnitY : value.Axis);
        bool hasLimits=value.Kind is JointKind.Hinge or JointKind.Slider;
        ui.Scalar("Minimum",hasLimits ? value.Minimum : -MathF.PI);
        ui.Scalar("Maximum",hasLimits ? value.Maximum : MathF.PI);
        ui.Scalar("Joint friction",value.Friction);
        var limits=Label("",12,Muted);
        limits.TextWrapping=TextWrapping.Wrap;
        ui.Root.Children.Add(limits);
        void ShowLimits()
        {
            int type=ui.Choices["Joint type"].SelectedIndex;
            foreach (var field in new[]{ComponentAxis,"Minimum","Maximum","Joint friction"})
                ui.rows[field].IsVisible=type is 0 or 1;
            limits.Text=type==0 ? "Unit axis · radians · torque in N m" : type==1 ?
                "Unit axis · metres · force in N" : "Pivot in metres relative to this body.";
        }
        ui.Edited+=ShowLimits;
        ShowLimits();
        return ()=>
        {
            if (!ulong.TryParse(ui.Inputs["Other"].Text,NumberStyles.None,Inv,out var other))
                throw new ArgumentException("Enter a body ID or zero for a world anchor.");
            var kind=(JointKind)(ui.Choices["Joint type"].SelectedIndex+1);
            var pivot=new Vector3(ui.Triple("Pivot · local"));
            bool collide=ui.Flag("Collide connected");
            if (kind is JointKind.Point or JointKind.Fixed) return new(kind,pivot,Other:other,CollideConnected:collide);
            var axis=new Vector3(ui.Triple(ComponentAxis));
            if (axis.LengthSquared() is not (>=.999f and <=1.001f))
                throw new ArgumentException("Enter a unit joint axis.");
            return new(kind,pivot,axis,ui.Read("Minimum"),ui.Read("Maximum"),ui.Read("Joint friction"),other,collide);
        };
    }

    private static string DescribeGeometry(Collider value)=>value.Type==ColliderKind.TriangleMesh ?
        $"{value.Vertices.Length:N0} vertices · {value.Indices.Length/3:N0} triangles · sampled wireframe" :
        $"{value.Vertices.Length:N0} hull source points · sampled outline";

    private void Geometry(BodyDefinition body,Action<bool,CollisionFitKind> bake)
    {
        if (body.Shape.Type==ColliderKind.ConvexHull) hull=body.Shape;
        if (body.Shape.Type==ColliderKind.TriangleMesh) surface=body.Shape;
        geometrySummary=Label("",12,Muted);
        geometrySummary.TextWrapping=TextWrapping.Wrap;
        Root.Children.Add(geometrySummary);
        parts=new("part",1024,()=>new(Collider.Box(new(.5f))),PartEditor,
            item=>item.Shape.Type.ToString(),Dirty);
        parts.Reset(body.Shape.Type==ColliderKind.Compound ? body.Shape.Parts : [new ColliderPart(body.Shape)]);
        Root.Children.Add(parts.Root);
        if (fitClips.Length!=0)
        {
            Select("Fit pose",["Rest",..fitClips.Select(c=>$"{c.Index} · {c.Name}")],0);
            Scalar("Seconds",0);
            Add("Box samples",Toggle("Use interval",false,"Enclose multiple discrete clip samples in a fitted box"));
            Scalar("End seconds",1);
            Count("Samples",16);
        }
        Select("Bake as",["Box per mesh","Hull per mesh","Convex hull","Triangle mesh"],0);
        void Build(bool descendants)=>bake(descendants,(CollisionFitKind)Choices["Bake as"].SelectedIndex);
        Add("Bake collision",Row(ActionButton("Mesh",()=>Build(false)),ActionButton("Branch",()=>Build(true))));
    }

    private void JointControls(BodyDefinition body)
    {
        joints=new("joint",256,()=>BodyJoint.Hinge(default,Vector3.UnitY),JointEditor,
            item=>item.Kind.ToString(),Dirty);
        joints.Reset(body.Joints);
        Root.Children.Add(joints.Root);
    }

    private void UpdateGeometry(ColliderKind kind,bool moving)
    {
        if (parts==null || joints==null || geometrySummary==null) return;
        parts.Root.IsVisible=kind==ColliderKind.Compound;
        joints.Root.IsVisible=moving || joints.Count!=0;
        geometrySummary.IsVisible=kind>ColliderKind.Capsule;
        geometrySummary.Text=kind switch
        {
            ColliderKind.Compound=>$"{parts.Count:N0} collision parts · local poses",
            ColliderKind.ConvexHull=>hull.HasValue ? DescribeGeometry(hull.Value) : "Bake a convex hull from the selected visual.",
            ColliderKind.TriangleMesh=>surface.HasValue ? DescribeGeometry(surface.Value)+" · static only" :
                "Bake a triangle mesh for a static body.",
            _=>""
        };
        if (Choices.TryGetValue("Fit pose",out var clips))
        {
            bool posed=clips.SelectedIndex>0;
            rows["Seconds"].IsVisible=posed;
            rows["Box samples"].IsVisible=posed;
            rows["End seconds"].IsVisible=posed && Flag("Use interval");
            rows["Samples"].IsVisible=posed && Flag("Use interval");
        }
    }

    internal (CollisionPose Sample,double? End,int Count) Pose(bool descendants)
    {
        if (!Choices.TryGetValue("Fit pose",out var clips) || clips.SelectedIndex<=0)
            return (CollisionPose.Rest,null,1);
        int clip=fitClips[clips.SelectedIndex-1].Index;
        if (!descendants && directSource?.ContainsClip(clip)!=true)
            throw new InvalidOperationException("This clip animates a child model. Fit the branch or choose a clip on this mesh.");
        var pose=new CollisionPose(clip,Read("Seconds"));
        return Flag("Use interval") ? (pose,Read("End seconds"),checked((int)Number("Samples"))) : (pose,null,1);
    }

    internal void Bake(Collider geometry)
    {
        switch (geometry.Type)
        {
            case ColliderKind.Compound: parts!.Reset(geometry.Parts); break;
            case ColliderKind.TriangleMesh: surface=geometry; break;
            case ColliderKind.ConvexHull: hull=geometry; break;
            default: throw new ArgumentException("Expected compound, hull or mesh.");
        }
        Choices["Shape"].SelectedIndex=(int)geometry.Type-1;
        Dirty();
    }

    private Collider Shape()=>Choices["Shape"].SelectedIndex switch
    {
        0=>Collider.Box(new(Triple("Half size · m"))),
        1=>Collider.Sphere(Read("Radius · m")),
        2=>Collider.Capsule(Read("Radius · m"),Read("Half length · m")),
        3 when parts!.Count>0=>Collider.Compound(parts.ReadAll()),
        3=>throw new ArgumentException("Add at least one collision part."),
        4 when hull.HasValue=>hull.Value,
        5 when surface.HasValue=>surface.Value,
        _=>throw new ArgumentException("Bake the selected shape from a visual mesh.")
    };
}
