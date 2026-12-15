using Cosmic.Tools;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.Studio;

public partial class Shell
{
    // A scaled mesh or a child needs a separate, unscaled physical root.
    // Preview the same pivot matrix that will be sent to the scene command.
    private sealed class BodyPivot
    {
        private readonly Shell owner;
        private readonly SceneObject original;
        private readonly ComboBox axes;
        private readonly InspectorValue[] offset;

        internal BodyPivot(Shell owner,StackPanel panel,SceneObject item,Action apply)
        {
            this.owner=owner;
            original=item;
            var hint=owner.Label(item.Parent==0 ?
                "Create a rigid root. This branch keeps its size and world pose." :
                "This branch will leave parent #"+Number(item.Parent)+" and follow a new rigid root. Its world pose stays the same.");
            hint.TextWrapping=TextWrapping.Wrap;
            hint.Margin=new(0,0,0,6);
            panel.Children.Add(hint);
            bool oriented=Rotation(item.World,out _);
            axes=Menu(oriented ? [new(0,"World axes"),new(1,"Object axes")] : [new(0,"World axes")],
                oriented ? 1UL : 0UL);
            axes.ToolTip=oriented ? "Choose the body’s initial orientation." :
                "The visual has shear. Its full transform stays on the child.";
            owner.Row(panel,"Align to",axes);
            offset=owner.Triple(panel,"Offset",Vector3.Zero,apply);
            foreach (var cell in offset) cell.ToolTip="Pivot offset in metres along the chosen axes";
        }

        private static bool Rotation(Matrix4x4 world, out Quaternion orientation)
        {
            if (Matrix4x4.Decompose(world,out _,out var q,out _) &&
                q.LengthSquared() is >.9f and <1.1f)
            {
                orientation=Quaternion.Normalize(q);
                return true;
            }
            orientation=Quaternion.Identity;
            return false;
        }

        internal void PlaceCenter(Vector3 value)
        {
            for (int i=0;i<3;i++) offset[i].Propose(value[i].ToString("R",Inv));
        }

        internal Matrix4x4 Frame(Matrix4x4 world)
        {
            var pivot=Matrix4x4.Identity;
            if (axes.SelectedItem is Choice { Id:1 })
            {
                if (!Rotation(world,out var q))
                    throw new ArgumentException("The visual changed. Choose world axes before creating its root.");
                pivot=Matrix4x4.CreateFromQuaternion(q);
            }
            pivot.Translation=world.Translation;
            return pivot;
        }

        private Matrix4x4 Placement(Matrix4x4 world)
        {
            var pivot=Frame(world);
            var p=pivot.Translation+Vector3.TransformNormal(Parse(offset,Vector3.Zero),pivot);
            if (!(MathF.Abs(p.X)<=100000 && MathF.Abs(p.Y)<=100000 && MathF.Abs(p.Z)<=100000))
                throw new ArgumentException("Move the pivot within 100,000 metres of the origin on each axis");
            pivot.Translation=p;
            return pivot;
        }

        internal bool Preview(ref Matrix4x4 world)
        {
            try { world=Placement(world); return true; }
            catch (ArgumentException) { return false; }
        }

        internal Proposal Prepare(SceneObject latest,BodyDefinition definition)
        {
            if (owner.general?.PosePending==true)
                throw new InvalidOperationException("Apply or revert the transform before creating the physics root.");
            string name=string.IsNullOrWhiteSpace(latest.Name) || latest.Name.Length>255 ?
                "Body "+Number(latest.Id) : latest.Name+" body";
            var pivot=Placement(latest.World);
            string? conflict=null;
            if (original.Parent!=latest.Parent || original.World!=latest.World || original.Local!=latest.Local)
            {
                static string Parent(ulong id)=>id==0 ? "scene root" : "#"+Number(id);
                conflict="Previous parent   "+Parent(original.Parent)+"\nCurrent parent   "+Parent(latest.Parent)+
                    "\nCurrent position   "+Triplet(latest.World.Translation)+
                    "\n\nThe branch will leave its current parent and keep its latest world pose."+
                    "\nNew physics root   "+Triplet(pivot.Translation);
            }
            return new(token=>owner.tools.WrapBody(token,latest.Id,name,pivot,definition),conflict,CreatesRoot:true);
        }
    }
}
