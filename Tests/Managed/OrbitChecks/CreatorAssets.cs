namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    // Original struck-glass cue. A standard mono PCM16 WAVE authored outside
    // the engine goes through the same importer as an artist-provided clip.
    private static void Chime(string destination,double frequency=523.251)
    {
        const int rate=48000,frames=rate*3/4;
        using var stream=new FileStream(destination,FileMode.CreateNew);
        using var writer=new BinaryWriter(stream);
        writer.Write("RIFF"u8);writer.Write(36+frames*2);writer.Write("WAVEfmt "u8);writer.Write(16);
        writer.Write((short)1);writer.Write((short)1);writer.Write(rate);writer.Write(rate*2);
        writer.Write((short)2);writer.Write((short)16);writer.Write("data"u8);writer.Write(frames*2);
        for (int i=0;i<frames;i++)
        {
            double t=(double)i/rate,pitch=2*Math.PI*frequency*t;
            double amplitude=(1-Math.Exp(-940*t))*Math.Exp(-7*t)*Math.Min(1d,(frames-i)/1000d);
            double sample=(Math.Sin(pitch)+.34*Math.Sin(1.502*pitch)+.12*Math.Sin(3.017*pitch))*amplitude;
            writer.Write((short)Math.Round(sample*18500));
        }
    }
}
