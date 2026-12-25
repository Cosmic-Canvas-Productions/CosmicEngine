using System.IO;

namespace Cosmic.TestAssets;

internal static class SilentWave
{
    internal static string Write(string path,uint frames,ushort channels=1,bool overwrite=false)
    {
        using var file=new FileStream(path,overwrite ? FileMode.Create : FileMode.CreateNew,FileAccess.Write);
        using var header=new BinaryWriter(file);
        uint size=checked(frames*channels*2);
        header.Write("RIFF"u8);
        header.Write(size+36);
        header.Write("WAVEfmt "u8);
        header.Write(16);
        header.Write((ushort)1);
        header.Write(channels);
        header.Write(SoundCatalog.Rate);
        header.Write(SoundCatalog.Rate*channels*2);
        header.Write((ushort)(channels*2));
        header.Write((ushort)16);
        header.Write("data"u8);
        header.Write(size);
        file.SetLength(44L+size);
        return path;
    }
}
