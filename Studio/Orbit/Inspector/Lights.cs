using Avalonia.Automation;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class InspectorPane
{
    private LightProfile lightProfile;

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
            VectorLine(body,"Intensity",PropertyKind.Intensity);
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
