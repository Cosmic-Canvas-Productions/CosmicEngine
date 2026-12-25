using Cosmic.Studio;
using Cosmic.UI;
using System.Xml.Linq;
using Component=Cosmic.UI.Component;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static void MarkupTests(string xml)
    {
        foreach (var eol in new[]{"\r\n","\n","\r"})
        {
            var custom=xml.Replace("id=\"title\" text=\"Instrument inventory\"","id='title' text  =  'Fish &amp; salt'").ReplaceLineEndings(eol);
            var original=new UiDocument(custom);
            Require(original.Text()==custom,"Source trivia.");
            var changed=original.Set("title",false,("text","Art 'A' & \"B\""));
            Require(changed==custom.Replace("Fish &amp; salt","Art &apos;A&apos; &amp; &quot;B&quot;"),"Unrelated tokens changed.");
            var text=new UiDocument(changed);
            var next=new UiDocument(text.Set("sun.name",false,("text","Star"),("font","Bold")));
            Require(next.Component.Style(next.Component.Index("sun.name")).Text=="Star","Override did not apply.");
            var moved=new UiDocument(next.Set("sun.stone",false,("x","7"),("y","6")));
            Require(moved.Component.Rule(moved.Component.Index("moon.stone")).X==0,"Instance leaked.");
            var template=new UiDocument(moved.Set("sun.stone",true,("x","14"),("y","15")));
            Require(template.Component.Rule(template.Component.Index("moon.stone")).X==14 &&
                template.Component.Rule(template.Component.Index("sun.stone")).X==7,"Override lost.");
            var added=new UiDocument(template.Insert("screen",false,new XElement("Panel",new XAttribute("id","banner"))));
            var movedTree=new UiDocument(added.Reparent("title",false,"banner"));
            var reordered=new UiDocument(movedTree.Reorder("banner",false,-1));
            Require(reordered.Component.Index("title")<reordered.Component.Index("inventory") &&
                reordered.Markup.Contains("One declaration"),"Move or reorder.");
            var cleaned=new UiDocument(reordered.Delete("banner",false));
            Require(!cleaned.Origins.ContainsKey("title"),"Delete failed.");
            var animated=new UiDocument(cleaned.Animate("moon.charge",AnimatedValue.Value,0,1,120,true,true)
                .Replace("</UI>","<String target=\"sun.name\" locale=\"el\" text=\"Ηλιακός\" /></UI>"));
            var cooked=Component.Load(animated.Component.Cook("Inventory"));
            int ix=cooked.Index("moon.charge");
            Require(cooked.Sample(ix,cooked.Style(ix),180).Value==.5f &&
                cooked.TranslatedText(cooked.Index("sun.name"),"EL")=="Ηλιακός","Motion or translation lost.");
            var surface=new GameSurface(cooked);
            int sun=cooked.Index("sun.name");
            surface.Localize("el-GR");
            Require(surface.Style(sun).Text=="Ηλιακός","Regional language fallback");
            surface.Bind("sun","Score 42");
            surface.Localize("en-GB");
            surface.Localize("EL-GR-u-nu-latn");
            Require(surface.Style(sun).Text=="Score 42","A locale change reset live data");
            surface.Unbind("sun");
            Require(surface.Style(sun).Text=="Ηλιακός","Unbind did not restore the current translation");
            surface.Localize("");
            Require(surface.Style(sun).Text==cooked.Style(sun).Text,"Authored fallback lost");
        }
    }
}
