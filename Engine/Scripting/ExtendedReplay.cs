using System.Numerics;
using System.Security.Cryptography;
using System.Text;

namespace Cosmic;

public sealed partial class InputReplay
{
    // R1 remains byte-identical for compact games. R2 records semantic,
    // fixed-rate inputs; native handles and screen coordinates never enter it.
    private const int MaximumExtendedBytes=128<<20;
    private static readonly UTF8Encoding StrictUtf8=new(false,true);

    private byte[] EncodeExtended()
    {
        using var buffer=new MemoryStream();
        using var w=new BinaryWriter(buffer,StrictUtf8,true);
        void String(string? value)
        {
            value??="";
            w.Write(checked((ushort)StrictUtf8.GetByteCount(value)));
            if (value.Length>0) w.Write(StrictUtf8.GetBytes(value));
        }
        void Vector(Vector2 v) {w.Write(v.X);w.Write(v.Y);}
        void Banks(ExtraActions x) {w.Write(x.B);w.Write(x.C);w.Write(x.D);}
        void Player(LocalSample player)
        {
            Vector(player.Move);
            w.Write(player.Buttons.Held);
            w.Write(player.Buttons.Pulses);
            Banks(player.Buttons.MoreHeld);
            Banks(player.Buttons.MorePulses);
            w.Write(player.Gamepad.Connection);
            Vector(player.Gamepad.Left);
            Vector(player.Gamepad.Right);
            w.Write(player.Gamepad.LeftTrigger);
            w.Write(player.Gamepad.RightTrigger);
        }
        w.Write("COSMICR2"u8);
        w.Write(Hertz);
        w.Write(Ticks);
        w.Write(ExpectedWorld);
        w.Write(actions.Buttons.Count);
        foreach (var action in actions.Buttons)
        {
            w.Write((ushort)action.Id);
            String(action.Name);
        }
        foreach (ref readonly var sample in samples.AsSpan())
        {
            w.Write((byte)sample.PlayerCount);
            for (int i=0;i<sample.PlayerCount;++i) Player(sample.Player(i));
            w.Write(sample.Pointer.Present);
            Vector(sample.Pointer.Position);
            Vector(sample.Pointer.Delta);
            Vector(sample.Pointer.Wheel);
            w.Write((ushort)((ushort)sample.Menu|(sample.Binding.HasValue ? 0x8000 : 0)));
            if (sample.Binding is {} binding)
            {
                String(binding.Action);
                String(binding.Control);
            }
            String(sample.Text);
            w.Write((ushort)sample.Interactions.Length);
            foreach (var e in sample.Interactions)
            {
                w.Write(e.Owner);
                w.Write(e.Script);
                String(e.Element);
                w.Write((ushort)e.Action);
                w.Write((byte)((e.Down?1:0)|(e.Pressed?2:0)|(e.Released?4:0)));
            }
            if (buffer.Length>MaximumExtendedBytes-Footer) throw new InvalidDataException("Input recording exceeds 128 MiB");
        }
        w.Flush();
        var digest=SHA256.HashData(buffer.GetBuffer().AsSpan(0,(int)buffer.Length));
        buffer.Write(digest);
        return buffer.ToArray();
    }

    private static InputReplay DecodeExtended(byte[] file,GameActions actions)
    {
        using var input=new MemoryStream(file,0,file.Length-Footer,false);
        using var r=new BinaryReader(input,StrictUtf8);
        static void Check(bool ok)
        {
            if (!ok) throw new InvalidDataException("Invalid extended input recording or action map");
        }
        string String(int max)
        {
            int length=r.ReadUInt16();
            Check(length<=4*max && length<=input.Length-input.Position);
            var text=StrictUtf8.GetString(r.ReadBytes(length));
            Check(text.Length<=max);
            return text;
        }
        Vector2 Vector()=>new(r.ReadSingle(),r.ReadSingle());
        ExtraActions Banks()=>new(r.ReadUInt64(),r.ReadUInt64(),r.ReadUInt64());
        LocalSample Player()
        {
            var move=Vector();
            var buttons=new ButtonInput(r.ReadUInt64(),r.ReadUInt64()){MoreHeld=Banks(),MorePulses=Banks()};
            return new(move,buttons,new(r.ReadUInt32(),Vector(),Vector(),r.ReadSingle(),r.ReadSingle()));
        }
        input.Position=8;
        Check(r.ReadInt32()==Hertz);
        var count=r.ReadInt32();
        Check(count is >0 and <=LegacyTicks);
        var expected=r.ReadUInt64();
        Check(r.ReadInt32()==actions.Buttons.Count);
        foreach (var action in actions.Buttons) Check(r.ReadUInt16()==action.Id && String(48)==action.Name);
        var values=new TickInput[count];
        for (int i=0;i<count;++i)
        {
            int slots=r.ReadByte();
            Check(slots is >=1 and <=TickInput.MaximumPlayers);
            var primary=Player();
            var others=slots==1 ? null : new LocalSample[slots-1];
            for (int j=1;j<slots;++j) others![j-1]=Player();
            var present=r.ReadByte();
            Check(present<=1);
            var pointer=new PointerSample(Vector(),Vector(),Vector(),present!=0);
            ushort flagsMenu=r.ReadUInt16();
            var menu=(MenuCommands)(flagsMenu&0x7fff);
            BindingResult? binding=null;
            if ((flagsMenu&0x8000)!=0)
            {
                string action=String(48),control=String(64);
                binding=new(action,control.Length==0 ? null : control);
            }
            string text=String(4096);
            int length=r.ReadUInt16();
            Check(length<=GameUI.CommandLimit);
            var events=length==0 ? null : new UiInteraction[length];
            for (int j=0;j<length;++j)
            {
                var owner=r.ReadUInt64();
                var script=r.ReadUInt64();
                string id=String(1024);
                int action=r.ReadUInt16();
                byte flags=r.ReadByte();
                Check(flags is >0 and <8);
                events![j]=new(owner,script,id,action,(flags&1)!=0,(flags&2)!=0,(flags&4)!=0);
            }
            values[i]=new(new(primary.Move,primary.Buttons)
                {Gamepad=primary.Gamepad,Pointer=pointer,Menu=menu,Binding=binding,Text=text.Length==0 ? null : text},others,events);
        }
        Check(input.Position==input.Length);
        return new(actions,values,expected);
    }
}
