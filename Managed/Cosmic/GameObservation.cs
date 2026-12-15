using System.Globalization;
using System.Numerics;
using System.Reflection;

namespace Cosmic;

/// <summary>
/// A deliberately exported field from an active game value. Numeric text
/// uses invariant round-trip formatting, including 64-bit counters.
/// </summary>
public readonly record struct GameReading(uint StateId,string StateName,uint FieldId,string Name,
    string Kind,string Value);

/// <summary>One read at a committed play revision. Next is zero at the end.</summary>
public sealed record GameReadings(int Total,int Next,GameReading[] Fields);

public sealed partial class Project
{
    /// <summary>Number of fields that the active game assembly permits tools to inspect.</summary>
    public int GameObservationCount
    {
        get { lock (gate) return dispatcher.GameObservationCount; }
    }

    /// <summary>
    /// Inspect public fields explicitly marked Observe. The result contains
    /// no references to game objects or to their collectible assembly.
    /// </summary>
    public GameReadings ObserveGameState(Revision expected,int offset=0,int limit=64)
    {
        lock (ScriptGate)
        {
            var state=State;
            if (!state.Playing || state.Revision!=expected)
                throw new InvalidOperationException("Inspect game values at the current play revision");
            return dispatcher.ObserveGameState(offset,limit);
        }
    }
}

internal sealed unsafe partial class Dispatcher
{
    internal int GameObservationCount=>gameLayout?.Readings.Length ?? 0;
    internal GameReadings ObserveGameState(int offset,int limit)
    {
        if (scope.Progress is not { } values || values.Layout.Readings.Length==0)
            throw new InvalidOperationException("This game has no observed game values");
        return values.Read(offset,limit);
    }
}

internal sealed partial class GameLayout
{
    internal readonly record struct Reading(int Slot,uint Id,FieldInfo Field,string Kind);

    internal readonly Reading[] Readings;
    private static Reading[] DescribeFields(Format[] formats)
    {
        List<Reading>? all=null;
        for (int i=0;i<formats.Length;++i)
        {
            var type=formats[i].Type;
            List<Reading>? fields=null;
            foreach (var member in type.GetFields(Fields|BindingFlags.Static|BindingFlags.DeclaredOnly))
            {
                if (member.IsDefined(typeof(ExposeAttribute),false) ||
                    member.IsDefined(typeof(FormerFieldAttribute),false))
                    throw new ArgumentException($"Game values only support Observe on {type.FullName}.{member.Name}");
                var marker=member.GetCustomAttribute<ObserveAttribute>();
                if (marker==null) continue;
                fields??=[];
                if (marker.Id==0 || !member.IsPublic || member.IsStatic || member.IsLiteral || fields.Count>=64 ||
                    fields.Any(r=>r.Id==marker.Id || r.Field.Name==member.Name))
                    throw new ArgumentException($"Invalid observed game value {type.FullName}.{member.Name}");
                Type value=member.FieldType;
                string kind=value==typeof(bool) ? "bool" : value==typeof(int) ? "int" :
                    value==typeof(uint) ? "uint" : value==typeof(long) ? "long" :
                    value==typeof(ulong) ? "ulong" : value==typeof(float) ? "float" :
                    value==typeof(double) ? "double" : value==typeof(Vector3) ? "vector3" :
                    throw new ArgumentException($"Unsupported observed game value {type.FullName}.{member.Name}");
                fields.Add(new(i,marker.Id,member,kind));
            }
            if (fields==null) continue;
            fields.Sort(static (a,b)=>a.Id.CompareTo(b.Id));
            (all??=[]).AddRange(fields);
        }
        return all?.ToArray() ?? [];
    }
}

internal sealed partial class GameValues
{
    // One boxed copy per value in this explicit tool request. A page
    // touches only its own records. No getters or gameplay formatters run.
    internal GameReadings Read(int offset,int limit)
    {
        var index=Layout.Readings;
        if ((uint)offset>(uint)index.Length) throw new ArgumentOutOfRangeException(nameof(offset));
        if (limit is <1 or >256) throw new ArgumentOutOfRangeException(nameof(limit));
        int end=Math.Min(offset+limit,index.Length);
        GameReading[] fields=new GameReading[end-offset];
        int current=-1;
        object? copy=null;
        for (int i=offset;i<end;++i)
        {
            ref readonly var reading=ref index[i];
            var format=Layout.Formats[reading.Slot];
            if (reading.Slot!=current)
            {
                current=reading.Slot;
                copy=format.Copy(Cells[current]);
            }
            var value=reading.Field.GetValue(copy);
            fields[i-offset]=new(format.Description.Id,format.Description.Name,reading.Id,
                reading.Field.Name,reading.Kind,Text(value));
        }
        return new(index.Length,end==index.Length ? 0 : end,fields);
    }

    private static string Text(object? value)
    {
        var culture=CultureInfo.InvariantCulture;
        return value switch
        {
            bool b=>b ? "true" : "false",
            int number=>number.ToString(culture),
            uint number=>number.ToString(culture),
            long number=>number.ToString(culture),
            ulong number=>number.ToString(culture),
            float number when float.IsFinite(number)=>number.ToString("R",culture),
            double number when double.IsFinite(number)=>number.ToString("R",culture),
            Vector3 position when float.IsFinite(position.X) && float.IsFinite(position.Y) &&
                float.IsFinite(position.Z)=>string.Create(culture,$"[{position.X:R},{position.Y:R},{position.Z:R}]"),
            _=>throw new InvalidOperationException("An observed game value is invalid or non-finite")
        };
    }
}
