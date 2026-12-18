using System.Globalization;
using System.Text;
using System.Xml;
using System.Xml.Linq;
using Cosmic.UI;

namespace Cosmic.Studio;

// Patches are calculated against a validated parse of the exact source. No
// document serializer touches a comment, entity, attribute or newline outside
// the range actually edited. All patches are reparsed before becoming current.
internal sealed partial class UiDocument
{
    private sealed class Spans(string text)
    {
        private readonly List<int> starts=Lines(text);
        private static List<int> Lines(string text)
        {
            var result=new List<int>{0};
            for (int i=0;i<text.Length;i++)
                if (text[i]=='\n' || text[i]=='\r' && (i+1==text.Length || text[i+1]!='\n')) result.Add(i+1);
            return result;
        }
        internal int At(XObject node)
        {
            var loc=(IXmlLineInfo)node;
            int at=starts[loc.LineNumber-1]+loc.LinePosition-1;
            return node is XElement ? at-1 : at;
        }
        internal string Indent(XElement node)
        {
            int at=At(node),start=starts[((IXmlLineInfo)node).LineNumber-1];
            while (start<at && !char.IsWhiteSpace(text[at-1])) --at;
            int end=start;
            while (end<at && text[end] is ' ' or '\t') ++end;
            return text[start..end];
        }
        internal int OpenEnd(int start)
        {
            char quote='\0';
            for (int i=start;i<text.Length;i++)
            {
                if (quote!='\0') {if (text[i]==quote) quote='\0';}
                else if (text[i] is '\'' or '"') quote=text[i];
                else if (text[i]=='>') return i;
            }
            throw new InvalidDataException("Unterminated entry in XML layout.");
        }
        internal (int Start,int Close,int End) Range(XElement node)
        {
            int start=At(node),end=OpenEnd(start);
            if (node.IsEmpty) return (start,end-1,end+1);
            int balance=1;
            for (int p=end+1;p<text.Length;)
            {
                int i=text.IndexOf('<',p);
                if (i<0) break;
                if (text.AsSpan(i).StartsWith("<!--",StringComparison.Ordinal))
                {
                    p=text.IndexOf("-->",i+4,StringComparison.Ordinal)+3;
                    if (p<=i) break;
                    continue;
                }
                end=OpenEnd(i);
                if (text[i+1]=='/')
                {
                    if (--balance==0) return (start,i,end+1);
                }
                else if (text[end-1]!='/') ++balance;
                p=end+1;
            }
            throw new InvalidDataException("Missing closing tag.");
        }
    }

    private Spans Lex=>field??=new(Markup);
    private string Eol=>Markup.Contains("\r\n",StringComparison.Ordinal) ? "\r\n" :
        Markup.Contains('\r') ? "\r" : "\n";
    private readonly record struct Change(int At,int Length,string Replacement);
    private string Patch(params IEnumerable<Change> edits)
    {
        var result=new StringBuilder(Markup);
        int limit=Markup.Length;
        foreach (var e in edits.OrderByDescending(c=>c.At))
        {
            if (e.At<0 || e.At+e.Length>limit) throw new InvalidOperationException("Overlapping changes.");
            result.Remove(e.At,e.Length).Insert(e.At,e.Replacement);
            limit=e.At;
        }
        return result.ToString();
    }
    private Change Append(XElement parent,string content)
    {
        var (_,close,_)=Lex.Range(parent);
        string indent=Lex.Indent(parent);
        if (parent.IsEmpty)
            return new(close,2,">"+Eol+indent+"  "+content+Eol+indent+"</"+parent.Name+">");
        string pad=parent.Elements().LastOrDefault() is {} last ? Lex.Indent(last) : indent+"  ";
        int at=close;
        while (at>0 && char.IsWhiteSpace(Markup[at-1])) --at;
        return new(at,0,Eol+pad+content+(at==close ? Eol+indent : ""));
    }
    private Change Remove(XElement node)
    {
        var (start,_,end)=Lex.Range(node);
        int at=start;
        while (at>0 && Markup[at-1] is ' ' or '\t') --at;
        if (at>0 && Markup[at-1]=='\n') {--at;if (at>0 && Markup[at-1]=='\r') --at;}
        else if (at>0 && Markup[at-1]=='\r') --at;
        else at=start;
        return new(at,end-at,"");
    }
    internal string? Property(string id,string name,bool shared=false)
    {
        var item=Origins[id];
        string? value=shared ? null : item.Edit?.Attribute(name)?.Value;
        return value ?? item.Node.Attribute(name)?.Value;
    }
    internal string Set(string id,bool shared,params (string Name,string? Value)[] changes)
    {
        var origin=Origins[id];
        var target=shared || origin.Use==null ? origin.Node : origin.Edit;
        if (changes.Any(p=>!Properties.Contains(p.Name)) || changes.DistinctBy(p=>p.Name).Count()!=changes.Length)
            throw new InvalidDataException("Choose distinct editable properties.");
        if (target==null)
        {
            var set=new XElement("Set",new XAttribute("target",Required(origin.Node,"id")));
            foreach (var (name,value) in changes) if (value!=null) set.Add(new XAttribute(name,value));
            return set.Attributes().Count()==1 ? Markup : Patch(Append(origin.Use!,set.ToString()));
        }
        var add=new StringBuilder();
        var edits=new List<Change>();
        foreach (var (name,value) in changes)
        {
            var attribute=target.Attribute(name);
            if (attribute?.Value==value) continue;
            if (attribute==null)
            {
                add.Append(' ').Append(new XAttribute(name,value!));
                continue;
            }
            int start=Lex.At(attribute),quote=Markup.IndexOfAny(['"','\''],start+name.Length);
            int end=Markup.IndexOf(Markup[quote],quote+1);
            if (value==null)
            {
                while (start>0 && Markup[start-1] is ' ' or '\t') --start;
                edits.Add(new(start,end+1-start,""));
            }
            else
            {
                string escaped=new XAttribute("v",value).ToString()[3..^1];
                if (Markup[quote]=='\'') escaped=escaped.Replace("'","&apos;",StringComparison.Ordinal);
                edits.Add(new(quote+1,end-quote-1,escaped));
            }
        }
        if (add.Length>0)
        {
            int at=Lex.OpenEnd(Lex.At(target))-(target.IsEmpty ? 1 : 0);
            while (Markup[at-1] is ' ' or '\t') at--;
            edits.Add(new(at,0,add.ToString()));
        }
        return Patch(edits);
    }

    private XElement Structural(string id,bool shared)
    {
        var origin=Origins[id];
        if (origin.Use==null || shared) return origin.Node;
        if (origin.Node.Parent?.Name=="Template") return origin.Use;
        throw Issue(origin.Node,"Edit the template to change its hierarchy.");
    }
    private XElement Container(string id,bool shared)
    {
        var node=Structural(id,shared);
        if (node.Name!="Panel") throw Issue(node,"Choose a panel as parent.");
        return node;
    }
    private XElement Movable(string id,bool shared)
    {
        var node=Structural(id,shared);
        if (node.Parent?.Name!="Panel") throw Issue(node,"Keep the component root.");
        return node;
    }
    internal string Delete(string id,bool shared)=>Patch(Remove(Movable(id,shared)));
    internal string Reorder(string id,bool shared,int direction)
    {
        var node=Movable(id,shared);
        var other=direction<0 ? node.ElementsBeforeSelf().LastOrDefault() : node.ElementsAfterSelf().FirstOrDefault();
        if (other==null) return Markup;
        var a=Lex.Range(node);
        var b=Lex.Range(other);
        return Patch(new Change(a.Start,a.End-a.Start,Markup[b.Start..b.End]),
            new Change(b.Start,b.End-b.Start,Markup[a.Start..a.End]));
    }
    internal string Reparent(string id,bool shared,string to)
    {
        var node=Movable(id,shared);
        var parent=Container(to,shared);
        if (parent==node.Parent) return Markup;
        if (parent.AncestorsAndSelf().Contains(node) || parent.Ancestors("Template").FirstOrDefault()!=node.Ancestors("Template").FirstOrDefault())
            throw Issue(node,"Move within the same component, outside the selected branch.");
        var range=Lex.Range(node);
        return Patch(Append(parent,Markup[range.Start..range.End]),Remove(node));
    }
    internal string Insert(string parent,bool shared,XElement node)=>Patch(Append(Container(parent,shared),node.ToString(SaveOptions.DisableFormatting)));
    internal string Template(string id,string name)
    {
        var original=Origins[id].Node;
        if (original.Name!="Panel" || name.Length is <1 or >64 || !name.All(c=>char.IsAsciiLetterOrDigit(c) || c is '_' or '-'))
            throw Issue(original,"Name a panel template with letters, digits, _ or -.");
        var range=Lex.Range(original);
        string fragment="<Template id=\""+name+"\">"+Eol+"    "+Markup[range.Start..range.End]+Eol+"  </Template>";
        return Patch(Append(Xml.Root!,fragment));
    }
    internal IEnumerable<string> TemplateNames=>templates.Keys;
    internal string Animate(string id,AnimatedValue property,float from,float to,int ticks,bool repeat,bool reverse)
    {
        var node=new XElement("Animate",new XAttribute("target",id),new XAttribute("property",property),
            new XAttribute("from",from),new XAttribute("to",to),new XAttribute("ticks",ticks),
            new XAttribute("repeat",repeat),new XAttribute("reverse",reverse));
        var old=Xml.Root!.Elements("Animate").FirstOrDefault(e=>e.Attribute("target")?.Value==id && e.Attribute("property")?.Value==property.ToString());
        if (old==null) return Patch(Append(Xml.Root!,node.ToString()));
        var span=Lex.Range(old);
        return Patch(new Change(span.Start,span.End-span.Start,node.ToString()));
    }
}
