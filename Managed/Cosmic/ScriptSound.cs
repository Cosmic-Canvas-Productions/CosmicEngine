namespace Cosmic;

internal sealed unsafe partial class Dispatcher
{
    private SoundEngine? soundEngine;
    private SoundSession? outgoingSound;
    internal SoundSession? ActiveSound=>scope.Sounds;
    internal ulong SoundBytes=>soundEngine?.Bank.Catalog.DecodedBytes ?? 0;
    internal void UseSounds(SoundEngine? value)=>soundEngine=value;

    private void StartSound()
    {
        if (soundEngine!=null) scope.Sounds=new SoundSession(soundEngine,outgoingSound);
    }

    private void BindSound(int components,SoundSession sound)
    {
        // The script groups have already been scattered in order. Insert
        // the one engine record before merging the lower game value keys.
        int i=components;
        while (i!=0 && saved[i-1].Key.CompareTo(SoundSession.Key)>0)
        {
            saved[i]=saved[i-1];
            --i;
        }
        saved[i]=new StateBinding(SoundSession.Key,uint.MaxValue,sound);
    }
}
