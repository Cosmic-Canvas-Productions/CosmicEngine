using Cosmic.Studio;
using Cosmic.Tools;
using System.Diagnostics;
using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // One design brief for two independent creations. Geometry here describes
    // individual authoring actions. Neither path writes a scene or game manifest.
    private sealed record Prop(string Name,ulong Mesh,ulong Material,Vector3 Position,Vector3 Dimensions,float Turn=0)
    {
        internal Matrix4x4 Local=>Matrix4x4.CreateScale(Dimensions)*Matrix4x4.CreateRotationZ(Turn)*Matrix4x4.CreateTranslation(Position);
    }
    private sealed record Lamp(string Name,Vector3 Base,float Heading,Vector3 Position)
    {
        internal Matrix4x4 Local=>Matrix4x4.CreateScale(.105f)*Matrix4x4.CreateRotationY(Heading)*Matrix4x4.CreateTranslation(Base);
    }
    private sealed class Crossing
    {
        internal readonly string Root,Run,Archive,Art,Hud,Gameplay,Kit;
        internal readonly WaveSource[] Sounds;
        internal readonly List<Prop> Parts=[];
        internal readonly List<Lamp> Lanterns=[];
        internal readonly Vector3 Eye=new(0,2.85f,5.75f),Aim=new(0,.64f,-2.5f);
        internal const float Fov=.91f;
        internal readonly int[] Lanes=[0,-1,1,1,-1,0];
        private readonly Stopwatch timer=Stopwatch.StartNew();
        private readonly List<object> steps=[];
        internal string At(string file)=>Path.Combine(Run,file);
        internal void Save(string key,object value)=>File.WriteAllText(At(key+".json"),JsonSerializer.Serialize(value,Json));
        internal void Pass(string name,object data)
        {
            steps.Add(new{name,data,ms=timer.Elapsed.TotalMilliseconds});
            Save("Steps",steps);
            Console.Error.WriteLine("Passed "+name);
        }
        internal Crossing(string repo,string output,bool create,string? waves=null)
        {
            Root=Path.Combine(output,"Bellwater");
            Run=Path.Combine(output,create ? "Create" : "Reopen");
            Archive=Path.Combine(output,"Input");
            if (Path.Exists(Run) || create && Path.Exists(output)) throw new IOException("Use a new exercise directory.");
            Kit=EngineInstallation.ReadKit(GameWorkspace.RuntimeRoot).ContentId;
            Directory.CreateDirectory(Run);
            string templates=Path.Combine(GameWorkspace.RuntimeRoot,"examples","Templates","Bellwater");
            string Template(string name)=>File.ReadAllText(Path.Combine(templates,name)).ReplaceLineEndings("\n");
            Hud=Template("Voyage.cui");
            Gameplay=Template("Skipper.cs");
            Art=Path.Combine(repo,"out","Phase3","External","Lantern","Lantern.glb");
            Require(Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(Art)))==
                "A79458C4B02D695187A952F23A63B8BF278E7BC3D316A3C2A314F2D6974181F1","Restore the licensed Lantern.glb fixture.");
            string[] names=["01 Dawn","02 Rain","03 Tide","04 Bell","05 Gull","06 Spray","07 Rise","08 Slip","09 Harbour"];
            double[] tones=[261.626,329.628,391.995,440,523.251,659.255,783.991,146.832,1046.502];
            Sounds=names.Select((name,i)=>new WaveSource((ulong)i+1,name,Path.Combine(Archive,name+".wav")){Storage=SoundStorage.Auto}).ToArray();
            if (create && waves!=null)
            {
                Directory.CreateDirectory(Archive);
                foreach (var clip in Sounds) File.Copy(Path.Combine(waves,Path.GetFileName(clip.File)),clip.File);
            }
            else if (create)
            {
                Directory.CreateDirectory(Archive);
                for (int i=0;i<tones.Length;i++) Chime(Sounds[i].File,tones[i]);
            }
            Arrange();
            if (create)
            {
                static object Source(string path)
                {
                    using var bytes=File.OpenRead(path);
                    return new{name=Path.GetFileName(path),sha256=Convert.ToHexString(SHA256.HashData(bytes))};
                }
                Save("Inputs",new
                {
                    Kit,lantern=Source(Art),waveSource=waves==null ? "test fixture" : "supplied files",
                    sounds=Sounds.Select(clip=>Source(clip.File)),
                    installedExamples=new[]{Source(Path.Combine(templates,"Skipper.cs")),Source(Path.Combine(templates,"Voyage.cui"))},
                    design=new{lanes=Lanes,props=Parts.Count,models=Lanterns.Count}
                });
            }
            Pass("Inputs",new{Kit,Art,clips=Sounds.Length,props=Parts.Count,models=Lanterns.Count});
        }
        internal void Route(IReadOnlyList<TickInput> ticks,ulong world)
        {
            Require(ticks.Count==1200,"Unexpected crossing duration.");
            // Compare every effective action without coupling two independently
            // authored games to the same project ID, module ID or recording codec.
            var rows=new List<object>();
            for (int i=0;i<ticks.Count;i++)
            {
                var value=ticks[i];
                var expected=new TickInput(new(i<160 ? 0 : i<340 ? -1 : i<700 ? 1 : i<880 ? -1 : 0,0),
                    new(0,i==0 ? 1UL : 0UL));
                Require(value==expected,"Different movement, action or extra input at tick "+(i+1));
                rows.Add(new{value.Move.X,value.Move.Y,value.Buttons.Held,value.Buttons.Pulses});
            }
            Save("LogicalInputs",new{world=world.ToString("x16"),rows});
        }
        private void Arrange()
        {
            void Box(string name,ulong material,float x,float y,float z,float w,float h,float d,float tilt=0)=>
                Parts.Add(new(name,1,material,new(x,y,z),new(w,h,d),tilt));
            Box("Causeway",2,0,-.22f,-18,6.4f,.44f,49);
            Parts.Add(new("Skipper",3,3,new(0,.506f,0),Vector3.One));
            for (int i=0;i<Lanes.Length;i++)
                Box("Bell "+(i+1),6,Lanes[i]*1.48f,.78f,-4-i*6,.57f,.57f,.57f,MathF.PI*.25f);
            Box("Estuary",5,0,-1.05f,-24,160,.25f,140);
            for (int n=-1;n<=1;n++)
                Box("Lane "+(n+2),n==0 ? 1UL : 5UL,n*1.48f,-.003f,-18,1.42f,.012f,48.95f);
            for (int i=0;i<6;i++)
            {
                float z=-4-i*6;
                Box("Brass inlay "+i,4,0,.005f,z,4.41f,.012f,.065f);
                Box("Pitch mark "+i,6,Lanes[i]*1.48f,.008f,z,1.28f,.012f,.32f);
            }
            for (int side=-1;side<=1;side+=2)
            {
                var bank=side<0 ? "West" : "East";
                Box(bank+" curb",1,side*3.1f,.075f,-18,.16f,.18f,49);
                Box(bank+" copper",4,side*2.35f,.04f,-18,.08f,.1f,49);
                Box(bank+" rail",4,side*3.09f,.69f,-18,.085f,.085f,49);
                Box(bank+" stringer",2,side*3.09f,.34f,-18,.06f,.045f,49);
                for (int i=0;i<11;i++)
                {
                    float z=2.2f-i*4.4f;
                    Lanterns.Add(new(bank+" lamp "+(i+1),new(side*2.74f,.015f,z),side<0 ? 0 : MathF.PI,new(side*1.74f,1.54f,z)));
                    Box(bank+" post "+i,2,side*3.07f,.42f,z,.18f,.98f,.18f);
                    Box(bank+" cap "+i,6,side*3.07f,.915f,z,.23f,.13f,.23f);
                    Box(bank+" float "+i,4,side*6.8f,-.75f,z-1.6f,1.2f,.34f,1.5f);
                }
                // Vary distance and silhouette while keeping the route legible.
                for (int i=0;i<16;i++)
                {
                    int offset=(i*17+(side+1)*23)%13;
                    float h=2+offset*.61f,x=side*(11+offset*.47f),z=5-i*4.3f;
                    Box(bank+" warehouse "+i,i%3==0 ? 5UL : i%2==0 ? 2UL : 1UL,x,h*.5f-1,z,4,h,4.16f);
                    Box(bank+" cornice "+i,4,x,h-1,z,4.4f,.21f,4.42f);
                    Box(bank+" arcade "+i,3,x-side*2.04f,h-1.75f,z,.12f,.58f,3.8f);
                }
            }
            for (int i=0;i<7;i++)
            {
                var h=4+Math.Abs(i-3)*1.5f;
                Box("Quay "+i,2,(i-3)*5,h*.5f-1,-50,4.6f,h,5);
                Box("Rim "+i,4,(i-3)*5,h-1,-50,4.8f,.3f,5.2f);
            }
            Box("Finish",4,0,.009f,-36,5.5f,.014f,.25f);
            Box("East tower",3,2.72f,2.18f,-36,.6f,4.66f,.6f);
            Box("West tower",3,-2.72f,2.18f,-36,.6f,4.66f,.6f);
            Box("Lintel",4,0,4.38f,-36,6.66f,.47f,.67f);
            Box("Crown",6,0,4.72f,-36,.82f,.82f,.82f,MathF.PI*.25f);
        }
        internal void CheckPin()
        {
            var health=ProjectHealth.Read(Root);
            Save("Health",health);
            Require(health.Ready && health.Pin==Kit && health.Operations.All(o=>o.CanOpen && o.Status=="exact"),"Missing exact project pin.");
        }
    }
}
