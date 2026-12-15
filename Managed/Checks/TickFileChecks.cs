using Cosmic;
using System.Runtime.InteropServices;
using static Checks.Program;

namespace Checks;

internal static class TickFileChecks
{
    internal static void Verify(string input,ReadOnlySpan<TickSample> data,string name)
    {
        string file=Path.ChangeExtension(input,name+" Ω.csv");
        var trace=new TickCapture(data);
        trace.SaveNew(file);
        var before=File.ReadAllBytes(file);
        var loaded=TickCapture.Load(file);
        Check(MemoryMarshal.AsBytes(data).SequenceEqual(MemoryMarshal.AsBytes(loaded.Samples)) &&
              loaded.Statistics==trace.Statistics,"Tick profile failed to round-trip");
        try { trace.SaveNew(file); throw new Exception("Overwrote a timing file"); }
        catch (IOException) { }
        Check(File.ReadAllBytes(file).SequenceEqual(before),"Rejected publication changed a trace");
        if (name!="failures") return;

        int invalid=0;
        string folder=Directory.CreateDirectory(Path.Combine(Path.GetDirectoryName(file)!,
            "Bad ticks "+Guid.NewGuid().ToString("N"))).FullName;
        string[] lines=File.ReadAllLines(file);
        string[] parts=lines[1].Split(',');
        void Reject(string text)
        {
            string target=Path.Combine(folder,(++invalid)+".csv");
            using (var stream=new FileStream(target,FileMode.CreateNew,FileAccess.Write))
            using (var writer=new StreamWriter(stream)) writer.Write(text);
            try { TickCapture.Load(target); }
            catch (InvalidDataException) { return; }
            throw new Exception("Invalid tick log accepted at case "+invalid);
        }
        void Bad(int index,string value)
        {
            string[] columns=(string[])parts.Clone();
            columns[index]=value;
            Reject(lines[0]+"\n"+string.Join(',',columns)+"\n");
        }
        Reject("");
        Reject(lines[0]);
        Reject("Wrong"+Environment.NewLine+lines[1]);
        Reject(string.Join('\n',lines)+"\n\n");
        Reject(lines[0]+"\n"+lines[1]+"\n"+lines[1]);
        Reject(lines[0]+"\n"+lines[1]+"\n"+lines[3]);
        Reject(lines[0]+"\n"+lines[1]+",");
        Reject(lines[0]+"\n"+new string('1',1025));
        Reject(new string('X',2*1024*1024+1));
        Reject(lines[0]+"\n"+string.Join('\n',Enumerable.Repeat(lines[1],Project.ProfileHistory+1)));
        Bad(0,"2");
        Bad(1,"0");
        Bad(1,"0001");
        Bad(2,"-1");
        Bad(3,"18446744073709551616");
        Bad(4,"Off");
        Bad(5,"next");
        Bad(6,"1");
        Bad(7,ulong.MaxValue.ToString());
        Bad(11,"4294967296");
        Bad(12,"0");
        Bad(14,"true");
        Bad(15,"0");
        Bad(16,"9223372036854775807");
        Bad(19,"+12");
        Bad(20,"0");
        Bad(22,"Dispose");
        Bad(26,"AfterPhysics");
        Bad(27,"111");
        Bad(29,"1");
        Bad(30,"1");
        Bad(31,"1");
        Bad(35,"32");
        Console.WriteLine($"Rejected {invalid} malformed timing files and preserved the original");
    }
}
