#include <Interop/SaveBridge.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(CosmicSaveTarget)==32 && offsetof(CosmicSaveTarget,slot)==16,"target");
_Static_assert(sizeof(CosmicSaveRevision)==48 && offsetof(CosmicSaveRevision,digest)==16,"revision");
_Static_assert(sizeof(CosmicSaveSummary)==64 && offsetof(CosmicSaveSummary,records)==56,"summary");
_Static_assert(sizeof(CosmicSaveReceipt)==56 && offsetof(CosmicSaveReceipt,cleanupPending)==52,"receipt");
_Static_assert(sizeof(CosmicSaveRecord)==32 && offsetof(CosmicSaveRecord,length)==24,"row");

#define VERIFY(test) do { if (!(test)) { \
    fprintf(stderr,"Line %d failed (%s), last error %s\n",__LINE__,#test,cosmic_save_error()); \
    return 1; } } while (0)

int main(int argc,char** argv) {
    VERIFY(argc==3 && !strcmp(argv[1],"bridge") && cosmic_save_api()==COSMIC_SAVE_API);
    const char* root=argv[2];
    CosmicSaveTarget target={{0xff,0xee,0xcc,0xb7,0xcc,0xcc,0xab,0x55,0xad,0xbc,0xd3,0x07,0xa4,0x22,0x15,0x01},
                             UINT32_MAX,64,2048,0};
    CosmicSaveJob* job=NULL;
    CosmicSaveImage* image=NULL;
    CosmicSaveSummary metadata;
    CosmicSaveReceipt receipt;
    const CosmicSaveRevision empty={0};
    CosmicSaveRecord entries[]={{1,0,1,0,0,0},{1,45,2,0,10,0},{UINT64_MAX,UINT64_MAX,UINT32_MAX,10,11,0}};
    uint32_t first,total;
    uint8_t bytes[256]={0};
    uint8_t payload[21];
    for (uint32_t i=0;i<21;++i) payload[i]=(uint8_t)(i*231);
    VERIFY(cosmic_save_read(root,&target,NULL,&metadata,&image)==0 && !image && !metadata.revision.latest);
    VERIFY(cosmic_save_job(NULL)==COSMIC_SAVE_INVALID);
    VERIFY(cosmic_save_job(&job)==0 && job);
    cosmic_save_cancel(job);
    VERIFY(cosmic_save_read(root,&target,job,&metadata,&image)==COSMIC_SAVE_CANCELLED && !image);
    VERIFY(cosmic_save_layout(UINT32_MAX,0,&first,&total)==COSMIC_SAVE_LIMIT && !first && !total);
    VERIFY(cosmic_save_layout(3,21,&first,&total)==0 && first==160 && total==213);
    memcpy(bytes+first,payload,sizeof(payload));
    CosmicSaveRecord detached[3];
    VERIFY(cosmic_save_pack(&target,37,entries,3,bytes,total)==0);
    VERIFY(cosmic_save_unpack(&target,bytes,total,detached,3,&metadata)==0 && metadata.records==3 &&
        metadata.payload==21 && metadata.tick==37 && !metadata.revision.latest);
    VERIFY(!memcmp(detached,entries,sizeof(detached)) && !memcmp(payload,bytes+first,21));
    VERIFY(cosmic_save_unpack(&target,bytes,total,detached,2,&metadata)==COSMIC_SAVE_LIMIT);
    bytes[total-1]^=1;
    VERIFY(cosmic_save_unpack(&target,bytes,total,detached,3,&metadata)==COSMIC_SAVE_CORRUPT);
    bytes[total-1]^=1;
    target.game[0]^=1;
    VERIFY(cosmic_save_unpack(&target,bytes,total,detached,3,&metadata)==COSMIC_SAVE_INCOMPATIBLE);
    target.game[0]^=1;
    VERIFY(cosmic_save_commit(root,&target,job,&empty,0,entries,3,bytes,total,&receipt)==COSMIC_SAVE_CANCELLED);
    cosmic_save_end(job);
    VERIFY(cosmic_save_job(&job)==0);
    for (int i=0;i<6;++i) {
        CosmicSaveRecord bad[3];
        memcpy(bad,entries,sizeof(bad));
        if (i==0) bad[0].version=0;
        if (i==1) bad[1].owner=0;
        if (i==2) bad[2].length=12;
        if (i==3) bad[2].length=10;
        if (i==4) bad[1].offset=UINT32_MAX;
        if (i==5) bad[2].reserved=1;
        VERIFY(cosmic_save_commit(root,&target,NULL,&empty,0,bad,3,bytes,total,&receipt)==COSMIC_SAVE_INVALID);
        VERIFY(!receipt.revision.latest && !memcmp(payload,bytes+first,sizeof(payload)));
    }
    VERIFY(cosmic_save_read(root,&target,NULL,&metadata,&image)==0 && !image);
    VERIFY(cosmic_save_commit(root,&target,job,&empty,UINT64_MAX,entries,3,bytes,total,&receipt)==0);
    VERIFY(receipt.revision.latest==1 && receipt.revision.selected==1 && !receipt.syncPending && !receipt.cleanupPending);
    VERIFY(!memcmp(bytes,"COSMSAVE",8) && !memcmp(bytes+16,target.game,16) && !memcmp(payload,bytes+first,21));
    VERIFY(!memcmp(receipt.revision.digest,bytes+total-32,32));
    VERIFY(cosmic_save_read(root,&target,NULL,&metadata,&image)==0 && image);
    VERIFY(metadata.records==3 && metadata.payload==21 && metadata.tick==UINT64_MAX);
    VERIFY(!memcmp(&metadata.revision,&receipt.revision,sizeof(metadata.revision)));
    VERIFY(cosmic_save_commit(root,&target,NULL,&empty,0,entries,3,bytes,total,&receipt)==COSMIC_SAVE_STALE);
    VERIFY(!receipt.revision.latest);
    VERIFY(cosmic_save_layout(0,0,&first,&total)==0 && first==64 && total==96);
    VERIFY(cosmic_save_commit(root,&target,NULL,&metadata.revision,1,NULL,0,bytes,total,&receipt)==0);
    VERIFY(receipt.revision.latest==2);
    CosmicSaveRecord copy[3];
    VERIFY(cosmic_save_copy(image,copy,3,bytes,20)==COSMIC_SAVE_INVALID);
    VERIFY(cosmic_save_copy(image,copy,2,bytes,21)==COSMIC_SAVE_INVALID);
    VERIFY(cosmic_save_copy(image,copy,3,NULL,21)==COSMIC_SAVE_INVALID);
    VERIFY(cosmic_save_copy(image,copy,3,bytes,21)==0);
    VERIFY(!memcmp(copy,entries,sizeof(copy)) && !memcmp(payload,bytes,21));
    cosmic_save_close(image);
    VERIFY(cosmic_save_read(root,&target,job,&metadata,&image)==0 && image);
    VERIFY(metadata.revision.latest==2 && !metadata.records && !metadata.payload && metadata.tick==1);
    VERIFY(cosmic_save_copy(image,NULL,0,NULL,0)==0);
    cosmic_save_close(image);
    cosmic_save_end(job);
    cosmic_save_close(NULL);
    cosmic_save_end(NULL);
    puts("C17 save bridge in-place layout, cancellation, stale writers, independent copies and empty generations passed");
    return 0;
}
