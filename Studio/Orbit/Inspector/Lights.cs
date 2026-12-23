using Avalonia.Automation;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class InspectorPane
{
    private LightProfile lightProfile;

    private Control LampColor()
    {
        var property=new Property(PropertyKind.LampColor);
        var field=Field(property,"Light color in sRGB or kelvin");
        var chip=Surface(new Panel(),Inset,0,3);
        var picker=LightTint.Picker("Light color",chip,()=>
        {
            var id=Target;
            var expected=stamp;
            return text=>s.Try(()=>
            {
                if (Target!=id || stamp!=expected || s.Tools.Status().Revision!=expected)
                    throw new InvalidOperationException("The lamp changed. Reopen its color menu.");
                var edit=s.Edits.Bind(Id,items,property);
                if (s.Edits.PendingField(edit)) throw new InvalidOperationException("Accept or discard the pending lamp color first.");
                s.Edits.Propose(edit,text);
                s.Edits.Commit(edit);
            });
        });
        void Bind()
        {
            var value=items[0].Light!.Intensity;
            chip.Background=new SolidColorBrush(LightTint.Swatch(value));
            field.IsEnabled=picker.IsEnabled=LightTint.Candela(value)>0;
        }
        Bind();
        current.Rebind.Add(Bind);
        var row=Across("Auto,*",picker,field);
        row.ColumnSpacing=5;
        row.Hint("Enter #RRGGBB or a temperature such as 3200 K. Peak candela stays fixed. Set Peak cd above zero to choose a color.");
        return row;
    }

    private void LightSection()
    {
        Section(lightProfile.IsSpot ? "Spotlight" : "Point Light","light",body=>
        {
            var shape=new ComboBox {ItemsSource=new[] {"Point","Spot"},FontSize=13,MinHeight=27,Padding=new(6,2),
                HorizontalAlignment=HorizontalAlignment.Stretch};
            shape.Hint("The spotlight aims along local −Z. Intensity is peak candela inside the inner cone.");
            AutomationProperties.SetName(shape,"Light shape");
            var track=new CheckBox {Content="Track motion",FontSize=13,Padding=new(0),MinHeight=25};
            track.Hint("Keep indirect lighting history for a moving lamp. Leave off for a static light.");
            AutomationProperties.SetName(track,"Track motion");
            bool changing=false;
            void BindProfile()
            {
                changing=true;
                try
                {
                    shape.SelectedIndex=lightProfile.IsSpot ? 1 : 0;
                    track.IsChecked=lightProfile.Moving!=0;
                }
                finally {changing=false;}
            }
            BindProfile();
            current.Rebind.Add(BindProfile);
            void Update(LightProfile profile)
            {
                if (changing || profile==lightProfile) return;
                s.Try(()=>s.Edit((tools,_)=>tools.SetLampProfile(stamp,Target,profile)));
                BindProfile();
            }
            shape.SelectionChanged+=(_,_)=>Update((shape.SelectedIndex==1 ? LightProfile.Spot : default)
                with {Moving=lightProfile.Moving});
            track.Click+=(_,_)=>Update(lightProfile with {Moving=track.IsChecked==true ? 1u : 0u});
            Line(body,"Shape",shape);
            Line(body,"Color",LampColor());
            Line(body,"Peak cd",Field(new(PropertyKind.Candela),"Peak luminous intensity in candela"));
            VectorLine(body,"Linear RGB",PropertyKind.Intensity);
            Line(body,"Range",Field(new(PropertyKind.Range),"Range"));
            Line(body,"Radius",Field(new(PropertyKind.Radius),"Radius"));
            if (lightProfile.IsSpot)
            {
                Line(body,"Inner (°)",Field(new(PropertyKind.SpotInner),"Inner half angle, degrees"));
                Line(body,"Outer (°)",Field(new(PropertyKind.SpotOuter),"Outer half angle, degrees"));
                var aim=ActionButton("Aim at surface",()=>s.Try(()=>s.AimSpotlight?.Invoke(Target,stamp)),
                    "Aim local −Z at a visible surface in Scene or Game. Scene takes priority when both are open.");
                AutomationProperties.SetName(aim,"Aim at surface");
                aim.HorizontalAlignment=HorizontalAlignment.Stretch;
                Line(body,"Target",aim);
            }
            Line(body,"Lighting",track);
        },"Light");
    }
}
