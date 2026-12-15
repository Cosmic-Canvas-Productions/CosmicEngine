using System.Buffers.Binary;
using System.IO.Compression;
using System.Numerics;
using System.Text;
using static System.MathF;

namespace MeridianSource;

internal enum Finish
{
    Brass, Highlight, Bronze, Blackened, Enamel, Lagoon, Ivory, Moonstone, Ruby,
    Copper, Gold, Lacquer, Walnut, Velvet, Sky, Steel,
    Amber, Vermilion, Aquamarine, Emerald, Cream, Petrol, Slate, Nickel, Iron, Tar,
    Blush, Plum, DeepBlue, Cobalt, Mist, Apricot, Periwinkle, Jade, Wine, Glaze,
    Pearl, Silk
}

internal sealed record Paint(Vector3 Tint, float Metal, float Roughness,
                             string? Pigment = null, string? Surface = null, string? Normal = null);

// Author repeating PBR sources directly from periodic fields. Normal maps
// use the positive V convention of the asset file. The importer converts
// them to the renderer's convention.
internal static class Finishes
{
    public static Paint Material(Finish kind) => kind switch
    {
        Finish.Brass => new(new(.82f,.42f,.125f), .89f,.92f, Surface:"Spun.png"),
        Finish.Highlight => new(new(1,.72f,.33f), .78f,.24f),
        Finish.Bronze => new(new(.34f,.134f,.044f), .81f,1, Surface:"Spun.png"),
        Finish.Blackened => new(new(.075f,.071f,.064f), .91f,.41f),
        Finish.Enamel => new(new(.65f,.73f,.81f), .24f,.31f, "Celadon.png", Normal:"Ripple.png"),
        Finish.Lagoon => new(new(.009f,.35f,.34f), .26f,.22f),
        Finish.Ivory => new(new(.92f,.77f,.52f), .12f,.33f),
        Finish.Moonstone => new(new(.65f,.88f,1), .25f,.19f),
        Finish.Ruby => new(new(.67f,.023f,.019f), .26f,.17f),
        Finish.Copper => new(new(.90f,.29f,.08f), .85f,.86f, Surface:"Spun.png"),
        Finish.Gold => new(new(1,.55f,.08f), .42f,.28f),
        Finish.Lacquer => new(new(.009f,.021f,.034f), .20f,.22f),
        Finish.Walnut => new(new(1), .055f,.39f, "Walnut.png"),
        Finish.Velvet => new(new(.012f,.02f,.029f), .01f,.86f),
        Finish.Sky => new(new(.66f,.66f,.65f), .20f,.47f,"Stars.png"),
        Finish.Steel => new(new(.34f,.42f,.47f), .94f,.33f),
        Finish.Amber => new(new(.98f,.48f,.012f), .23f,.27f),
        Finish.Vermilion => new(new(.94f,.051f,.027f), .22f,.28f),
        Finish.Aquamarine => new(new(.005f,.57f,.76f), .23f,.23f),
        Finish.Emerald => new(new(.016f,.65f,.32f), .16f,.31f),
        Finish.Cream => new(new(.96f,.86f,.62f), .09f,.38f),
        Finish.Petrol => new(new(.032f,.13f,.132f), .33f,.34f, Normal:"Ripple.png"),
        Finish.Slate => new(new(.061f,.09f,.109f), .11f,.65f, Normal:"Ripple.png"),
        Finish.Nickel => new(new(.62f,.70f,.76f), .76f,.72f, Surface:"Spun.png"),
        Finish.Iron => new(new(.092f,.113f,.124f), .76f,.48f),
        Finish.Tar => new(new(.008f,.011f,.013f), .05f,.52f),
        Finish.Blush => new(new(.99f,.29f,.42f), .04f,.59f),
        Finish.Plum => new(new(.36f,.044f,.19f), .13f,.61f),
        Finish.DeepBlue => new(new(.014f,.039f,.12f), .1f,.77f),
        Finish.Cobalt => new(new(.048f,.13f,.28f), .19f,.44f),
        Finish.Mist => new(new(.29f,.52f,.73f), .09f,.64f),
        Finish.Apricot => new(new(1,.48f,.27f), .03f,.64f),
        Finish.Periwinkle => new(new(.22f,.19f,.47f), .04f,.71f),
        Finish.Jade => new(new(.02f,.23f,.22f), .19f,.48f),
        Finish.Wine => new(new(.28f,.02f,.028f), .18f,.3f),
        Finish.Pearl => new(new(1,.907f,.67f), .015f,.87f),
        Finish.Silk => new(new(1,.72f,.28f), .02f,.76f),
        Finish.Glaze => new(new(.012f,.106f,.18f), .31f,.29f, Normal:"Ripple.png"),
        _ => throw new ArgumentOutOfRangeException(nameof(kind))
    };

    private static float Noise(int x, int y)
    {
        uint h = unchecked((uint)x * 0x9e3779b9u + (uint)y * 0xaf3125e3u);
        h = (h ^ h >> 16) * 0x7feb352du;
        h = (h ^ h >> 15) * 0x846ca68bu;
        return ((h ^ h >> 16) >> 8) * (1f / (1 << 24));
    }

    private static float Field(float u, float v, int width, int height)
    {
        u = (u - Floor(u)) * width;
        v = (v - Floor(v)) * height;
        int x = (int)u, y = (int)v;
        float a = u - x, b = v - y;
        a *= a * (3 - 2 * a);
        b *= b * (3 - 2 * b);
        int right = (x + 1) % width, down = (y + 1) % height;
        return float.Lerp(float.Lerp(Noise(x,y), Noise(right,y), a),
                          float.Lerp(Noise(x,down), Noise(right,down), a), b);
    }

    public static void Write(string folder)
    {
        Png.Save(folder, "Celadon.png", (u,v,grain) =>
        {
            float veins = Field(u,v,6,6) * .5f + Field(u,v,16,16) * .27f + Field(u,v,57,57) * .14f + grain * .09f;
            float age = 1 - Min(1, Abs(veins - .55f) * 18);
            return new(5 + veins * 15, 41 + veins * 108 + age * 10, 52 + veins * 95 + age * 8);
        });
        Png.Save(folder, "Spun.png", (u,v,grain) =>
        {
            float lines = Field(u,v,7,210);
            float scratches = Field(u,v,9,147) < .035f ? 65 : 0;
            return new(255, 48 + lines * 40 + Field(u,v,9,9) * 36 + grain * 25 + scratches, 255);
        });
        Png.Save(folder, "Ripple.png", (u,v,grain) =>
        {
            const float dx = .0025f;
            float Bump(float a, float b) => 8 * Field(a,b,78,78) + 35 * Field(a,b,11,11);
            return new(128 + Bump(u-dx,v) - Bump(u+dx,v), 128 + Bump(u,v-dx) - Bump(u,v+dx), 255);
        });
        Png.Save(folder, "Walnut.png", (u,v,grain) =>
        {
            float y = v + .048f * Field(u,v,3,7) + .015f * Field(u,v,8,12);
            float grainLine = Field(u,y,11,150);
            float shade = Field(u,y,5,45) * .32f + Field(u,y,2,12) * .34f + grainLine * .22f + grain * .12f;
            return new(42 + 110 * shade, 18 + 59 * shade, 10 + 31 * shade);
        });
        Png.Save(folder, "Stars.png", (u,v,grain) =>
        {
            float cloud = Field(u,v,8,8) * Field(u,v,3,5);
            float stars = grain > .998f ? 120 : grain * 14;
            return new(8 + cloud * 16 + stars, 17 + cloud * 45 + stars, 38 + cloud * 57 + stars);
        });
    }

    private static class Png
    {
        private const int Size = 512;
        private static void Integer(Stream stream, uint value)
        {
            Span<byte> data = stackalloc byte[4];
            BinaryPrimitives.WriteUInt32BigEndian(data, value);
            stream.Write(data);
        }

        private static void Chunk(Stream stream, string name, byte[] data)
        {
            Integer(stream, (uint)data.Length);
            uint sum = uint.MaxValue;
            void Append(byte[] bytes)
            {
                stream.Write(bytes);
                foreach (byte value in bytes)
                {
                    sum ^= value;
                    for (int i = 0; i < 8; ++i) sum = (sum & 1) != 0 ? 0xedb88320u ^ (sum >> 1) : sum >> 1;
                }
            }
            Append(Encoding.ASCII.GetBytes(name));
            Append(data);
            Integer(stream, ~sum);
        }

        public static void Save(string folder, string name, Func<float,float,float,Vector3> evaluate)
        {
            using var png = File.Create(Path.Combine(folder, name));
            png.Write([137,80,78,71,13,10,26,10]);
            using var header = new MemoryStream();
            Integer(header, Size);
            Integer(header, Size);
            header.Write([8,2,0,0,0]);
            Chunk(png, "IHDR", header.ToArray());
            using var body = new MemoryStream();
            using (var z = new ZLibStream(body, CompressionLevel.Optimal, true))
            {
                byte[] row = new byte[1 + Size*3];
                for (int y = 0; y < Size; ++y)
                {
                    int i = 0;
                    for (int x = 0; x < Size; ++x)
                    {
                        var color = evaluate((x+.5f)/Size, (y+.5f)/Size, Noise(x,y));
                        for (int c = 0; c < 3; ++c) row[++i] = (byte)Math.Clamp(Round(color[c]), 0, 255);
                    }
                    z.Write(row);
                }
            }
            Chunk(png, "IDAT", body.ToArray());
            Chunk(png, "IEND", []);
        }
    }
}

