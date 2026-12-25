namespace Cosmic.UI;

/// <summary>Localized text is selected by stable element ID, then overridden by runtime bindings.</summary>
public readonly record struct Translation(string Target,string Locale,string Text);

public enum AnimatedValue : byte { Value, InkOpacity, FillOpacity, Radius }
public readonly record struct Transition(string Target,AnimatedValue Property,float From,float To,int Ticks,
    bool Repeat=false,bool Reverse=false)
{
    internal Appearance Apply(Appearance paint,ulong tick)
    {
        ulong length=(uint)Ticks, duration=Reverse ? 2*length : length;
        ulong frame=Repeat ? tick%duration : Math.Min(tick,duration);
        if (frame>length) frame=duration-frame;
        float t=frame/(float)length;
        t=t*t*(3-2*t);
        float value=From+(To-From)*t;
        uint Alpha(uint color)=>(color&0xffffff00)|(uint)Math.Clamp((int)(255*value+.5f),0,255);
        return Property switch
        {
            AnimatedValue.Value=>paint with {Value=Math.Clamp(value,0,1)},
            AnimatedValue.InkOpacity=>paint with {Ink=Alpha(paint.Ink)},
            AnimatedValue.FillOpacity=>paint with {Fill=Alpha(paint.Fill)},
            _=>paint with {Radius=Math.Clamp(value,0,32768)}
        };
    }
}

public sealed partial class Component
{
    private int[] Longest=[];
    private Translation[] strings=[];
    private Transition[] effects=[];
    private readonly Dictionary<string,Dictionary<int,string>> variants=new(StringComparer.OrdinalIgnoreCase);
    private Transition[]?[] animation=[];
    public IEnumerable<string> Locales=>variants.Keys;
    public ReadOnlySpan<Transition> Transitions=>effects;
    public ReadOnlySpan<Translation> Translations=>strings;

    public string TranslatedText(int index,string locale)
    {
        ArgumentNullException.ThrowIfNull(locale);
        // Per-element lookup. A region can override only a handful of labels
        // and inherit the remaining ones from a language or script tag.
        var tag=locale.AsSpan();
        var lookup=variants.GetAlternateLookup<ReadOnlySpan<char>>();
        while (!tag.IsEmpty)
        {
            if (lookup.TryGetValue(tag,out var labels) && labels.TryGetValue(index,out var text)) return text;
            int cut=tag.LastIndexOf('-');
            if (cut<0) break;
            tag=tag[..cut];
            // A singleton extension marker cannot end a language tag.
            if (tag.Length>=2 && tag[^2]=='-') tag=tag[..^2];
        }
        return Paint[index].Text;
    }
    public Appearance Sample(int index,Appearance value,ulong tick)
    {
        if (animation[index] is { } sequence)
            foreach (var effect in sequence) value=effect.Apply(value,tick);
        return value;
    }
    private void Attach(IEnumerable<Translation> translations,IEnumerable<Transition> transitions)
    {
        Longest=Paint.Select(p=>p.Text.Length).ToArray();
        strings=translations.Take(4097).ToArray();
        effects=transitions.Take(2049).ToArray();
        if (strings.Length>4096 || effects.Length>2048) throw new InvalidDataException("Too many translations or transitions.");
        int Resolve(string target)=>!string.IsNullOrEmpty(target) && ids.TryGetValue(target,out int i) ? i :
            throw new InvalidDataException("Unknown element "+target+".");
        foreach (var line in strings)
        {
            int i=Resolve(line.Target);
            if (line.Locale==null || line.Locale.Length is <1 or >35 ||
                line.Locale.Any(c=>c!='-' && !char.IsAsciiLetterOrDigit(c)) || kinds[i] is not (Kind.Button or Kind.Label))
                throw new InvalidDataException("Invalid translation for "+line.Target+".");
            (Paint[i] with {Text=line.Text}).Check(kinds[i]);
            if (!variants.TryGetValue(line.Locale,out var values)) variants[line.Locale]=values=[];
            if (!values.TryAdd(i,line.Text)) throw new InvalidDataException("Duplicate translation for "+line.Target+".");
            Longest[i]=Math.Max(Longest[i],line.Text.Length);
        }
        animation=new Transition[Count][];
        foreach (var group in effects.GroupBy(item=>item.Target))
        {
            int i=Resolve(group.Key);
            var unique=new HashSet<AnimatedValue>();
            foreach (var item in group)
            {
                float max=item.Property==AnimatedValue.Radius ? 32768 : 1;
                float min=item.Property==AnimatedValue.InkOpacity && kinds[i] is Kind.Button or Kind.TextInput ? 1f/255 : 0;
                if (!Enum.IsDefined(item.Property) || !unique.Add(item.Property) || item.Ticks is <1 or >864000 ||
                    !(item.From>=min && item.From<=max && item.To>=min && item.To<=max) ||
                    item.Property==AnimatedValue.Value && kinds[i]!=Kind.Progress ||
                    item.Property==AnimatedValue.InkOpacity && kinds[i]==Kind.Panel ||
                    item.Property is AnimatedValue.Radius or AnimatedValue.FillOpacity && kinds[i]==Kind.Label)
                    throw new InvalidDataException("Invalid or duplicate transition for "+item.Target+".");
            }
            animation[i]=group.ToArray();
        }
    }

    private void WriteEffects(BinaryWriter writer)
    {
        writer.Write(strings.Length);
        foreach (var row in strings) {writer.Write(row.Target);writer.Write(row.Locale);writer.Write(row.Text);}
        writer.Write(effects.Length);
        foreach (var row in effects)
        {
            writer.Write(row.Target); writer.Write((byte)row.Property);
            writer.Write(row.From); writer.Write(row.To); writer.Write(row.Ticks);
            writer.Write(row.Repeat); writer.Write(row.Reverse);
        }
    }
    private static Component ReadEffects(Element root,BinaryReader reader)
    {
        int count=reader.ReadInt32();
        if (count is <0 or >4096) throw new InvalidDataException("Invalid translation count.");
        var labels=new Translation[count];
        for (int i=0;i<count;i++) labels[i]=new(reader.ReadString(),reader.ReadString(),reader.ReadString());
        int n=reader.ReadInt32();
        if (n is <0 or >2048) throw new InvalidDataException("Invalid transition count.");
        var moves=new Transition[n];
        for (int i=0;i<n;i++)
            moves[i]=new(reader.ReadString(),(AnimatedValue)reader.ReadByte(),reader.ReadSingle(),reader.ReadSingle(),
                reader.ReadInt32(),reader.ReadBoolean(),reader.ReadBoolean());
        return new(root,labels,moves);
    }
}
