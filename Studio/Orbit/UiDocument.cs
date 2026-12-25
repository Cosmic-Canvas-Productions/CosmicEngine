using System.Globalization;
using System.Xml;
using System.Xml.Linq;
using Cosmic.UI;
using FlowLayout=Cosmic.UI.Layout;
using Component=Cosmic.UI.Component;

namespace Cosmic.Studio;

// Authoring only. XML is data, never a CLR type name, XAML, URI or expression.
// Expansion is bounded independently of source length and forbids recursion.
internal sealed partial class UiDocument
{
    internal sealed record Origin(XElement Node,XElement? Use,XElement? Edit,XElement? Style);
    internal readonly Dictionary<string,Origin> Origins=new(StringComparer.Ordinal);
    internal string Markup {get;}
    internal string Source {get;}
    internal XDocument Xml {get;}
    internal Component Component {get;}
    private readonly Dictionary<string,XElement> templates=new(StringComparer.Ordinal);
    private readonly Dictionary<string,XElement> styles=new(StringComparer.Ordinal);
    private readonly Dictionary<string,string> colors=new(StringComparer.Ordinal);
    private readonly HashSet<string> visiting=new(StringComparer.Ordinal);
    private int count;
    private static readonly HashSet<string> Properties=new(StringComparer.Ordinal)
    {
        "flow","columns","overlay","focus","clip","x","y","width","height","anchorX","anchorY","pivotX","pivotY",
        "minWidth","minHeight","maxWidth","maxHeight","padding","margin","gap","grow","aspect",
        "text","fill","ink","size","radius","value","action","shortcut","bind","style","font","align","wrap","rtl"
    };
    internal static XDocument Read(string text,string file)
    {
        var settings=new XmlReaderSettings { DtdProcessing=DtdProcessing.Prohibit,XmlResolver=null,
            MaxCharactersInDocument=1024*1024,MaxCharactersFromEntities=1024,IgnoreComments=false };
        try
        {
            using var reader=XmlReader.Create(new StringReader(text),settings);
            var xml=XDocument.Load(reader,LoadOptions.PreserveWhitespace|LoadOptions.SetLineInfo);
            if (xml.DescendantNodes().Any(n=>n is XProcessingInstruction or XCData ||
                n is XText t && !string.IsNullOrWhiteSpace(t.Value)) || xml.Descendants().Any(n=>n.Name.Namespace!=XNamespace.None ||
                n.Attributes().Any(a=>a.Name.Namespace!=XNamespace.None || a.IsNamespaceDeclaration)))
                throw new InvalidDataException(file+" · Unsupported executable markup, namespace or text node.");
            int elements=0;
            foreach (var e in xml.Descendants())
                if (++elements>8192 || e.Ancestors().Take(36).Count()>=36)
                    throw new InvalidDataException(file+" · Too many elements or too deeply nested.");
            return xml;
        }
        catch (XmlException e) {throw new InvalidDataException(file+" · "+e.Message,e);}
    }

    private InvalidDataException Issue(XElement element,string message)
    {
        var line=(IXmlLineInfo)element;
        string path=element.Document?.Root?.Name.LocalName switch
            {"Theme"=>Path.ChangeExtension(Source,".ctheme"),"Styles"=>Path.ChangeExtension(Source,".cstyle"),_=>Source};
        return new($"{path}({line.LineNumber},{line.LinePosition}) · {element.Name} {element.Attribute("id")?.Value} · {message}");
    }
    private string Required(XElement node,string key)=>node.Attribute(key)?.Value is {Length:>0} name
        ? name : throw Issue(node,"Expected "+key+".");
    private void Accept(XElement node,bool props,params string[] keys)
    {
        foreach (var a in node.Attributes())
            if (!keys.Contains(a.Name.LocalName) && !(props && Properties.Contains(a.Name.LocalName)))
                throw Issue(node,"Unknown attribute "+a.Name+".");
    }
    private XElement Only(XElement node)
    {
        var child=node.Elements().FirstOrDefault();
        if (child==null || child.ElementsAfterSelf().Any()) throw Issue(node,"Expected one root element.");
        return child;
    }

    internal UiDocument(string text,string source="Component.cui",string? stylesheet=null,string? theme=null)
    {
        Source=source;
        Markup=text;
        Xml=Read(text,source);
        var root=Xml.Root!;
        if (root.Name!="UI" || Required(root,"version")!="1") throw Issue(root,"Expected UI version 1.");
        Accept(root,false,"version");
        if (theme!=null)
        {
            var palette=Read(theme,Path.ChangeExtension(source,".ctheme")).Root!;
            if (palette.Name!="Theme") throw Issue(palette,"Expected Theme.");
            Accept(palette,false);
            foreach (var entry in palette.Elements())
            {
                Accept(entry,false,"id","value");
                var hex=Required(entry,"value");
                if (entry.HasElements || entry.Name!="Color" || hex.Length is not (7 or 9) ||
                    !hex.StartsWith('#') || !hex[1..].All(char.IsAsciiHexDigit) || !colors.TryAdd(Required(entry,"id"),hex))
                    throw Issue(entry,"Invalid theme entry.");
            }
        }
        void AddStyle(XElement item)
        {
            Accept(item,true,"id");
            if (item.Name!="Style" || item.HasElements || !styles.TryAdd(Required(item,"id"),item))
                throw Issue(item,"Invalid or duplicate style.");
        }
        if (stylesheet!=null)
        {
            var sheet=Read(stylesheet,Path.ChangeExtension(source,".cstyle")).Root!;
            if (sheet.Name!="Styles") throw Issue(sheet,"Expected Styles.");
            Accept(sheet,false);
            foreach (var entry in sheet.Elements()) AddStyle(entry);
        }
        XElement? body=null;
        var strings=new List<Translation>();
        var effects=new List<Transition>();
        foreach (var child in root.Elements())
        {
            if (child.Name=="Template")
            {
                Accept(child,false,"id");
                if (!templates.TryAdd(Required(child,"id"),Only(child))) throw Issue(child,"Duplicate template.");
            }
            else if (child.Name=="Style") AddStyle(child);
            else if (child.Name=="String" && !child.HasElements)
            {
                Accept(child,false,"target","locale","text");
                strings.Add(new(Required(child,"target"),Required(child,"locale"),Required(child,"text")));
            }
            else if (child.Name=="Animate" && !child.HasElements)
            {
                Accept(child,false,"target","property","from","to","ticks","repeat","reverse");
                string property=Required(child,"property");
                if (!Enum.TryParse<AnimatedValue>(property,out var type) || type.ToString()!=property ||
                    !float.TryParse(Required(child,"from"),NumberStyles.Float,CultureInfo.InvariantCulture,out float from) ||
                    !float.TryParse(Required(child,"to"),NumberStyles.Float,CultureInfo.InvariantCulture,out float to) ||
                    !int.TryParse(Required(child,"ticks"),NumberStyles.None,CultureInfo.InvariantCulture,out int ticks))
                    throw Issue(child,"Invalid animation property, value or duration.");
                bool Flag(string key)=>child.Attribute(key)?.Value switch
                { "true"=>true,"false" or null=>false,_=>throw Issue(child,"Expected true or false for "+key+".") };
                effects.Add(new(Required(child,"target"),type,from,to,ticks,Flag("repeat"),Flag("reverse")));
            }
            else if (body==null) body=child;
            else throw Issue(child,"Only one component root is allowed.");
        }
        if (body==null) throw Issue(root,"Missing root control.");
        try { Component=new Component(Build(body,"",null,1),strings,effects); }
        catch (InvalidDataException e) when (!e.Message.StartsWith(Source,StringComparison.Ordinal))
        {
            var origin=Origins.GetValueOrDefault(e.Message.Split(" · ",2)[0]);
            throw Issue(origin?.Edit ?? origin?.Node ?? body,e.Message);
        }
    }

    private Element Build(XElement node,string prefix,Dictionary<string,XElement>? overrides,int depth,XElement? use=null)
    {
        if (depth>32 || ++count>2048) throw Issue(node,"Tree or template expansion limit reached.");
        var name=Required(node,"id");
        if (name.Contains('.')) throw Issue(node,"Dots are reserved for instance paths.");
        var id=prefix+name;
        if (node.Name=="Use")
        {
            Accept(node,false,"id","template");
            var target=Required(node,"template");
            if (!templates.TryGetValue(target,out var template) || !visiting.Add(target))
                throw Issue(node,"Unknown or recursive template "+target+".");
            Dictionary<string,XElement> edits=new(StringComparer.Ordinal);
            foreach (var entry in node.Elements())
            {
                Accept(entry,true,"target");
                if (entry.Name!="Set" || entry.HasElements || !edits.TryAdd(Required(entry,"target"),entry))
                    throw Issue(entry,"Invalid or duplicate override.");
            }
            var instance=Build(template,id+".",edits,depth+1,node);
            if (edits.Count!=0) throw Issue(node,"Unresolved override "+edits.Keys.First()+".");
            visiting.Remove(target);
            return instance;
        }
        if (!Enum.TryParse<Kind>(node.Name.LocalName,out var kind) || kind.ToString()!=node.Name.LocalName)
            throw Issue(node,"Unregistered control.");
        Accept(node,true,"id");
        XElement? edit=null, style=null;
        overrides?.Remove(name,out edit);
        string? Attr(string key)=>edit?.Attribute(key)?.Value ?? node.Attribute(key)?.Value ?? style?.Attribute(key)?.Value;
        if (Attr("style") is { } className && !styles.TryGetValue(className,out style))
            throw Issue(node,"Unknown style "+className+".");
        if (!Origins.TryAdd(id,new(node,use,edit,style))) throw Issue(node,"Duplicate ID "+id+".");
        float Number(string key,float fallback=0)
        {
            if (Attr(key) is not { } raw) return fallback;
            if (float.TryParse(raw,NumberStyles.Float,CultureInfo.InvariantCulture,out float n) && float.IsFinite(n)) return n;
            throw Issue(node,"Invalid "+key+".");
        }
        int Integer(string key,int fallback=0)
        {
            if (Attr(key) is not { } raw) return fallback;
            if (int.TryParse(raw,NumberStyles.None,CultureInfo.InvariantCulture,out int n)) return n;
            throw Issue(node,"Expected integer "+key+".");
        }
        float Extent(string key,out float ratio)
        {
            ratio=0;
            var raw=Attr(key);
            if (raw is null or "auto") return 0;
            if (!raw.EndsWith('%')) return Number(key);
            if (!float.TryParse(raw[..^1],NumberStyles.Float,CultureInfo.InvariantCulture,out var amount) ||
                !(amount>0 && amount<=100)) throw Issue(node,"Expected a percentage >0 and <=100.");
            ratio=amount/100;
            return 0;
        }
        Placement Flag(string key,Placement flag)=>Attr(key) switch
        { "true"=>flag,null or "false"=>0,_=>throw Issue(node,"Expected true or false for "+key+".") };
        uint Color(string key,uint fallback)
        {
            if (Attr(key) is not { } raw) return fallback;
            if (raw.StartsWith('$') && !colors.TryGetValue(raw[1..],out raw!)) throw Issue(node,"Missing color "+key+".");
            if (raw.Length is not (7 or 9) || !raw.StartsWith('#') ||
                !uint.TryParse(raw[1..],NumberStyles.AllowHexSpecifier,CultureInfo.InvariantCulture,out var c))
                throw Issue(node,"Expected #RRGGBB or #RRGGBBAA.");
            return raw.Length==7 ? (c<<8)|255 : c;
        }
        var mode=Attr("flow") ?? "Anchor";
        if (!Enum.TryParse<Flow>(mode,out var flow) || flow.ToString()!=mode) throw Issue(node,"Unknown flow "+mode+".");
        var layout=new FlowLayout
        {
            Flow=flow,Columns=Integer("columns",1),
            Flags=Flag("overlay",Placement.Overlay)|Flag("focus",Placement.Focus)|Flag("clip",Placement.Clip),
            X=Number("x"),Y=Number("y"),Width=Extent("width",out var rw),Height=Extent("height",out var rh),
            WidthRatio=rw,HeightRatio=rh,AnchorX=Number("anchorX"),AnchorY=Number("anchorY"),
            PivotX=Number("pivotX"),PivotY=Number("pivotY"),MinWidth=Number("minWidth"),MinHeight=Number("minHeight"),
            MaxWidth=Number("maxWidth",32768),MaxHeight=Number("maxHeight",32768),Padding=Number("padding"),
            Margin=Number("margin"),Gap=Number("gap"),Grow=Number("grow"),Aspect=Number("aspect")
        };
        T EnumValue<T>(string key,T fallback) where T:struct,Enum
        {
            if (Attr(key) is not {} value) return fallback;
            return Enum.TryParse<T>(value,out var parsed) && parsed.ToString()==value && Enum.IsDefined(parsed)
                ? parsed : throw Issue(node,"Invalid "+key+".");
        }
        var paint=new Appearance(Attr("text") ?? "",Color("fill",0),Color("ink",0xffffffff),
            Number("size",18),Number("radius"),Number("value"),Integer("action"),Attr("bind") ?? "")
        {
            Font=EnumValue("font",kind==Kind.Button ? UiFont.Medium : UiFont.Regular),
            Shortcut=Attr("shortcut") ?? "",
            Align=EnumValue("align",UiAlign.Left),
            Wrap=Flag("wrap",Placement.Focus)!=0,RightToLeft=Flag("rtl",Placement.Focus)!=0
        };
        return new(id,kind,layout,paint,node.Elements().Select(child=>Build(child,prefix,overrides,depth+1,use)).ToArray());
    }
    internal string Text()=>Markup;
}
