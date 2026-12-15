using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using MeridianSource;
using Switchyard;
using System.Numerics;
using static MeridianSource.Finish;
using static System.MathF;

namespace SwitchyardSource;

internal static partial class Yard
{
    private static void Main(string[] args)
    {
        if (args.Length != 2) throw new ArgumentException("Supply CosmicImport and a new asset directory");
        var model = new Model("Switchyard");
        var slots = new Dictionary<string,int>(StringComparer.Ordinal);
        model.Place(Cabinet(),script:5101);
        model.Place(Rails(model));
        Numbers(model);
        model.Place(Depot());
        Drums(model,slots);
        model.Place(Hand(),ClockX,ClockY,.169f,script:5105);
        model.Place(Keys());
        model.Place(Dial(),LeverX,LeverY);
        model.Place(Lever(),LeverX,LeverY,.127f,script:5103);
        for (int route=1; route<=3; ++route)
            model.Place(Platform(route),2.71f,Track.Level+(2-route)*Track.Spacing);
        model.Place(Selector(),2.71f,Track.Level,.191f,script:5106);
        var carts = new[] { Freight(1), Freight(2), Freight(3) };
        var signal = Flag();
        for (int i=0; i<12; ++i)
        {
            string cart = "Carriage " + (i+1).ToString("00",CultureInfo.InvariantCulture);
            var position = i == 0 ? new Vector3(Track.Entry,Track.Level,Track.Height) : new Vector3(0,0,Track.Below);
            model.Place(carts[i/4],position.X,position.Y,position.Z,script:5102,name:cart);
            slots.Add(cart,i);
            string lamp = "Receipt " + (i+1).ToString("00",CultureInfo.InvariantCulture);
            model.Place(signal,Ticket(i),Row,Track.Below,script:5104,name:lamp);
            slots.Add(lamp,i);
        }

        if (args[0] == "--gltf")
        {
            string path = Path.GetFullPath(args[1]);
            if (Directory.Exists(path) || File.Exists(path)) throw new IOException("Choose a new directory");
            Directory.CreateDirectory(path);
            Finishes.Write(path);
            model.Export(path);
            return;
        }

        model.Create(args[0],args[1], document =>
        {
            document["cosmicScene"] = 2;
            var objects = document["objects"]!.AsArray();
            foreach (var obj in objects)
            {
                if (!slots.Remove(obj!["name"]!.GetValue<string>(),out var slot)) continue;
                obj["scriptFields"] = new JsonArray(new JsonObject
                {
                    ["script"] = obj["scripts"]![0]!.GetValue<string>(), ["id"] = 1, ["type"] = "int", ["value"] = slot
                });
            }
            if (slots.Count != 0) throw new InvalidDataException("A dispatch slot has no scene object");
            var camera = objects.Single(n => n!["camera"] != null)!;
            var eye = new Vector3(0,-1.62f,6.69f);
            var m = Matrix4x4.CreateWorld(eye,new Vector3(0,-.156f,.04f)-eye,Vector3.UnitY);
            camera["local"] = JsonSerializer.SerializeToNode(new float[] {
                m.M11,m.M12,m.M13,m.M14,m.M21,m.M22,m.M23,m.M24,
                m.M31,m.M32,m.M33,m.M34,m.M41,m.M42,m.M43,m.M44 });
            camera["camera"]!["verticalFovRadians"] = .624f;
            void Light(string name, Vector3 pos, Vector3 rgb)
            {
                var lamp = objects.Single(n => n!["name"]!.GetValue<string>() == name)!;
                lamp["local"]![12] = pos.X;
                lamp["local"]![13] = pos.Y;
                lamp["local"]![14] = pos.Z;
                lamp["light"]!["intensity"] = new JsonArray(rgb.X,rgb.Y,rgb.Z);
            }
            Light("Warm softbox",new(-2.8f,2.1f,3.54f),new(3900,3150,2200));
            Light("Window",new(2.6f,1.9f,2.1f),new(1330,2250,2820));
            Light("Lower bounce",new(.2f,-2.36f,3.66f),new(1410,1120,853));
            Light("Top edge",new(0,3.2f,.34f),new(1200,731,334));
        });
    }
}
