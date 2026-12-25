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
        row.Hint("Enter #RRGGBB or a temperature such as 3200 K. Peak intensity stays fixed. Set a positive intensity to choose a color.");
        return row;
    }

    private void LightSection()
    {
        Section(lightProfile.IsDirectional ? "Directional Light" : lightProfile.IsSpot ? "Spotlight" :
            lightProfile.Shape==LightShape.Punctual ? "Point Light" : $"{lightProfile.Shape} Light","light",body=>
        {
            var shape=new ComboBox {ItemsSource=new[] {"Point","Spot","Directional","Rectangle","Sphere","Volume"},FontSize=13,MinHeight=27,Padding=new(6,2),
                HorizontalAlignment=HorizontalAlignment.Stretch};
            shape.Hint("Spot, directional and rectangle lights aim along local −Z. Object scale controls the dimensions of extended lights.");
            AutomationProperties.SetName(shape,"Light shape");
            var track=new CheckBox {Content="Track motion",FontSize=13,Padding=new(0),MinHeight=25};
            track.Hint("Keep indirect lighting history for a moving lamp. Leave off for a static light.");
            AutomationProperties.SetName(track,"Track motion");
            var decay=new ComboBox {ItemsSource=new[] {"Inverse square","Constant","Inverse linear","Inverse cubic"},
                FontSize=13,MinHeight=27,Padding=new(6,2),HorizontalAlignment=HorizontalAlignment.Stretch};
            AutomationProperties.SetName(decay,"Light falloff");
            var shadows=new CheckBox {Content="Cast shadows",FontSize=13,Padding=new(0),MinHeight=25};
            var enabled=new CheckBox {Content="Enabled",FontSize=13,Padding=new(0),MinHeight=25};
            bool changing=false;
            void BindProfile()
            {
                changing=true;
                try
                {
                    shape.SelectedIndex=lightProfile.IsDirectional ? 2 : lightProfile.IsSpot ? 1 :
                        lightProfile.Shape==LightShape.Punctual ? 0 : (int)lightProfile.Shape+2;
                    decay.SelectedIndex=lightProfile.Decay;
                    shadows.IsChecked=lightProfile.Shadows;
                    enabled.IsChecked=lightProfile.Enabled;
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
            shape.SelectionChanged+=(_,_)=>{ if (shape.SelectedIndex>=0) Update(lightProfile.SelectShape(shape.SelectedIndex)); };
            decay.SelectionChanged+=(_,_)=>{ if (decay.SelectedIndex>=0) Update(lightProfile with {Decay=decay.SelectedIndex}); };
            shadows.Click+=(_,_)=>Update(lightProfile with {Shadows=shadows.IsChecked==true});
            enabled.Click+=(_,_)=>Update(lightProfile with {Enabled=enabled.IsChecked==true});
            track.Click+=(_,_)=>Update(lightProfile with {Moving=track.IsChecked==true ? 1u : 0u});
            Line(body,"Light",enabled);
            Line(body,"Shape",shape);
            Line(body,"Visibility",shadows);
            Line(body,"Color",LampColor());
            Line(body,lightProfile.IsDirectional ? "Peak lux" : "Peak cd",Field(new(PropertyKind.Candela),
                lightProfile.IsDirectional ? "Peak illuminance in lux" : "Peak luminous intensity in candela"));
            VectorLine(body,"Linear RGB",PropertyKind.Intensity);
            if (!lightProfile.IsDirectional)
            {
                Line(body,"Falloff",decay);
                Line(body,"Range",Field(new(PropertyKind.Range),"Cutoff in metres. Zero leaves the light unbounded."));
                Line(body,"Radius",Field(new(PropertyKind.Radius),lightProfile.Shape==LightShape.Punctual ?
                    "Radius in metres. Zero gives an ideal point source." :
                    "Local radius or rectangle half-size. Scale the object to change individual axes."));
            }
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
