namespace Cosmic;

internal sealed unsafe partial class Dispatcher
{
    private SoundEngine? soundEngine;
    private SoundSession? outgoingSound;
    internal SoundSession? ActiveSound=>scope.Sounds;
    internal ulong SoundBytes=>soundEngine?.Bank.Catalog.ResidentBytes ?? 0;
    internal void UseSounds(SoundEngine? value)=>soundEngine=value;

    private void StartSound()
    {
        if (soundEngine!=null) scope.Sounds=new SoundSession(soundEngine,outgoingSound,scope.Spawns?.ScriptedRows ?? 0);
    }

}
