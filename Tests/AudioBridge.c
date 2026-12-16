#include <Interop/AudioBridge.h>

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(CosmicSoundCommand)==40 && sizeof(CosmicSoundInfo)==24 &&
               sizeof(CosmicSoundMeter)==64 && sizeof(CosmicSoundDelivery)==72,"Sound ABI layout");

#define TEST(x) do { if (!(x)) { fprintf(stderr,"Audio bridge line %d failed (%s). %s\n",__LINE__,#x,cosmic_sound_error()); goto done; } } while (0)

static int lifecycle(void) {
    CosmicSoundBank* bank=NULL;
    CosmicSoundMix* mix=NULL;
    CosmicSoundMix* second=NULL;
    float* buffer=NULL;
    CosmicSoundOutput* output=NULL;
    CosmicSoundMeter meter;
    CosmicSoundInfo description;
    const uint8_t wave[]={
        'R','I','F','F',40,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,1,0,
        128,187,0,0,0,119,1,0,2,0,16,0,'d','a','t','a',4,0,0,0,0,64,0,192
    };
    float pcm[]={.25f,.125f,.5f,-.5f,.75f,-.25f};
    CosmicSoundCommand commands[2]={{2,8,COSMIC_SOUND_PLAY,COSMIC_SOUND_LOOP,1,-1,0,0},{0}};
    uint64_t id=0,hash=0;
    uint8_t original[1024],current[1024];
    float data[800],expected[800];
    uint32_t n=0;
    int success=0;
    TEST(cosmic_sound_version()==1 && !cosmic_sound_size(NULL));
    TEST(cosmic_sound_device(&output)==COSMIC_SOUND_DEVICE && !output);
    TEST(cosmic_sound_format(NULL,NULL,NULL,NULL,NULL)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_create(0,&bank)==COSMIC_SOUND_INVALID && !bank);
    TEST(cosmic_sound_create(32,&bank)==0);
    TEST(cosmic_sound_finish(bank,&id)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_wave(bank,2,wave,sizeof wave-1)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_wave(bank,2,wave,sizeof wave)==0);
    TEST(cosmic_sound_pcm(bank,2,pcm,3,2)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_pcm(bank,3,pcm,UINT32_MAX,2)==COSMIC_SOUND_LIMIT);
    TEST(cosmic_sound_commit(bank)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_buffer(bank,3,UINT32_MAX,2,&buffer)==COSMIC_SOUND_LIMIT && !buffer);
    TEST(cosmic_sound_buffer(bank,3,3,2,&buffer)==0 && buffer);
    buffer[5]=NAN;
    TEST(cosmic_sound_commit(bank)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_buffer(bank,3,3,2,&buffer)==0 && buffer);
    memcpy(buffer,pcm,sizeof pcm);
    TEST(cosmic_sound_pcm(bank,4,pcm,1,1)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_finish(bank,&id)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_commit(bank)==0);
    TEST(cosmic_sound_pcm(bank,4,pcm,1,1)==COSMIC_SOUND_LIMIT);
    TEST(cosmic_sound_finish(bank,&id)==0 && id);
    TEST(cosmic_sound_wave(bank,5,wave,sizeof wave)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_info(bank,0,&description)==0 && description.id==2 &&
         description.frames==2 && description.channels==1 && description.samples[0]==.5f &&
         description.samples[1]==-.5f);
    TEST(cosmic_sound_info(bank,1,&description)==0 && description.id==3 &&
         description.frames==3 && !memcmp(pcm,description.samples,sizeof pcm));
    TEST(cosmic_sound_info(bank,2,&description)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_open(bank,0,&mix)==COSMIC_SOUND_INVALID && !mix);
    TEST(cosmic_sound_open(bank,2,&mix)==0);
    TEST(cosmic_sound_open(bank,2,&second)==0);
    TEST(cosmic_sound_enter(mix,mix)==COSMIC_SOUND_INVALID);
    cosmic_sound_release(bank);
    bank=NULL;

    TEST(cosmic_sound_step(mix,commands,1,0,NULL,&meter)==0 && meter.active==1 && !meter.blockHash);
    TEST(cosmic_sound_read(mix,data,400)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_step(mix,NULL,0,400,NULL,&meter)==0 && meter.peak==.5f && !meter.submitted);
    TEST(cosmic_sound_read(mix,data,399)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_read(mix,data,400)==0 && data[0]==.5f && !data[1] && data[2]==-.5f && !data[3]);
    TEST(cosmic_sound_enter(second,mix)==0);
    TEST(cosmic_sound_read(second,expected,400)==0 && !memcmp(data,expected,sizeof data));
    TEST(cosmic_sound_step(second,NULL,0,400,NULL,&meter)==0 && !meter.active && !meter.releasing);
    TEST(cosmic_sound_read(second,expected,400)==0 && expected[0]>0 && expected[0]<.5f && !expected[480]);
    commands[0].flags|=1;
    TEST(cosmic_sound_step(second,commands,1,400,NULL,&meter)==0 && meter.active==1);
    TEST(cosmic_sound_enter(mix,second)==0);
    TEST(cosmic_sound_step(mix,NULL,0,400,NULL,&meter)==0 && meter.active==1);
    TEST(cosmic_sound_read(mix,expected,400)==0 && !memcmp(data,expected,sizeof data));
    commands[0].flags=0;
    TEST(cosmic_sound_step(mix,NULL,0,400,NULL,&meter)==0);
    n=cosmic_sound_size(mix);
    TEST(n && n<=sizeof original && cosmic_sound_capture(mix,original,n)==0);
    TEST(cosmic_sound_capture(mix,current,n+1)==COSMIC_SOUND_INVALID);
    commands[0]=(CosmicSoundCommand){0,8,COSMIC_SOUND_STOP,0,0,0,20,0};
    commands[1]=(CosmicSoundCommand){99,66,COSMIC_SOUND_PLAY,0,1,0,0,0};
    TEST(cosmic_sound_step(mix,commands,2,400,NULL,&meter)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_step(mix,commands,1025,400,NULL,&meter)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_step(mix,commands,1,401,NULL,&meter)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_step(mix,NULL,1,400,NULL,&meter)==COSMIC_SOUND_INVALID);
    commands[1].id=3;
    commands[1].pan=NAN;
    TEST(cosmic_sound_step(mix,commands,2,400,NULL,&meter)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_size(mix)==n && cosmic_sound_capture(mix,current,n)==0 && !memcmp(current,original,n));
    commands[1].pan=1;
    TEST(cosmic_sound_step(mix,commands,2,400,NULL,&meter)==0 && !meter.ignored &&
         !meter.active && !meter.releasing && meter.started==3);
    hash=meter.blockHash;
    TEST(cosmic_sound_read(mix,expected,400)==0 && expected[1]==pcm[1] && expected[4]!=0 && expected[40]==0);
    original[1]^=1;
    TEST(cosmic_sound_restore(mix,original,n)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_read(mix,data,400)==0 && !memcmp(expected,data,sizeof data));
    original[1]^=1;
    TEST(cosmic_sound_restore(mix,original,n)==0);
    TEST(cosmic_sound_read(mix,data,400)==COSMIC_SOUND_INVALID);
    TEST(cosmic_sound_step(mix,commands,2,400,NULL,&meter)==0 && meter.blockHash==hash &&
         cosmic_sound_read(mix,data,400)==0 && !memcmp(data,expected,sizeof data));
    success=1;
done:
    cosmic_sound_close(second);
    cosmic_sound_close(mix);
    cosmic_sound_release(bank);
    cosmic_sound_shutdown(output);
    return success;
}

int main(void) {
    for (unsigned i=0;i<512;++i) if (!lifecycle()) return 1;
    puts("C17 audio bridge passed 512 bank lifetimes, atomic rejection, two input formats, save and exact replay");
    return 0;
}
