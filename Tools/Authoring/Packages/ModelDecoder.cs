using System.Globalization;

namespace Cosmic.Tools.Packages;

internal sealed record DecoderOption(string Id,string Title,string Type,string Default,
    double? Min=null,double? Max=null,string[]? Choices=null)
{
    internal void Validate()
    {
        static bool Choice(string value)=>value is {Length:>0 and <=96} && value.All(c=>c is >= ' ' and <= '~');
        if (Id is not {Length:>0 and <=32} || !char.IsAsciiLetter(Id[0]) ||
            !Id.All(c=>char.IsAsciiLetterOrDigit(c) || c=='_') || string.IsNullOrWhiteSpace(Title) ||
            Title.Length>96 || Title.Any(char.IsControl) || Type switch
            {
                "number"=>Min==null || Max==null || !double.IsFinite(Min.Value) || !double.IsFinite(Max.Value) ||
                    Min>Max || Choices!=null,
                "boolean"=>Min!=null || Max!=null || Choices!=null,
                "choice"=>Min!=null || Max!=null || Choices is not {Length:>0 and <=64} ||
                    !Choices.All(Choice) || Choices.Distinct(StringComparer.Ordinal).Count()!=Choices.Length,
                _=>true
            }) throw new InvalidDataException("Invalid decoder option declaration · "+Id);
        _=Normalize(Default);
    }
    internal string Normalize(string value)
    {
        if (Type=="number" && double.TryParse(value,NumberStyles.Float,CultureInfo.InvariantCulture,out double n) &&
            double.IsFinite(n) && n>=Min && n<=Max) return n.ToString("R",CultureInfo.InvariantCulture);
        if (Type=="boolean" && value is "true" or "false" || Type=="choice" && Choices!.Contains(value))
            return value;
        throw new InvalidDataException("Invalid decoder option · "+Title);
    }
}

internal sealed record ModelDecoder(string[] Extensions,string Output,DecoderOption[] Options,
    int InputBytes,int OutputBytes,int TimeoutMilliseconds)
{
    internal const string Protocol="cosmic.model.v1";
    // Both inherited sections include envelope bytes. Reserve enough space
    // for the maximum option table or diagnostic inside the broker limits.
    internal const int MaximumPayload=(64<<20)-8192;
    internal void Validate()
    {
        if (Extensions is not {Length:>0 and <=32} || Extensions.Any(ext=>ext is not {Length:>=2 and <=17} ||
            ext[0]!='.' || ext.Skip(1).Any(c=>!char.IsAsciiLetterLower(c) && !char.IsAsciiDigit(c))) ||
            Extensions.Distinct(StringComparer.Ordinal).Count()!=Extensions.Length || Output!="glb" ||
            Options==null || Options.Length>32 || Options.Any(x=>x==null) ||
            Options.DistinctBy(x=>x.Id,StringComparer.OrdinalIgnoreCase).Count()!=Options.Length ||
            InputBytes is <1 or >MaximumPayload || OutputBytes is <32 or >MaximumPayload ||
            TimeoutMilliseconds is <1 or >30000) throw new InvalidDataException("Invalid model decoder capabilities or budget.");
        foreach (var option in Options) option.Validate();
    }
    internal Dictionary<string,string> Normalize(IReadOnlyDictionary<string,string> values)
    {
        if (values.Keys.Except(Options.Select(x=>x.Id),StringComparer.Ordinal).Any())
            throw new InvalidDataException("Unknown decoder option. Review settings for this release.");
        return Options.ToDictionary(x=>x.Id,x=>x.Normalize(values.GetValueOrDefault(x.Id,x.Default)),StringComparer.Ordinal);
    }
}
