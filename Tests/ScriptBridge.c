#include <Interop/Runtime.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) && defined(_MSC_VER)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

// Compile as a client of the DLL. C++ and C# agree on sizes separately.
// Check offsets of the borrowed pointers here and read data through them.
_Static_assert(offsetof(CosmicCall, rows) == 48, "script row pointer");
_Static_assert(sizeof(CosmicMemory)==31*sizeof(uint64_t),"memory snapshot layout");
_Static_assert(sizeof(CosmicTickInput) == 24 && offsetof(CosmicTickInput,held) == 8 &&
               offsetof(CosmicTickInput,pulses) == 16, "recorded tick layout");
_Static_assert(offsetof(CosmicCreation, scripts) == 136, "attachment pointer");
_Static_assert(offsetof(CosmicObject, name) == 200, "object name pointer");
_Static_assert(sizeof(CosmicScenePhysics)==40 && offsetof(CosmicCall,physics)==144,"Scene physics ABI");
_Static_assert(sizeof(CosmicRowUpdates)==16 && offsetof(CosmicCall,updates)==152,"Fixed update mask");
_Static_assert(sizeof(CosmicCallbackMetrics)==120 && offsetof(CosmicCallbackMetrics,slowPhase)==80,"callback metrics");
_Static_assert(sizeof(CosmicProfilePage)==40 && offsetof(CosmicProfilePage,mode)==36,"profile page layout");
_Static_assert(sizeof(CosmicTickSample)==200 && offsetof(CosmicTickSample,callbacks)==80,"tick profile layout");
_Static_assert(offsetof(CosmicCall,metrics)==160,"profile destination");
_Static_assert(sizeof(CosmicRowVisibility)==2 && offsetof(CosmicCall,visibility)==176,"script visual flags");
_Static_assert(offsetof(CosmicObject,hidden)==68,"observed visibility");
_Static_assert(sizeof(CosmicPoolRule)==16 && sizeof(CosmicSpawnEntry)==16,"Pool layout");
_Static_assert(sizeof(CosmicSpawnTable)==24 && offsetof(CosmicCall,spawns)==184,"Pool table layout");
_Static_assert(sizeof(CosmicStartup)==16 && offsetof(CosmicCall,startup)==192,"Startup options");
_Static_assert(sizeof(CosmicCall) == 200 && offsetof(CosmicCall,bodies) == 128 && offsetof(CosmicCall,fields) == 72 &&
               offsetof(CosmicCall,held) == 88 && offsetof(CosmicCall,journal) == 112, "script dispatch layout");
_Static_assert(sizeof(CosmicLogEntry) == 632 && offsetof(CosmicLogEntry,message) == 120 &&
               sizeof(CosmicLogPage) == 32 && offsetof(CosmicLogPage,count) == 24, "diagnostic layout");
_Static_assert(sizeof(CosmicField) == 32 && offsetof(CosmicField,value) == 16 &&
               offsetof(CosmicField,value.reference.row) == 24, "script field layout");
_Static_assert(sizeof(CosmicCreation) == 176 && offsetof(CosmicCreation,body)==168 && offsetof(CosmicCreation,fields) == 152, "creation layout");
_Static_assert(sizeof(CosmicFieldPatch) == 40 && offsetof(CosmicFieldPatch,reset) == 24, "patch layout");
_Static_assert(sizeof(CosmicFieldEdit) == 32 && offsetof(CosmicFieldEdit,fields) == 16, "edit layout");
_Static_assert(sizeof(CosmicObject) == 224 && offsetof(CosmicObject,body)==216, "inspection layout");
_Static_assert(sizeof(CosmicRigidBody)==88 && offsetof(CosmicRigidBody,mass)==56, "body layout");
_Static_assert(sizeof(CosmicBodyEdit)==104 && offsetof(CosmicBodyEdit,settings)==16, "body edit layout");
_Static_assert(sizeof(CosmicInitialBody)==96 && offsetof(CosmicInitialBody,settings)==8, "body startup layout");
_Static_assert(sizeof(CosmicSnapshotKey) == 40 && offsetof(CosmicSnapshotKey, document) == 8, "preview key layout");
_Static_assert(sizeof(CosmicModelInfo)==64 && offsetof(CosmicModelInfo,file)==40,"model index layout");
_Static_assert(sizeof(CosmicModelRequest)==80 && offsetof(CosmicModelRequest,project)==48,"model request layout");
_Static_assert(sizeof(CosmicModelPreview)==56 && offsetof(CosmicModelPreview,bytes)==32,"model preview layout");
_Static_assert(sizeof(CosmicLibraryInfo) == 144 && offsetof(CosmicLibraryInfo, models) == 112 &&
               offsetof(CosmicLibraryInfo, cacheState) == 120 && offsetof(CosmicLibraryInfo, cacheWrittenBytes) == 136 &&
               offsetof(CosmicLibraryInfo, chartDensity) == 44 &&
               offsetof(CosmicLibraryInfo, hashOnlyBytes) == 104 &&
               offsetof(CosmicLibraryInfo, payloadBytes) == 88 && offsetof(CosmicLibraryInfo, pixelStreams) == 100 &&
               offsetof(CosmicLibraryInfo, imageScratchPeak) == 80 &&
               offsetof(CosmicLibraryInfo, chartBytes) == 48 && offsetof(CosmicLibraryInfo, chartsBaked) == 64,
               "library info layout");
_Static_assert(sizeof(CosmicSourceFile) == 24 && offsetof(CosmicSourceFile, digest) == 8, "source layout");
_Static_assert(sizeof(CosmicOrigin) == 96 && offsetof(CosmicOrigin, files) == 8 &&
               offsetof(CosmicOrigin, storageOwner) == 88 &&
               offsetof(CosmicOrigin, lower) == 56 && offsetof(CosmicOrigin, cutoff) == 80, "provenance layout");

struct Probe {
    uint64_t generation, tick;
    int started, stopped;
    CosmicRuntime* runtime;
};

static int32_t run(void* context, const CosmicCall* call) {
    struct Probe* test = context;
    const CosmicJournal log = call->journal;
    if (!log.context || !log.write || call->updates || call->spawns || call->physics || call->bodyCount || call->reservedBodies || call->bodies) return 1;
    const uint64_t high = UINT64_C(1) << 63;
    if (call->phase != 1 && (call->held || call->pressed || call->released)) return 1;
    if (call->version != COSMIC_SCRIPT_VERSION || !call->generation ||
        call->rowCount != 3 || call->bindingCount != 2 || call->rows[2].id != 5 ||
        call->rows[0].id != 1 || call->rows[1].id != 2 ||
        call->bindings[0].script != 1001 || call->bindings[1].script != 1002) return 1;
    if (call->phase == 2) {
        if (call->visibility) return 1;
    } else {
        const unsigned hidden = call->phase && (call->tick & 1);
        if (!call->visibility || call->visibility[0].hidden != hidden ||
            call->visibility[0].localVisible == hidden || !call->visibility[2].localVisible) return 1;
        call->visibility[0].localVisible = (uint8_t)(call->tick & 1);
        call->visibility[2].localVisible = 0; /* read-only target */
    }
    if (call->phase == 0) {
        CosmicLogPage query;
        if (!cosmic_read_log(test->runtime,0,NULL,0,&query)) return 1;
        if (!log.write(NULL,0,COSMIC_LOG_START,0,"a",1,0) ||
            !log.write(log.context,0,COSMIC_LOG_FIXED,0,"a",1,0) ||
            !log.write(log.context,0,COSMIC_LOG_START,3,"a",1,0) ||
            !log.write(log.context,0,COSMIC_LOG_START,0,"a",1,4) ||
            !log.write(log.context,0,COSMIC_LOG_START,0,"a",1,COSMIC_LOG_FAILURE) ||
            !log.write(log.context,0,COSMIC_LOG_START,0,"a",513,0) ||
            !log.write(log.context,0,COSMIC_LOG_START,0,NULL,1,0) ||
            !log.write(log.context,0,COSMIC_LOG_START,0,"\xc0\x80",2,0) ||
            !log.write(log.context,0,COSMIC_LOG_START,0,"a\0b",3,0) ||
            !log.write(log.context,2,COSMIC_LOG_START,0,"a",1,0) ||
            !log.write(log.context,UINT32_MAX,COSMIC_LOG_START,0,"a",1,0)) return 1;
        call->rows[0].id = 99999; /* diagnostic identity comes from the host */
        if (log.write(log.context,0,COSMIC_LOG_START,COSMIC_LOG_INFO,"ok",2,0)) return 1;
        if (call->fieldCount != 2 || call->bindings[0].fieldCount != 2 || call->bindings[1].fieldCount ||
            !call->fields || call->fields[0].id != 31 || call->fields[0].kind != COSMIC_REFERENCE ||
            call->fields[0].value.reference.id != 5 || call->fields[0].value.reference.row != 2 ||
            call->fields[1].kind != COSMIC_TEXT || call->fields[1].value.text.size != 2 ||
            memcmp(call->fields[1].value.text.data,"\xce\xa9",2)) return 1;
        ++test->started;
        test->generation = call->generation;
        return call->tick != 0;
    }
    if (call->generation != test->generation) return 1;
    if (call->fieldCount || call->fields) return 1;
    if (call->phase == 2) {
        if (log.write(log.context,1,COSMIC_LOG_STOP,COSMIC_LOG_WARNING,"end",3,COSMIC_LOG_TRUNCATED)) return 1;
        ++test->stopped;
        return call->tick != test->tick;
    }
    if (call->phase != 1 || call->tick != ++test->tick || call->input.horizontal != 1) return 1;
    if (call->input.vertical != (test->tick == 6 ? -1.f : test->tick == 7 ? .5f : 0.f)) return 1;
    if (call->held != (test->tick <= 3 ? high | 1 : test->tick <= 5 ? 1 : 0) ||
        call->pressed != (test->tick == 1 ? high | 5 : test->tick == 4 ? 1 :
                          test->tick == 6 || test->tick == 7 ? high : 0) ||
        call->released != (test->tick == 1 ? 4 : test->tick == 4 || test->tick == 6 ? high | 1 :
                           test->tick == 7 ? high : 0)) return 1;
    call->rows[0].local.m[12] += 1;
    if (log.write(log.context,1,COSMIC_LOG_FIXED,COSMIC_LOG_INFO,"\xce\xa9",2,0)) return 1;
    call->rows[2].local.m[12] = 100; /* An unbound target is read-only. */
    return 0;
}

#define VERIFY(test) do { if (!(test)) { \
    fprintf(stderr,"Line %d: %s (%s)\n",__LINE__,#test,cosmic_error()); \
    goto failed; \
} } while (0)

struct BodyProbe {
    uint64_t object;
    uint32_t row, phases;
};

static int32_t simulate(void* context, const CosmicCall* call) {
    struct BodyProbe* p = context;
    if (call->phase > 2 || call->updates || call->reservedBodies || call->bindingCount!=2) return 1;
    const CosmicJournal log = call->journal;
    if (!call->phase) {
        if (!call->physics || call->physics->gravity.y!=-3 || call->physics->steps!=3 ||
            call->physics->maxCommands!=70 || call->physics->maxPairs!=4096) return 1;
        if (call->bodyCount!=1 || !call->bodies || call->bodies[0].reserved ||
            call->bodies[0].settings.mass!=3 || call->bodies[0].settings.size.x!=0.25f) return 1;
        p->row=call->bodies[0].row;
        if (p->row>=call->rowCount || call->rows[p->row].id != p->object || p->row==0) return 1;
        if (!log.write(log.context,COSMIC_BODY_SOURCE,COSMIC_LOG_PHYSICS,COSMIC_LOG_ERROR,"x",1,COSMIC_LOG_FAILURE) ||
            !log.write(log.context,COSMIC_BODY_SOURCE|p->row,COSMIC_LOG_START,COSMIC_LOG_ERROR,"x",1,COSMIC_LOG_FAILURE) ||
            !log.write(log.context,COSMIC_BODY_SOURCE|p->row,COSMIC_LOG_PHYSICS,COSMIC_LOG_INFO,"x",1,0) ||
            !log.write(log.context,COSMIC_BODY_SOURCE|call->rowCount,COSMIC_LOG_PHYSICS,COSMIC_LOG_ERROR,"x",1,COSMIC_LOG_FAILURE))
            return 1;
        call->rows[p->row].id = 99999;
        if (log.write(log.context,COSMIC_BODY_SOURCE|p->row,COSMIC_LOG_PHYSICS,COSMIC_LOG_ERROR,"x",1,COSMIC_LOG_FAILURE))
            return 1;
    } else {
        if (call->physics || call->bodyCount || call->bodies || p->row>=call->rowCount ||
            call->rows[p->row].id != p->object) return 1;
        if (call->phase==1) call->rows[p->row].local.m[13] += 4;
    }
    p->phases |= 1u<<call->phase;
    return 0;
}

_Static_assert(sizeof(CosmicPrefabInfo)==160 && offsetof(CosmicPrefabInfo,inputs)==48 &&
               offsetof(CosmicPrefabInfo,storageBytes)==152,"prefab metadata layout");
_Static_assert(sizeof(CosmicPrefabInput)==40 && offsetof(CosmicPrefabInput,object)==16,"input layout");
_Static_assert(sizeof(CosmicInstances)==48 && offsetof(CosmicInstances,migration)==16,"placement result");
_Static_assert(sizeof(CosmicPrefabPlacement)==88 && offsetof(CosmicPrefabPlacement,name)==16,"placement layout");

static int checkPrefabs(const char* path) {
    CosmicRuntime* runtime=NULL;
    CosmicPrefab* prefab=NULL;
    CosmicPrefabEncoding* buffer=NULL;
    const CosmicPrefabInfo* info=NULL;
    const uint8_t* data=NULL;
    const uint8_t project[16]={1}, asset[16]={2};
    const uint64_t targets[2]={2,4};
    const CosmicScriptRule schema[3]={{1001,0,0,0,0,0,0},{1001,7,COSMIC_REFERENCE,0,0,0,0},{1002,0,0,0,0,0,0}};
    CosmicStatus state={0};
    CosmicField field={0};
    CosmicObject item={0};
    CosmicPrefabPlacement batch[2]={0};
    CosmicInstances result={0};
    uint32_t size=0,written=0;
    field.kind=COSMIC_REFERENCE;
    field.script=1001;
    field.id=7;
    field.value.reference.id=3;
    VERIFY(!cosmic_open(path,NULL,1,&runtime) && !cosmic_status(runtime,&state));
    VERIFY(!cosmic_set_fields(runtime,state.stamp,1,1001,&field,1));
    VERIFY(cosmic_prefab_capture(runtime,state.stamp,1,project,asset,"Light",5,&prefab) && !prefab);
    VERIFY(!cosmic_status(runtime,&state));
    VERIFY(cosmic_prefab_capture(runtime,state.stamp,1,project,asset,"L\0t",3,&prefab) && !prefab);
    VERIFY(cosmic_prefab_capture(runtime,state.stamp,1,NULL,asset,"Lights",6,&prefab) && !prefab);
    VERIFY(cosmic_prefab_capture(runtime,state.stamp,1,project,asset,"Lights",6,NULL));
    VERIFY(!cosmic_prefab_capture(runtime,state.stamp,1,project,asset,"Lights",6,&prefab) && prefab);
    cosmic_close(runtime);
    runtime=NULL;
    info=cosmic_prefab_info(prefab);
    VERIFY(!cosmic_prefab_info(NULL) && info && info->inputCount==1 && info->objects==3 && info->scripts==2);
    VERIFY(info->storageBytes>sizeof(CosmicPrefabInfo)+sizeof(CosmicPrefabInput));
    VERIFY(info->inputs && !strcmp(info->inputs[0].name,"Camera") && !strcmp(info->inputs[0].source,"Turntable") &&
           info->inputs[0].script==1001 && info->inputs[0].object==1 && info->inputs[0].field==7 && info->inputs[0].uses==1);
    VERIFY(!strcmp(info->name,"Lights") && !memcmp(info->project,project,16) && !memcmp(info->id,asset,16));
    VERIFY(cosmic_prefab_encode(prefab,&buffer,&data,NULL) && !buffer && !data);
    VERIFY(!cosmic_prefab_encode(prefab,&buffer,&data,&size) && buffer && data && size);
    cosmic_prefab_close(prefab);
    prefab=NULL;
    VERIFY(cosmic_prefab_decode(data,size-1,&prefab) && !prefab);
    VERIFY(cosmic_prefab_decode(NULL,size,&prefab) && !prefab);
    VERIFY(cosmic_prefab_decode(data,size,NULL));
    VERIFY(!cosmic_prefab_decode(data,size,&prefab) && prefab);
    cosmic_prefab_encoding_close(buffer);
    buffer=NULL;
    info=cosmic_prefab_info(prefab);
    VERIFY(info && info->inputCount==1 && info->inputs[0].script==1001);
    VERIFY(!cosmic_open(path,NULL,1,&runtime) && !cosmic_status(runtime,&state));
    batch[1].parent=1;
    batch[1].flags=COSMIC_PREFAB_LOCAL|COSMIC_PREFAB_NAME;
    batch[1].name="Other";
    batch[1].nameBytes=5;
    batch[1].local=info->local;
    batch[1].local.m[12]=19;
    result.first=UINT64_MAX;
    VERIFY(cosmic_instantiate(runtime,state.stamp,asset,prefab,batch,2,targets,2,schema,3,&result));
    VERIFY(cosmic_instantiate(runtime,state.stamp,project,prefab,batch,2,NULL,2,schema,3,&result));
    VERIFY(cosmic_instantiate(runtime,state.stamp,project,prefab,batch,2,targets,1,schema,3,&result));
    VERIFY(cosmic_instantiate(runtime,state.stamp,project,prefab,batch,UINT32_MAX,targets,2,schema,3,&result));
    VERIFY(cosmic_instantiate(runtime,state.stamp,project,prefab,batch,2,targets,2,schema,2,&result));
    VERIFY(cosmic_instantiate(runtime,state.stamp,project,prefab,batch,2,targets,2,NULL,3,&result));
    VERIFY(cosmic_instantiate(runtime,state.stamp,project,prefab,batch,2,targets,2,schema,3,NULL));
    batch[0].flags=4;
    VERIFY(cosmic_instantiate(runtime,state.stamp,project,prefab,batch,2,targets,2,schema,3,&result));
    batch[0].flags=0;
    VERIFY(result.first==UINT64_MAX);
    VERIFY(!cosmic_instantiate(runtime,state.stamp,project,prefab,batch,2,targets,2,schema,3,&result));
    VERIFY(result.first==5 && result.count==2 && result.stride==3 && !result.migration.fields);
    VERIFY(cosmic_instantiate(runtime,state.stamp,project,prefab,batch,2,targets,2,schema,3,&result));
    cosmic_prefab_close(prefab);
    prefab=NULL;
    VERIFY(!cosmic_get_fields(runtime,5,1001,&field,1,&written) && written==1 && field.value.reference.id==2);
    VERIFY(!cosmic_get_fields(runtime,8,1001,&field,1,&written) && written==1 && field.value.reference.id==4);
    VERIFY(!cosmic_object(runtime,8,0,&item) && !strcmp(item.name,"Other") && item.parent==1 && item.local.m[12]==19);
    VERIFY(!cosmic_status(runtime,&state) && state.selection==5 && state.count==10);
    VERIFY(!cosmic_undo(runtime,state.stamp) && !cosmic_status(runtime,&state) && state.count==4);
    VERIFY(!cosmic_redo(runtime,state.stamp) && !cosmic_status(runtime,&state) && state.count==10);
    cosmic_close(runtime);
    return 0;
failed:
    cosmic_prefab_encoding_close(buffer);
    cosmic_prefab_close(prefab);
    cosmic_close(runtime);
    return 1;
}

struct TimingProbe {
    uint32_t mode, fail, confirmed;
    uint64_t generation;
};
static int32_t profileTick(void* context, const CosmicCall* call) {
    struct TimingProbe* probe=context;
    if (call->reservedProfile || (call->phase!=1 && (call->metrics || call->profileMode))) return 1;
    if (call->phase==0) probe->generation=call->generation;
    if (call->phase==COSMIC_COMMITTED) {
        ++probe->confirmed;
        return probe->fail==COSMIC_STAGE_CHECKPOINT;
    }
    if (call->phase!=1) return 0;
    if (call->profileMode!=probe->mode || !!call->metrics!=!!probe->mode || !call->rowCount) return 1;
    if (call->metrics) {
        if (call->metrics->fixedNs || call->metrics->managedBytes) return 1;
        call->metrics->fixedNs=call->tick;
        call->metrics->managedBytes=11;
    }
    call->rows[0].local.m[12]=probe->fail==COSMIC_STAGE_COMMIT ? NAN : (float)call->tick;
    if (probe->fail==COSMIC_STAGE_DISPATCH) return 1;
    return call->tick==1 ? COSMIC_NOTIFY_COMMIT : 0;
}

static int checkProfile(const char* path) {
    struct TimingProbe probe={0};
    CosmicRuntime* runtime=NULL;
    CosmicStatus state={0};
    CosmicProfilePage page={0};
    CosmicTickSample ring[COSMIC_PROFILE_PAGE];
    CosmicInput input={0};
    const uint32_t limit=COSMIC_PROFILE_HISTORY;
    VERIFY(!cosmic_open(path,NULL,1,&runtime) && !cosmic_status(runtime,&state));
    VERIFY(!cosmic_read_profile(runtime,0,NULL,0,&page) && !page.mode && !page.latest && !page.version);
    VERIFY(cosmic_read_profile(runtime,0,NULL,0,NULL));
    VERIFY(cosmic_read_profile(runtime,0,NULL,1,&page));
    VERIFY(cosmic_read_profile(runtime,0,ring,COSMIC_PROFILE_PAGE+1,&page));
    VERIFY(cosmic_read_profile(runtime,1,ring,1,&page));
    VERIFY(cosmic_set_profile(runtime,state.stamp,0,3,0));
    VERIFY(cosmic_set_profile(runtime,state.stamp,0,1,2));
    VERIFY(!cosmic_play(runtime,state.stamp,profileTick,&probe));
    VERIFY(cosmic_set_profile(runtime,state.stamp,0,1,0));
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_advance(runtime,state.stamp,2,input));
    VERIFY(!cosmic_read_profile(runtime,0,ring,1,&page) && !page.version && !page.count && probe.confirmed==1);
    VERIFY(!cosmic_status(runtime,&state));
    probe.mode=COSMIC_PROFILE_PHASES;
    VERIFY(!cosmic_set_profile(runtime,state.stamp,0,probe.mode,0));
    VERIFY(cosmic_set_profile(runtime,state.stamp,0,0,1));
    VERIFY(!cosmic_set_profile(runtime,state.stamp,1,probe.mode,0));
    VERIFY(!cosmic_advance(runtime,state.stamp,limit+3,input));
    VERIFY(!cosmic_read_profile(runtime,0,NULL,0,&page) && page.next==3 && page.missed==3 && page.latest==limit+3 &&
           !page.count && page.version==1 && page.mode==probe.mode);
    VERIFY(!cosmic_read_profile(runtime,0,ring,2,&page) && page.missed==3 && page.count==2 &&
           ring[0].sequence==4 && ring[0].tick==6 && ring[0].generation==probe.generation);
    VERIFY(!cosmic_read_profile(runtime,limit-3,ring,COSMIC_PROFILE_PAGE,&page) && page.count==6 && !page.missed);
    for (unsigned i=0;i<page.count;++i) {
        VERIFY(ring[i].sequence==limit-2+i && ring[i].tick==limit+i &&
               ring[i].mode==probe.mode && !ring[i].failedStage && ring[i].changes==1 &&
               ring[i].callbacks.fixedNs==ring[i].tick && ring[i].callbacks.managedBytes==11 &&
               !ring[i].checkpointNs && ring[i].bindings==2 && ring[i].rows==2);
    }
    VERIFY(!cosmic_status(runtime,&state));
    VERIFY(!cosmic_set_profile(runtime,state.stamp,1,COSMIC_PROFILE_OFF,1));
    VERIFY(!cosmic_read_profile(runtime,0,ring,4,&page) && !page.count && page.missed==limit+3 &&
           page.next==page.latest && page.version==2 && !page.mode);
    probe.mode=0;
    VERIFY(!cosmic_advance(runtime,state.stamp,1,input));
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_stop(runtime,state.stamp));
    probe.mode=COSMIC_PROFILE_SCRIPTS;
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_set_profile(runtime,state.stamp,2,probe.mode,0));
    for (probe.fail=COSMIC_STAGE_DISPATCH;probe.fail<=COSMIC_STAGE_CHECKPOINT;++probe.fail) {
        VERIFY(!cosmic_play(runtime,state.stamp,profileTick,&probe));
        VERIFY(!cosmic_status(runtime,&state) && cosmic_advance(runtime,state.stamp,1,input));
        VERIFY(!cosmic_status(runtime,&state) && !(state.flags&1));
        VERIFY(!cosmic_read_profile(runtime,page.next,ring,1,&page) && page.count==1 && !page.missed &&
               ring[0].failedStage==probe.fail && ring[0].mode==probe.mode &&
               ring[0].generation==probe.generation && ring[0].tick==1 && ring[0].callbacks.fixedNs==1);
    }
    VERIFY(probe.confirmed==2);
    VERIFY(!cosmic_set_profile(runtime,state.stamp,page.version,COSMIC_PROFILE_OFF,0));
    VERIFY(!cosmic_read_profile(runtime,limit+3,ring,5,&page) && page.count==3 && !page.missed &&
           page.latest==limit+6 && !page.mode && page.version==4);
    cosmic_close(runtime);
    return 0;
failed:
    cosmic_close(runtime);
    return 1;
}

static int32_t poolBatch(void* context, const CosmicCall* call) {
    uint32_t* phases = context;
    if (call->phase>2 || call->rowCount!=9 || call->bindingCount!=6 || !call->rows) return 1;
    *phases |= 1u<<call->phase;
    if (call->phase==0) {
        const CosmicSpawnTable* table = call->spawns;
        if (!table || table->count!=3 || !table->entries || !table->membership || table->reserved ||
            call->fieldCount!=3 || !call->fields || !call->visibility) return 1;
        for (uint32_t i=0;i<3;++i) {
            const CosmicSpawnEntry entry = table->entries[i];
            const uint32_t root = entry.rootRow;
            const uint32_t target = call->fields[i].value.reference.row;
            if (entry.prototype!=1 || entry.ordinal!=i || root!=2*i || target!=6+i ||
                table->membership[root]!=i || table->membership[root+1]!=i || table->membership[target]!=i ||
                call->rows[root].id!=(i ? 2+3*i : 1) || call->bindings[root].script!=1001 ||
                call->bindings[root+1].script!=1002 || call->fields[i].kind!=COSMIC_REFERENCE ||
                call->rows[target].id!=call->fields[i].value.reference.id ||
                call->visibility[root].hidden!=COSMIC_HIDDEN_SELF ||
                call->visibility[target].hidden!=COSMIC_HIDDEN_ANCESTOR) return 1;
        }
    } else {
        if (call->spawns || call->fields || call->fieldCount) return 1;
        if (call->phase==1) {
            if (!call->visibility || call->visibility[2].localVisible!=(call->tick>1)) return 1;
            call->visibility[2].localVisible=1;
            call->rows[2].local.m[12]=(float)call->tick;
        } else if (call->visibility) return 1;
    }
    return 0;
}

static int checkPools(const char* path) {
    CosmicRuntime* runtime=NULL;
    CosmicStatus state={0};
    CosmicObject item={0};
    CosmicPoolRule rules[2]={{1001,3,0},{1002,2,0}};
    CosmicField field={0};
    uint32_t phases=0,index=7654;
    field.script=1001;
    field.id=41;
    field.kind=COSMIC_REFERENCE;
    field.value.reference.id=4;
    VERIFY(!cosmic_open(path,NULL,1,&runtime) && !cosmic_status(runtime,&state));
    VERIFY(!cosmic_set_fields(runtime,state.stamp,1,1001,&field,1));
    VERIFY(!cosmic_status(runtime,&state));
    VERIFY(cosmic_spawn_index(runtime,state.stamp,1,&index) && index==7654);
    VERIFY(cosmic_play_pooled(runtime,state.stamp,poolBatch,&phases,NULL,1));
    VERIFY(cosmic_play_pooled(runtime,state.stamp,poolBatch,&phases,rules,0));
    VERIFY(cosmic_play_pooled(runtime,state.stamp,poolBatch,&phases,rules,UINT32_MAX));
    VERIFY(cosmic_play_pooled(runtime,state.stamp,poolBatch,&phases,rules,2)); /* nested template */
    rules[1].script=1001;
    VERIFY(cosmic_play_pooled(runtime,state.stamp,poolBatch,&phases,rules,2));
    rules[0].capacity=0;
    VERIFY(cosmic_play_pooled(runtime,state.stamp,poolBatch,&phases,rules,1));
    rules[0].capacity=3;
    rules[0].capacityField=41; /* A reference cannot supply a reservation count. */
    VERIFY(cosmic_play_pooled(runtime,state.stamp,poolBatch,&phases,rules,1));
    rules[0].capacityField=42; /* Missing overrides fall back to the class capacity. */
    VERIFY(!phases && !cosmic_play_pooled(runtime,state.stamp,poolBatch,&phases,rules,1) && phases==1);
    rules[0].capacity=42; /* Rules were borrowed only for the open call. */
    VERIFY(!cosmic_status(runtime,&state) && state.count==10);
    VERIFY(cosmic_spawn_index(runtime,state.stamp,1,NULL));
    VERIFY(cosmic_spawn_index(runtime,state.stamp,0,&index) && index==7654);
    VERIFY(cosmic_spawn_index(runtime,state.stamp,11,&index) && index==7654);
    for (uint32_t i=1;i<=10;++i) {
        VERIFY(!cosmic_spawn_index(runtime,state.stamp,i,&index));
        VERIFY(index==(i==3 ? UINT32_MAX : i<5 ? 0u : (i-5)/3+1));
    }
    VERIFY(!cosmic_object(runtime,5,0,&item) && item.hidden==COSMIC_HIDDEN_SELF);
    VERIFY(!cosmic_advance(runtime,state.stamp,256,(CosmicInput){0,0}) && phases==3);
    VERIFY(cosmic_spawn_index(runtime,state.stamp,5,&index) && index==2);
    VERIFY(!cosmic_object(runtime,5,0,&item) && !item.hidden && item.world.m[12]==256);
    VERIFY(!cosmic_object(runtime,1,0,&item) && item.hidden==COSMIC_HIDDEN_SELF && item.world.m[12]==0);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_stop(runtime,state.stamp) && phases==7);
    VERIFY(!cosmic_status(runtime,&state) && state.count==4 && cosmic_object(runtime,5,0,&item));
    VERIFY(!cosmic_object(runtime,1,0,&item) && !item.hidden);
    cosmic_close(runtime);
    return 0;
failed:
    cosmic_close(runtime);
    return 1;
}

struct Transition {
    uint64_t generation, tick;
    uint32_t starts, stops, reject, seenFailure;
    struct Transition* next;
    uint64_t held, pressed, released;
};

static int32_t transition(void* context, const CosmicCall* call) {
    struct Transition* t=context;
    if (call->phase>2 || !call->generation || !call->journal.write) return 1;
    if (call->phase==1) {
        t->held=call->held;
        t->pressed=call->pressed;
        t->released=call->released;
    } else if (call->held || call->pressed || call->released) return 1;
    if (!call->phase) {
        if (call->tick || t->starts++) return 1;
        t->generation=call->generation;
    } else {
        if (t->generation!=call->generation) return 1;
        if (call->phase==1 && call->tick!=++t->tick) return 1;
        if (call->phase==2 && (t->stops++ || call->tick!=t->tick ||
            (t->next && t->next->starts!=1))) return 1;
    }
    if (call->phase+1==t->reject) { ++t->seenFailure; return 1; }
    return 0;
}

static int checkLevels(const char* path) {
    CosmicRuntime *runtime=NULL,*other=NULL;
    CosmicLevel *load=NULL,*stale=NULL,*old=NULL,*orphan=NULL;
    CosmicSceneCopy *copy=NULL,*original=NULL;
    CosmicSnapshot *snapshot=NULL,*home=NULL;
    CosmicSnapshotKey snapKey={0},homeKey={0},lateKey={0};
    const size_t pathBytes=strlen(path), suffixBytes=sizeof(".scene.json")-1;
    char* catalog=malloc(pathBytes+sizeof(".assets.json"));
    CosmicStatus state={0},edit={0},peer={0};
    CosmicObject item={0};
    CosmicLevelInfo info={0};
    CosmicLevelInputs view={0},again={0};
    CosmicRow pendingRows[9]={0};
    CosmicLevelLimits limits={0};
    const CosmicScriptRule schema[3]={{1001,0,0,0,0,0,0},{1001,41,COSMIC_REFERENCE,0,0,0,0},{1002,0,0,0,0,0,0}};
    const CosmicPoolRule rule={1001,3,0};
    struct Transition first={0},bad={0},second={0},third={0},fourth={0},foreign={0},unused={0};
    struct Transition initial={0},declined={0};
    CosmicField field={0};
    uint32_t done=0,size=0,originalSize=0,failedStop=55,watch=0,member=0;
    const uint8_t *bytes=NULL,*originalBytes=NULL;
    field.script=1001;
    field.id=41;
    field.kind=COSMIC_REFERENCE;
    field.value.reference.id=4;
    VERIFY(catalog && pathBytes>=suffixBytes && !strcmp(path+(pathBytes-suffixBytes),".scene.json"));
    memcpy(catalog,path,pathBytes-suffixBytes);
    memcpy(catalog+pathBytes-suffixBytes,".assets.json",sizeof(".assets.json"));
    VERIFY(!cosmic_open(path,catalog,4,&runtime) && !cosmic_status(runtime,&state));
    VERIFY(cosmic_level_begin(runtime,state.stamp,NULL,&load) && !load);
    VERIFY(!cosmic_set_fields(runtime,state.stamp,1,1001,&field,1) && !cosmic_status(runtime,&state));
    VERIFY(!cosmic_copy_begin(runtime,state.stamp,&copy));
    VERIFY(!cosmic_copy_page(runtime,copy,&done) && done && !cosmic_copy_encode(copy,&bytes,&size));
    VERIFY(!cosmic_rename(runtime,state.stamp,1,"Home") && !cosmic_status(runtime,&edit));
    VERIFY(!cosmic_freeze(runtime,edit.stamp,&home) && !cosmic_snapshot_key(home,&homeKey));
    /* Restore directly in a private level. A rejected restore keeps the
       exact edit stamp. A successful one invalidates old preparations even
       when the operator immediately stops, without calling home scripts. */
    limits=(CosmicLevelLimits){size,UINT64_MAX,UINT64_MAX,UINT64_MAX,UINT64_MAX,
                              UINT64_MAX,UINT64_MAX,64,COSMIC_LEVEL_INITIAL|COSMIC_LEVEL_GAME_VIEW};
    VERIFY(!cosmic_level_begin(runtime,edit.stamp,&limits,&stale));
    VERIFY(!cosmic_level_prepare(stale,bytes,size,schema,3,NULL,0,&info));
    VERIFY(!cosmic_level_begin(runtime,edit.stamp,&limits,&load));
    VERIFY(!cosmic_level_prepare(load,bytes,size,schema,3,NULL,0,&info));
    declined.reject=1;
    VERIFY(cosmic_level_activate(runtime,edit.stamp,load,transition,&declined,&failedStop) &&
           declined.starts==1 && declined.stops==1 && failedStop==55);
    VERIFY(!cosmic_status(runtime,&state) && state.stamp.revision==edit.stamp.revision &&
           state.stamp.generation==edit.stamp.generation && !(state.flags&17));
    cosmic_level_close(load); load=NULL;
    VERIFY(!cosmic_level_begin(runtime,edit.stamp,&limits,&load));
    VERIFY(!cosmic_level_prepare(load,bytes,size,schema,3,NULL,0,&info));
    VERIFY(!cosmic_level_activate(runtime,edit.stamp,load,transition,&initial,&failedStop) && !failedStop);
    cosmic_level_close(load); load=NULL;
    VERIFY(!cosmic_status(runtime,&state) && (state.flags&17)==17 && !state.stamp.tick &&
           initial.starts==1 && !initial.stops && state.stamp.generation==initial.generation);
    VERIFY(cosmic_level_begin(runtime,state.stamp,&limits,&load) && !load);
    VERIFY(!cosmic_object(runtime,1,0,&item) && strcmp(item.name,"Home"));
    VERIFY(!cosmic_advance(runtime,state.stamp,3,(CosmicInput){0,0}) && initial.tick==3);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_stop(runtime,state.stamp) && initial.stops==1);
    VERIFY(!cosmic_status(runtime,&state) && state.stamp.revision!=edit.stamp.revision &&
           state.stamp.generation==edit.stamp.generation && (state.flags&2) && !(state.flags&17));
    VERIFY(!cosmic_object(runtime,1,0,&item) && !strcmp(item.name,"Home"));
    VERIFY(cosmic_level_activate(runtime,state.stamp,stale,transition,&unused,&failedStop) && !unused.starts);
    cosmic_level_close(stale); stale=NULL;
    edit=state;
    failedStop=55;
    limits=(CosmicLevelLimits){0};
    VERIFY(!cosmic_play(runtime,edit.stamp,transition,&first) && first.starts==1 && !first.tick);
    VERIFY(!cosmic_status(runtime,&state) && state.stamp.generation==first.generation && !(state.flags&16));
    VERIFY(cosmic_level_inputs(NULL,&view) && !view.rows && !view.generation);
    VERIFY(cosmic_level_begin(NULL,state.stamp,NULL,&load));
    VERIFY(cosmic_level_begin(runtime,state.stamp,NULL,NULL));
    VERIFY(cosmic_level_begin(runtime,state.stamp,&limits,&load) && !load);
    VERIFY(!cosmic_level_begin(runtime,state.stamp,NULL,&load));
    VERIFY(cosmic_level_inputs(load,NULL) && cosmic_level_inputs(load,&view) && !view.rows);
    VERIFY(cosmic_level_activate(runtime,state.stamp,load,transition,&unused,&failedStop) && failedStop==55);
    VERIFY(cosmic_level_prepare(load,bytes,size,NULL,0,NULL,1,&info));
    VERIFY(cosmic_level_prepare(load,bytes,size,schema,UINT32_MAX,NULL,0,&info));
    VERIFY(cosmic_level_prepare(load,bytes,size,schema,3,NULL,0,NULL));
    VERIFY(cosmic_level_prepare(load,bytes,size,NULL,0,NULL,0,&info) && !info.objects);
    cosmic_level_close(load); load=NULL;

    VERIFY(!cosmic_level_begin(runtime,state.stamp,NULL,&load));
    cosmic_level_cancel(load);
    VERIFY(cosmic_level_prepare(load,bytes,size,schema,3,NULL,0,&info) && !info.objects);
    cosmic_level_close(load); load=NULL;
    VERIFY(!cosmic_level_begin(runtime,state.stamp,NULL,&load));
    VERIFY(!cosmic_level_prepare(load,bytes,size,schema,3,&rule,1,&info));
    VERIFY(info.authored==4 && info.objects==10 && !info.bodies && info.instances==3 &&
           info.inputBytes==size && info.parserPeak && info.documentBytes && info.graphPeak>=info.graphBytes &&
           info.graphBytes && info.reserveBytes && info.indexBytes && info.scriptPeak && !info.assetBytes);
    limits=(CosmicLevelLimits){size,info.parserPeak,info.documentBytes,info.graphPeak,info.reserveBytes,
                              info.scriptPeak,0,10,0};
    VERIFY(cosmic_level_prepare(load,bytes,size,schema,3,&rule,1,&info));
    VERIFY(!cosmic_level_inputs(load,&view) && view.generation);
    cosmic_level_cancel(load);
    VERIFY(cosmic_level_inputs(load,&view) && !view.generation && !view.rows);
    VERIFY(cosmic_level_activate(runtime,state.stamp,load,poolBatch,&watch,&failedStop) && !watch);
    cosmic_level_close(load); load=NULL;

    --limits.scriptBytes;
    VERIFY(!cosmic_level_begin(runtime,state.stamp,&limits,&load));
    VERIFY(cosmic_level_prepare(load,bytes,size,schema,3,&rule,1,&info));
    cosmic_level_close(load); load=NULL;
    ++limits.scriptBytes;
    VERIFY(!cosmic_level_begin(runtime,state.stamp,&limits,&load));
    VERIFY(!cosmic_level_prepare(load,bytes,size,schema,3,&rule,1,&info));
    bad.reject=1;
    VERIFY(cosmic_level_activate(runtime,state.stamp,load,transition,&bad,&failedStop));
    VERIFY(cosmic_level_inputs(load,&view) && !view.generation);
    VERIFY(bad.starts==1 && bad.stops==1 && bad.seenFailure==1 && failedStop==55);
    VERIFY(cosmic_level_activate(runtime,state.stamp,load,transition,&unused,&failedStop));
    VERIFY(!first.stops && !cosmic_advance(runtime,state.stamp,7,(CosmicInput){0,0}) && first.tick==7);
    cosmic_level_close(load); load=NULL;

    VERIFY(!cosmic_status(runtime,&state) && state.stamp.tick==7);
    VERIFY(!cosmic_level_begin(runtime,state.stamp,NULL,&stale));
    VERIFY(!cosmic_level_prepare(stale,bytes,size,schema,3,NULL,0,&info));
    VERIFY(!cosmic_level_begin(runtime,state.stamp,&limits,&load));
    VERIFY(!cosmic_level_prepare(load,bytes,size,schema,3,&rule,1,&info));
    VERIFY(!cosmic_level_inputs(load,&view) && view.generation && view.generation!=state.stamp.generation &&
           view.rows && view.visibility && view.bindings && view.fields && view.rowCount==9 &&
           view.bindingCount==6 && view.fieldCount==3 && !view.bodyCount && !view.reserved &&
           !view.trackedRows && view.spawns.count==3 && view.spawns.entries && view.spawns.membership);
    for (uint32_t i=0;i<3;++i) {
        const uint32_t root=view.spawns.entries[i].rootRow;
        VERIFY(root==2*i && view.spawns.membership[root]==i && view.bindings[root].script==1001 &&
               view.fields[i].value.reference.row==6+i && view.rows[6+i].id==view.fields[i].value.reference.id &&
               view.visibility[root].hidden==COSMIC_HIDDEN_SELF && !view.visibility[root].localVisible &&
               view.visibility[6+i].hidden==COSMIC_HIDDEN_ANCESTOR && view.visibility[6+i].localVisible);
    }
    memcpy(pendingRows,view.rows,sizeof(pendingRows));
    VERIFY(!cosmic_open(path,NULL,1,&other) && !cosmic_status(other,&peer));
    VERIFY(!cosmic_play(other,peer.stamp,transition,&foreign) && !cosmic_status(other,&peer));
    VERIFY(cosmic_level_activate(other,peer.stamp,load,transition,&unused,&failedStop));
    VERIFY(!cosmic_level_begin(other,peer.stamp,NULL,&orphan));
    cosmic_close(other); other=NULL;
    VERIFY(!foreign.stops && !cosmic_level_prepare(orphan,bytes,size,schema,3,NULL,0,&info));
    VERIFY(cosmic_level_activate(runtime,state.stamp,orphan,transition,&unused,&failedStop));
    VERIFY(!cosmic_advance(runtime,state.stamp,3,(CosmicInput){0,0}) && first.tick==10);
    VERIFY(cosmic_level_activate(runtime,state.stamp,load,poolBatch,&watch,&failedStop) && !watch);
    VERIFY(!cosmic_status(runtime,&state));
    VERIFY(!cosmic_level_inputs(load,&again) && view.generation==again.generation && view.rows==again.rows &&
           view.fields==again.fields && !memcmp(pendingRows,again.rows,sizeof(pendingRows)));
    first.reject=3;
    VERIFY(!cosmic_level_activate(runtime,state.stamp,load,poolBatch,&watch,&failedStop) && failedStop==1);
    VERIFY(watch==1 && first.stops==1 && first.seenFailure==1 && !cosmic_status(runtime,&state));
    VERIFY((state.flags&17)==17 && state.count==10 && state.stamp.generation!=first.generation && !state.stamp.tick);
    VERIFY(state.stamp.generation==view.generation && cosmic_level_inputs(load,&view) && !view.generation);
    VERIFY(cosmic_level_activate(runtime,state.stamp,stale,transition,&unused,&failedStop));
    VERIFY(cosmic_level_activate(runtime,state.stamp,load,transition,&unused,&failedStop));
    VERIFY(!cosmic_spawn_index(runtime,state.stamp,5,&member) && member==1);
    VERIFY(!cosmic_advance(runtime,state.stamp,17,(CosmicInput){0,0}) && watch==3);
    VERIFY(!cosmic_status(runtime,&state) && state.stamp.tick==17);
    VERIFY(!cosmic_object(runtime,5,0,&item) && !item.hidden && item.world.m[12]==17);
    VERIFY(!cosmic_object(runtime,1,0,&item) && strcmp(item.name,"Home"));
    VERIFY(!cosmic_freeze(runtime,state.stamp,&snapshot) && !cosmic_snapshot_key(snapshot,&snapKey));
    VERIFY(memcmp(&snapKey,&homeKey,sizeof(homeKey)));
    VERIFY(!cosmic_copy_begin(runtime,state.stamp,&original) &&
           !cosmic_copy_page(runtime,original,&done) && done &&
           !cosmic_copy_encode(original,&originalBytes,&originalSize) && originalSize);
    VERIFY(originalSize!=size || memcmp(originalBytes,bytes,size));
    VERIFY(cosmic_rename(runtime,state.stamp,1,"Forbidden"));
    old=load; load=NULL;
    VERIFY(!cosmic_level_begin(runtime,state.stamp,NULL,&load));
    VERIFY(!cosmic_level_prepare(load,bytes,size,schema,3,NULL,0,&info));
    VERIFY(!cosmic_level_activate(runtime,state.stamp,load,transition,&second,&failedStop) && !failedStop);
    VERIFY(watch==7 && !cosmic_status(runtime,&state) && state.count==4 && !state.stamp.tick && (state.flags&17)==17);
    VERIFY(!cosmic_advance(runtime,state.stamp,2,(CosmicInput){0,0}) && second.tick==2);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_stop(runtime,state.stamp) && second.stops==1);
    VERIFY(!cosmic_status(runtime,&state) && !(state.flags&17) && (state.flags&2) && !state.stamp.tick);
    VERIFY(state.stamp.generation==edit.stamp.generation && state.selection==edit.selection);
    VERIFY(!cosmic_object(runtime,1,0,&item) && !strcmp(item.name,"Home"));
    VERIFY(!cosmic_undo(runtime,state.stamp) && !cosmic_object(runtime,1,0,&item) && strcmp(item.name,"Home"));
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_play(runtime,state.stamp,transition,&third));
    VERIFY(!cosmic_status(runtime,&state) && cosmic_level_activate(runtime,state.stamp,stale,transition,&unused,&failedStop));
    VERIFY(!unused.starts && !unused.stops);
    cosmic_level_close(stale); stale=NULL;
    VERIFY(!cosmic_level_begin(runtime,state.stamp,NULL,&stale));
    VERIFY(!cosmic_level_prepare(stale,bytes,size,schema,3,NULL,0,&info));
    /* Input changed after the candidate was prepared. Neither the old
       pulse nor a second press for a continued hold may leak across. */
    VERIFY(!cosmic_advance_actions(runtime,state.stamp,1,(CosmicInput){0,0},(UINT64_C(1)<<63)|1,8));
    VERIFY(!cosmic_status(runtime,&state) && third.tick==1 && third.pressed==((UINT64_C(1)<<63)|9));
    third.next=&fourth;
    fourth.reject=2;
    VERIFY(!cosmic_level_activate(runtime,state.stamp,stale,transition,&fourth,&failedStop) && !failedStop);
    VERIFY(third.starts==1 && third.stops==1);
    VERIFY(!cosmic_status(runtime,&state) &&
           cosmic_advance_actions(runtime,state.stamp,2,(CosmicInput){0,0},(UINT64_C(1)<<63)|2,4));
    VERIFY(fourth.held==((UINT64_C(1)<<63)|2) && fourth.pressed==6 && fourth.released==5);
    VERIFY(fourth.seenFailure==1 && fourth.stops==1 && !cosmic_status(runtime,&state));
    VERIFY(!(state.flags&17) && (state.flags&4) && state.stamp.generation==edit.stamp.generation);
    VERIFY(!cosmic_redo(runtime,state.stamp) && !cosmic_object(runtime,1,0,&item) && !strcmp(item.name,"Home"));
    printf("Switched play levels with %llu native row bytes, recovered failed startup and retirement, restored edit history\n",
           (unsigned long long)limits.scriptBytes);
    cosmic_close(runtime); runtime=NULL;
    VERIFY(!cosmic_snapshot_key(snapshot,&lateKey) && !memcmp(&snapKey,&lateKey,sizeof(lateKey)));
    cosmic_level_close(old); cosmic_level_close(load); cosmic_level_close(stale); cosmic_level_close(orphan);
    cosmic_copy_close(original); cosmic_copy_close(copy); cosmic_snapshot_close(snapshot);
    cosmic_snapshot_close(home); free(catalog);
    return 0;
failed:
    cosmic_close(other); cosmic_close(runtime);
    cosmic_level_close(old); cosmic_level_close(load); cosmic_level_close(stale); cosmic_level_close(orphan);
    cosmic_copy_close(original); cosmic_copy_close(copy); cosmic_snapshot_close(snapshot);
    cosmic_snapshot_close(home); free(catalog);
    return 1;
}

static int32_t idleScript(void* context,const CosmicCall* call) {
    (void)context;
    (void)call;
    return 0;
}

static int checkMemory(const char* path) {
    CosmicRuntime* runtime=NULL;
    CosmicStatus state={0};
    CosmicStatus checked={0};
    CosmicObject item={0};
    CosmicTransform change={0};
    CosmicMemory warm={0},current={0};
    CosmicInput input={0};
    VERIFY(!cosmic_open(path,NULL,2,&runtime) && !cosmic_status(runtime,&state));
    VERIFY(cosmic_read_memory(runtime,0,&warm) && cosmic_read_memory(runtime,sizeof(warm),NULL));
    VERIFY(!cosmic_status(runtime,&checked) && !memcmp(&checked.stamp,&state.stamp,sizeof(CosmicStamp)));
    VERIFY(!cosmic_read_memory(runtime,sizeof(warm),&warm) && !warm.scratch && !warm.scratchReserved &&
           !warm.gpuSubmission && !warm.trace && warm.objects==4 && warm.historyLimit && warm.scratchLimit);
    VERIFY(!cosmic_object(runtime,1,0,&item));
    change.id=item.id;
    change.parent=item.parent;
    change.local=item.local;
    for (unsigned i=0;i<512;++i) {
        change.local.m[12]=item.local.m[12]+(float)(1+i%2);
        VERIFY(!cosmic_status(runtime,&state) && !cosmic_transforms(runtime,state.stamp,&change,1));
        VERIFY(!cosmic_status(runtime,&state) && !cosmic_undo(runtime,state.stamp));
        VERIFY(!cosmic_status(runtime,&state) && !cosmic_redo(runtime,state.stamp));
        VERIFY(!cosmic_read_memory(runtime,sizeof(current),&current));
        if (!i) warm=current;
        VERIFY(!current.scratch && current.scratchReserved==warm.scratchReserved &&
               current.scratchAllocations==warm.scratchAllocations && !current.scratchFailures &&
               current.scratchPeak && current.scratchReserved<=current.scratchLimit &&
               current.history && current.history<=current.historyLimit);
    }
    VERIFY(current.scratchRequests>=512 && current.scratchAllocations==1);
    change.id=UINT64_MAX;
    VERIFY(!cosmic_status(runtime,&state) && cosmic_transforms(runtime,state.stamp,&change,1));
    VERIFY(!cosmic_read_memory(runtime,sizeof(warm),&warm) && !warm.scratch && warm.history==current.history);
    for (unsigned i=0;i<128;++i) {
        VERIFY(!cosmic_play(runtime,state.stamp,idleScript,&current));
        VERIFY(!cosmic_status(runtime,&state) && !cosmic_advance(runtime,state.stamp,4,input));
        VERIFY(!cosmic_status(runtime,&state) && state.stamp.tick==4 && !cosmic_stop(runtime,state.stamp));
        VERIFY(!cosmic_status(runtime,&state) && !cosmic_read_memory(runtime,sizeof(current),&current));
        if (!i) warm=current;
        VERIFY(current.tracked==warm.tracked && current.blocks==warm.blocks && !current.failures &&
               !current.scratch && current.history==warm.history && !state.stamp.tick && !(state.flags&1));
    }
    printf("512 transform/undo/redo cycles, 128 play cycles. Scratch reserved %llu, upstream %llu, stopped bytes %llu.\n",
           (unsigned long long)current.scratchReserved,(unsigned long long)current.scratchAllocations,
           (unsigned long long)current.tracked);
    cosmic_close(runtime);
    return 0;
failed:
    cosmic_close(runtime);
    return 1;
}

static int checkBursts(const char* path) {
    enum { width=1024, batches=4, total=width*batches };
    CosmicRuntime* runtime=NULL;
    CosmicStatus state={0};
    CosmicMemory use={0};
    CosmicCreation* items=calloc(width,sizeof(CosmicCreation));
    CosmicTransform* poses=calloc(total,sizeof(CosmicTransform));
    VERIFY(items && poses && !cosmic_open(path,NULL,2,&runtime));
    for (unsigned i=0;i<width;++i) {
        items[i].parentIndex=UINT32_MAX;
        items[i].name="Burst";
        items[i].nameBytes=5;
        items[i].local.m[0]=items[i].local.m[5]=items[i].local.m[10]=items[i].local.m[15]=1;
    }
    for (unsigned round=0;round<4;++round) {
        for (unsigned batch=0;batch<batches;++batch) {
            uint64_t first=0;
            VERIFY(!cosmic_status(runtime,&state));
            VERIFY(!cosmic_create_batch(runtime,state.stamp,items,width,&first));
            for (unsigned i=0;i<width;++i) {
                CosmicTransform* pose=poses+batch*width+i;
                pose->id=first+i;
                pose->local=items[i].local;
                pose->local.m[12]=(float)(1+i);
            }
        }
        VERIFY(!cosmic_status(runtime,&state) && state.count==total+4);
        VERIFY(!cosmic_transforms(runtime,state.stamp,poses,total));
        VERIFY(!cosmic_read_memory(runtime,sizeof(use),&use) && use.scratchPeak>=total*sizeof(CosmicTransform) &&
               !use.scratch && use.scratchReserved<=65536 && !use.scratchFailures);
        for (unsigned i=0;i<=batches;++i)
            VERIFY(!cosmic_status(runtime,&state) && !cosmic_undo(runtime,state.stamp));
        VERIFY(!cosmic_status(runtime,&state) && state.count==4);
    }
    printf("Four 4096-object bursts, scratch peak %llu, reserved after return %llu.\n",
           (unsigned long long)use.scratchPeak,(unsigned long long)use.scratchReserved);
    cosmic_close(runtime);
    free(poses);
    free(items);
    return 0;
failed:
    cosmic_close(runtime);
    free(poses);
    free(items);
    return 1;
}

static int checkScene(const char* path) {
    struct Probe test = {0};
    CosmicLogEntry log[COSMIC_LOG_PAGE+1];
    CosmicLogPage page;
    CosmicRuntime* runtime = NULL;
    CosmicSceneLoad* load = NULL;
    CosmicSceneCopy* copy = NULL;
    CosmicStatus state = {0};
    CosmicObject item = {0};
    CosmicCreation group[2] = {0};
    CosmicField settings[2] = {0}, readback[2] = {0};
    uint32_t reset[] = {31,32};
    CosmicFieldPatch patches[2] = {{1,1001,settings,NULL,1,1},{2,1002,NULL,reset,0,1}};
    CosmicFieldEdit replacements[2] = {{1,1001,settings,2,0},{2,1002,NULL,0,0}};
    uint32_t written = 0;
    CosmicInput input = {1,0};
    CosmicTickInput samples[3] = { {{1,-1},0,UINT64_C(1)<<63}, {{1,.5f},0,UINT64_C(1)<<63},
                                   {{1,2},0,0} };
    uint64_t created = 0;
    CosmicStamp edit, play;
    VERIFY(cosmic_version() == COSMIC_SCRIPT_VERSION);
    VERIFY((cosmic_script_options() & COSMIC_IDLE_FIXED) != 0);
    VERIFY(!checkPrefabs(path));
    VERIFY(!checkProfile(path));
    VERIFY(!checkMemory(path));
    VERIFY(!checkBursts(path));
    VERIFY(!checkPools(path));
    VERIFY(!checkLevels(path));
    VERIFY(!cosmic_open(path,NULL,1,&runtime) && runtime != NULL);
    test.runtime = runtime;
    VERIFY(cosmic_read_log(NULL,0,NULL,0,&page));
    VERIFY(cosmic_read_log(runtime,0,NULL,1,&page));
    VERIFY(cosmic_read_log(runtime,0,log,COSMIC_LOG_PAGE+1,&page));
    VERIFY(cosmic_read_log(runtime,0,log,1,NULL));
    VERIFY(!cosmic_read_log(runtime,0,NULL,0,&page) && !page.count && !page.missed && !page.latest);
    VERIFY(!cosmic_status(runtime,&state) && state.count == 4 && state.stamp.tick == 0);
    _Static_assert(sizeof(CosmicScriptRule)==40 && offsetof(CosmicScriptRule,target)==32, "Script rule ABI");
    _Static_assert(sizeof(CosmicScriptMigration)==32, "Migration ABI");
    const CosmicScriptRule schema[] = {{1001,0,0,0,0,0,0},{1002,0,0,0,0,0,0}};
    CosmicScriptRule invalidRule = schema[0];
    invalidRule.reserved = 1;
    VERIFY(cosmic_refresh_scripts(runtime,state.stamp,&invalidRule,1) && strstr(cosmic_error(),"Reserved"));
    CosmicScriptMigration report;
    VERIFY(cosmic_script_migration(runtime,NULL));
    VERIFY(!cosmic_script_migration(runtime,&report) && !report.objects && !report.fields &&
           !report.historyValues && !report.states);
    VERIFY(cosmic_refresh_scripts(runtime,state.stamp,NULL,2));
    VERIFY(cosmic_refresh_scripts(runtime,state.stamp,schema,1) && strstr(cosmic_error(),"1002"));
    VERIFY(!cosmic_refresh_scripts(runtime,state.stamp,schema,2));
    VERIFY(cosmic_refresh_scripts(runtime,state.stamp,schema,2) && strstr(cosmic_error(),"Stale"));
    VERIFY(!cosmic_status(runtime,&state));
    edit = state.stamp;
    for (int i = 0; i < 2; ++i) {
        group[i].local.m[0] = group[i].local.m[5] = group[i].local.m[10] = group[i].local.m[15] = 1;
        group[i].name = i ? "Pivot" : "Child";
        group[i].nameBytes = 5;
    }
    group[0].parentIndex = 1;
    group[1].parentIndex = UINT32_MAX;
    group[1].parent = 1;
    // An invalid second item must leave the entire command retryable.
    group[1].reserved = 1;
    VERIFY(cosmic_create_batch(runtime,edit,group,2,&created));
    group[1].reserved = 0;
    VERIFY(!cosmic_create_batch(runtime,edit,group,2,&created) && created == 5);
    VERIFY(cosmic_create_batch(runtime,edit,group,2,&created) && strstr(cosmic_error(),"Stale") != NULL);
    VERIFY(!cosmic_status(runtime,&state) && state.count == 6 && state.selection == 5);
    VERIFY(!cosmic_object(runtime,created,0,&item) && !strcmp(item.name,"Child") && item.parent == 6);
    settings[0].script = settings[1].script = 1001;
    settings[0].id = 32;
    settings[0].kind = COSMIC_TEXT;
    settings[0].value.text.size = 2;
    settings[0].value.text.data = "\xce\xa9";
    settings[1].id = 31;
    settings[1].kind = COSMIC_REFERENCE;
    settings[1].value.reference.id = 7;
    VERIFY(cosmic_set_fields(runtime,state.stamp,1,1001,settings,2));
    settings[1].value.reference.id = 5;
    VERIFY(cosmic_set_fields_batch(runtime,state.stamp,NULL,1));
    VERIFY(cosmic_set_fields_batch(runtime,state.stamp,replacements,262145));
    replacements[1].reserved = 1;
    VERIFY(cosmic_set_fields_batch(runtime,state.stamp,replacements,2));
    replacements[1].reserved = 0;
    replacements[1].object = 5;
    VERIFY(cosmic_set_fields_batch(runtime,state.stamp,replacements,2));
    VERIFY(!cosmic_get_fields(runtime,1,1001,NULL,0,&written) && !written);
    replacements[1].object = 2;
    VERIFY(!cosmic_set_fields_batch(runtime,state.stamp,replacements,2));
    VERIFY(cosmic_set_fields(runtime,state.stamp,1,1001,NULL,0));
    VERIFY(cosmic_get_fields(runtime,1,1001,readback,1,&written));
    VERIFY(!cosmic_get_fields(runtime,1,1001,readback,2,&written) && written == 2 &&
           readback[0].id == 31 && readback[0].value.reference.id == 5 && readback[0].value.reference.row == UINT32_MAX);
    VERIFY(!cosmic_status(runtime,&state));
    VERIFY(cosmic_patch_fields_batch(runtime,state.stamp,NULL,1));
    VERIFY(cosmic_patch_fields_batch(runtime,state.stamp,patches,0));
    VERIFY(cosmic_patch_fields_batch(runtime,state.stamp,patches,262145));
    VERIFY(cosmic_patch_fields_batch(runtime,state.stamp,patches,1));
    patches[0].reset = reset;
    patches[0].resetCount = UINT32_MAX;
    VERIFY(cosmic_patch_fields_batch(runtime,state.stamp,patches,1));
    patches[0].resetCount = 2;
    VERIFY(cosmic_patch_fields_batch(runtime,state.stamp,patches,1));
    patches[0].resetCount = 1;
    patches[1].object = 5;
    VERIFY(cosmic_patch_fields_batch(runtime,state.stamp,patches,2));
    VERIFY(!cosmic_get_fields(runtime,1,1001,readback,2,&written) && written==2);
    patches[1].object = 2;
    VERIFY(!cosmic_patch_fields_batch(runtime,state.stamp,patches,2));
    VERIFY(cosmic_patch_fields_batch(runtime,state.stamp,patches,2));
    VERIFY(!cosmic_get_fields(runtime,1,1001,readback,1,&written) && written==1 && readback[0].id==32);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_undo(runtime,state.stamp));
    VERIFY(!cosmic_status(runtime,&state));
    VERIFY(!cosmic_get_fields(runtime,1,1001,readback,2,&written) && written==2 && readback[0].id==31);
    VERIFY(!cosmic_play(runtime,state.stamp,run,&test) && test.started == 1);
    VERIFY(!cosmic_object(runtime,1,0,&item) && item.hidden==COSMIC_HIDDEN_SELF);
    VERIFY(!cosmic_read_log(runtime,0,log,5,&page) && page.next==1 && page.latest==1 &&
           page.count==1 && !page.missed && log[0].object==1 && log[0].script==1001 &&
           !log[0].tick && log[0].generation==test.generation && log[0].phase==COSMIC_LOG_START &&
           log[0].messageBytes==2 && !memcmp(log[0].message,"ok",2));
    VERIFY(!cosmic_status(runtime,&state) && (state.flags&1));
    VERIFY(cosmic_refresh_scripts(runtime,state.stamp,schema,2) && strstr(cosmic_error(),"playing"));
    play = state.stamp;
    VERIFY(cosmic_advance_actions(runtime,play,0,input,UINT64_MAX,0));
    VERIFY(!cosmic_advance_actions(runtime,play,3,input,(UINT64_C(1)<<63) | 1,4));
    VERIFY(cosmic_advance_actions(runtime,play,1,input,0,UINT64_MAX));
    VERIFY(!cosmic_status(runtime,&state) && state.stamp.tick == 3);
    VERIFY(!cosmic_object(runtime,1,0,&item) && !item.hidden);
    VERIFY(!cosmic_advance_actions(runtime,state.stamp,2,input,1,1));
    VERIFY(!cosmic_status(runtime,&state) && state.stamp.tick == 5);
    VERIFY(cosmic_advance_samples(runtime,state.stamp,NULL,3));
    VERIFY(cosmic_advance_samples(runtime,state.stamp,samples,0));
    VERIFY(cosmic_advance_samples(runtime,state.stamp,samples,65537));
    VERIFY(cosmic_advance_samples(runtime,state.stamp,samples,3));
    samples[2].move.vertical = NAN;
    VERIFY(cosmic_advance_samples(runtime,state.stamp,samples,3));
    samples[2].move.vertical = 0;
    VERIFY(cosmic_advance_samples(runtime,play,samples,3));
    VERIFY(test.tick == 5 && !cosmic_advance_samples(runtime,state.stamp,samples,3));
    VERIFY(!cosmic_status(runtime,&state) && state.stamp.tick == 8);
    VERIFY(!cosmic_advance(runtime,state.stamp,65528,input) && test.tick == 65536);
    VERIFY(cosmic_advance(runtime,play,1,input));
    VERIFY(!cosmic_object(runtime,5,0,&item) && item.parent == 6 && item.world.m[12] == 65536 &&
           item.hidden == COSMIC_HIDDEN_ANCESTOR);
    VERIFY(!cosmic_status(runtime,&state) && state.stamp.tick == test.tick);
    VERIFY(!cosmic_stop(runtime,state.stamp) && test.stopped == 1);
    VERIFY(!cosmic_object(runtime,1,0,&item) && !item.hidden);
    VERIFY(!cosmic_object(runtime,5,0,&item) && !item.hidden);
    VERIFY(!cosmic_read_log(runtime,0,NULL,0,&page) && !page.count && page.latest==65538 &&
           !page.next && page.missed==65538-256);
    memset(log,0x55,sizeof log);
    VERIFY(!cosmic_read_log(runtime,65534,log,5,&page) && page.count==4 && !page.missed && page.next==65538);
    for (int i=0; i<4; ++i) {
        VERIFY(log[i].object==2 && log[i].script==1002 && log[i].generation==test.generation &&
               log[i].sequence==65535+(uint64_t)i && !log[i].reserved &&
               log[i].categoryBytes==6 && !memcmp(log[i].category,"script",6) &&
               !log[i].message[511] && !log[i].category[47] && (!i || log[i].nanoseconds>=log[i-1].nanoseconds));
        if (i<3) VERIFY(log[i].tick==log[i].sequence-1 && log[i].phase==COSMIC_LOG_FIXED &&
                        log[i].messageBytes==2 && !memcmp(log[i].message,"\xce\xa9",2));
    }
    VERIFY(log[3].tick==65536 && log[3].phase==COSMIC_LOG_STOP && log[3].severity==COSMIC_LOG_WARNING &&
           log[3].flags==COSMIC_LOG_TRUNCATED && !memcmp(log[3].message,"end",3));
    VERIFY(log[4].message[0]==0x55 && !cosmic_read_log(runtime,page.next,log,5,&page) && !page.count);
    VERIFY(!cosmic_read_log(runtime,UINT64_MAX,log,1,&page) && !page.count && page.next==UINT64_MAX);
    // Include partial blocks, the ring seam, the first surviving
    // record, completely overwritten cursors and future cursors.
    for (uint32_t limit=0; limit<=COSMIC_LOG_PAGE; ++limit) {
        for (uint64_t cursor=65538-259; cursor<=65540; ++cursor) {
            const uint64_t latest = 65538;
            const uint64_t floor = latest-256;
            const uint64_t lost = cursor<floor ? floor-cursor : 0;
            const uint64_t begin = cursor+lost;
            const uint64_t left = begin<latest ? latest-begin : 0;
            const uint32_t count = left < limit ? (uint32_t)left : limit;
            log[count].sequence = UINT64_MAX;
            VERIFY(!cosmic_read_log(runtime,cursor,log,limit,&page));
            VERIFY(page.latest==latest && page.missed==lost && page.count==count &&
                   page.next==(count ? begin+count : cursor) && !page.reserved);
            for (uint32_t i=0; i<count; ++i) {
                VERIFY(log[i].sequence==begin+1+i && log[i].object==2 && log[i].script==1002);
            }
            VERIFY(log[count].sequence==UINT64_MAX);
        }
    }
    VERIFY(!cosmic_object(runtime,5,0,&item) && item.world.m[12] == 0);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_undo(runtime,state.stamp));
    VERIFY(!cosmic_get_fields(runtime,1,1001,NULL,0,&written) && !written);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_undo(runtime,state.stamp));
    VERIFY(!cosmic_status(runtime,&state) && state.count == 4);
    VERIFY(!cosmic_redo(runtime,state.stamp) && !cosmic_object(runtime,5,0,&item) && item.parent == 6);
    VERIFY(!cosmic_status(runtime,&state));
    VERIFY(cosmic_rename(runtime,state.stamp,5,NULL) && cosmic_rename(runtime,state.stamp,5,"\xc0\x80"));
    VERIFY(!cosmic_rename(runtime,state.stamp,5,"Bridge"));
    VERIFY(cosmic_rename(runtime,state.stamp,5,"Stale"));
    VERIFY(!cosmic_object(runtime,5,0,&item) && strcmp(item.name,"Bridge") == 0);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_undo(runtime,state.stamp));
    VERIFY(!cosmic_object(runtime,5,0,&item) && strcmp(item.name,"Bridge") != 0);
    VERIFY(!cosmic_status(runtime,&state));
    const uint8_t* bytes = NULL;
    uint32_t size = 0, complete = 0, count = 0;
    VERIFY(cosmic_export_begin(runtime,state.stamp,&copy) && !copy);
    VERIFY(cosmic_export_begin(runtime,state.stamp,NULL));
    VERIFY(cosmic_copy_assets(NULL,NULL));
    cosmic_copy_cancel(NULL);
    VERIFY(cosmic_copy_begin(runtime,state.stamp,NULL));
    VERIFY(!cosmic_copy_begin(runtime,state.stamp,&copy));
    VERIFY(cosmic_copy_encode(copy,&bytes,&size) && bytes==NULL && !size);
    VERIFY(cosmic_copy_page(runtime,copy,NULL) && !cosmic_copy_page(runtime,copy,&complete) && complete);
    VERIFY(!cosmic_copy_encode(copy,&bytes,&size) && size && bytes);
    VERIFY(cosmic_copy_assets(copy,NULL));
    cosmic_copy_cancel(copy);
    VERIFY(cosmic_scene_begin(NULL,state.stamp,&load));
    VERIFY(!cosmic_scene_begin(runtime,state.stamp,&load));
    VERIFY(cosmic_scene_commit(runtime,load));
    VERIFY(cosmic_scene_prepare(load,NULL,size,NULL,0,0,&count));
    VERIFY(cosmic_scene_prepare(load,bytes,size,NULL,0,1,&count));
    VERIFY(cosmic_scene_prepare(load,bytes,size,schema,2,0,&count));
    VERIFY(!cosmic_scene_prepare(load,bytes,size,schema,2,1,&count) && count==state.count);
    cosmic_copy_close(copy);
    copy=NULL;
    edit=state.stamp;
    VERIFY(!cosmic_set_profile(runtime,edit,0,COSMIC_PROFILE_PHASES,0));
    VERIFY(!cosmic_scene_commit(runtime,load));
    {
        CosmicProfilePage latest;
        VERIFY(!cosmic_read_profile(runtime,0,NULL,0,&latest) && !latest.mode && latest.version==2);
    }
    VERIFY(cosmic_scene_commit(runtime,load));
    VERIFY(!cosmic_status(runtime,&state) && state.stamp.generation!=edit.generation && !state.selection);
    VERIFY(!cosmic_read_log(runtime,0,NULL,0,&page) && !page.latest);
    VERIFY(cosmic_rename(runtime,edit,5,"From old scene"));
    VERIFY(!cosmic_object(runtime,5,0,&item) && strcmp(item.name,"Bridge")!=0);
    cosmic_scene_close(load);
    load=NULL;

    CosmicRigidBody body = {0};
    body.motion = COSMIC_DYNAMIC;
    body.shape = COSMIC_SPHERE;
    body.size.x = 0.25f;
    body.mask = 255;
    body.mass = 2;
    group[1].parent=0;
    group[1].body=&body;
    VERIFY(!cosmic_create_batch(runtime,state.stamp,group+1,1,&created));
    body.mass=0;
    VERIFY(!cosmic_object(runtime,created,0,&item) && item.body && item.body->mass==2 && !item.scriptCount);
    VERIFY(!cosmic_status(runtime,&state));
    CosmicBounds bounds = {0};
    CosmicMatrix frame = {0};
    VERIFY(sizeof(bounds)==32 && offsetof(CosmicBounds,objects)==24);
    VERIFY(cosmic_bounds(runtime,edit,created,0,NULL,&bounds));
    VERIFY(cosmic_bounds(runtime,state.stamp,0,0,NULL,&bounds));
    VERIFY(cosmic_bounds(runtime,state.stamp,created,2,NULL,&bounds));
    VERIFY(cosmic_bounds(runtime,state.stamp,created,1,NULL,NULL));
    VERIFY(cosmic_bounds(runtime,state.stamp,created,1,&frame,&bounds));
    VERIFY(!cosmic_bounds(runtime,state.stamp,created,1,NULL,&bounds));
    VERIFY(bounds.objects==1 && !bounds.meshes && bounds.lower.x==0 && bounds.upper.z==0);
    CosmicBodyEdit bodies[2] = {0};
    bodies[0].object=created;
    bodies[0].present=1;
    bodies[0].settings=body;
    VERIFY(cosmic_set_bodies(runtime,state.stamp,NULL,1));
    VERIFY(cosmic_set_bodies(runtime,state.stamp,bodies,0));
    VERIFY(cosmic_set_bodies(runtime,state.stamp,bodies,1025));
    VERIFY(cosmic_set_bodies(runtime,state.stamp,bodies,1));
    bodies[0].settings.mass=3;
    bodies[1].object=1;
    bodies[1].present=2;
    VERIFY(cosmic_set_bodies(runtime,state.stamp,bodies,2));
    bodies[1].present=0;
    bodies[1].reserved=1;
    VERIFY(cosmic_set_bodies(runtime,state.stamp,bodies,2));
    VERIFY(!cosmic_object(runtime,created,0,&item) && item.body && item.body->mass==2);
    VERIFY(!cosmic_set_bodies(runtime,state.stamp,bodies,1));
    VERIFY(cosmic_set_bodies(runtime,state.stamp,bodies,1));
    VERIFY(!cosmic_status(runtime,&state));
    bodies[0].present=0;
    VERIFY(!cosmic_set_bodies(runtime,state.stamp,bodies,1));
    VERIFY(!cosmic_object(runtime,created,0,&item) && !item.body);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_undo(runtime,state.stamp));
    VERIFY(!cosmic_object(runtime,created,0,&item) && item.body && item.body->mass==3);
    VERIFY(!cosmic_status(runtime,&state));
    CosmicScenePhysics config;
    uint32_t physicsPresent = UINT32_MAX;
    VERIFY(cosmic_scene_physics(runtime,state.stamp,NULL,&physicsPresent));
    VERIFY(cosmic_scene_physics(runtime,state.stamp,&config,NULL));
    VERIFY(!cosmic_scene_physics(runtime,state.stamp,&config,&physicsPresent) && !physicsPresent &&
           config.gravity.y==-9.81f && config.maxCommands==4096 && config.workers==1 && config.steps==1);
    config.steps=3;
    config.gravity.y=-3;
    config.maxCommands=0;
    VERIFY(cosmic_set_scene_physics(runtime,state.stamp,&config));
    config.maxCommands=70;
    VERIFY(!cosmic_set_scene_physics(runtime,state.stamp,&config));
    VERIFY(cosmic_scene_physics(runtime,state.stamp,&config,&physicsPresent));
    VERIFY(cosmic_set_scene_physics(runtime,state.stamp,NULL));
    VERIFY(!cosmic_status(runtime,&state));
    VERIFY(!cosmic_scene_physics(runtime,state.stamp,&config,&physicsPresent) && physicsPresent==1 && config.steps==3);
    VERIFY(!cosmic_set_scene_physics(runtime,state.stamp,&config));
    struct BodyProbe probe = {created,0,0};
    VERIFY(!cosmic_play(runtime,state.stamp,simulate,&probe) && probe.phases==1);
    VERIFY(!cosmic_read_log(runtime,0,log,2,&page) && page.count==1 && log[0].object==created &&
           log[0].script==0 && log[0].phase==COSMIC_LOG_PHYSICS);
    VERIFY(!cosmic_status(runtime,&state) && cosmic_set_bodies(runtime,state.stamp,bodies,1));
    VERIFY(!cosmic_scene_physics(runtime,state.stamp,&config,&physicsPresent) && physicsPresent==1 && config.steps==3);
    VERIFY(cosmic_set_scene_physics(runtime,state.stamp,NULL));
    VERIFY(!cosmic_advance(runtime,state.stamp,3,input));
    VERIFY(!cosmic_object(runtime,created,0,&item) && item.world.m[13]==12 && item.body && item.body->mass==3);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_stop(runtime,state.stamp) && probe.phases==7);
    VERIFY(!cosmic_object(runtime,created,0,&item) && item.world.m[13]==0 && item.body && item.body->mass==3);
    VERIFY(!cosmic_status(runtime,&state));
    VERIFY(!cosmic_set_scene_physics(runtime,state.stamp,NULL) && !cosmic_status(runtime,&state));
    VERIFY(!cosmic_scene_physics(runtime,state.stamp,&config,&physicsPresent) && !physicsPresent && config.steps==1);
    const uint64_t branches[] = {5,5};
    uint64_t assembly = UINT64_MAX;
    CosmicMatrix pivot = group[1].local;
    pivot.m[12] = 3;
    VERIFY(!cosmic_body_root_issue(0,&pivot) && cosmic_body_root_issue(1,&pivot) && cosmic_body_root_issue(0,NULL));
    VERIFY(cosmic_group(runtime,state.stamp,"Rig",branches,2,NULL,NULL,&assembly));
    VERIFY(cosmic_group(runtime,state.stamp,"Rig",NULL,1,NULL,NULL,&assembly));
    VERIFY(cosmic_group(runtime,state.stamp,"Rig",branches,UINT32_MAX,NULL,NULL,&assembly));
    VERIFY(cosmic_group(runtime,state.stamp,NULL,branches,1,NULL,NULL,&assembly));
    VERIFY(cosmic_group(runtime,state.stamp,"Rig",branches,1,NULL,NULL,NULL));
    VERIFY(cosmic_group(runtime,state.stamp,"Rig",&created,1,NULL,NULL,&assembly));
    body.mass=2;
    pivot.m[5]=.5f;
    VERIFY(cosmic_body_root_issue(0,&pivot));
    VERIFY(cosmic_group(runtime,state.stamp,"Rig",branches,1,&pivot,&body,&assembly) && assembly==UINT64_MAX);
    pivot.m[5]=1;
    VERIFY(!cosmic_group(runtime,state.stamp,"Rig",branches,1,&pivot,&body,&assembly) && assembly==created+1);
    VERIFY(cosmic_group(runtime,state.stamp,"Stale",branches,1,NULL,NULL,&assembly));
    VERIFY(!cosmic_object(runtime,assembly,0,&item) && item.body && item.body->mass==2 && item.world.m[12]==3);
    VERIFY(!cosmic_object(runtime,5,0,&item) && item.parent==assembly && !item.body);
    VERIFY(!cosmic_status(runtime,&state) && state.selection==assembly && !cosmic_undo(runtime,state.stamp));
    VERIFY(!cosmic_object(runtime,5,0,&item) && item.parent==6);
    VERIFY(!cosmic_status(runtime,&state) && !cosmic_group(runtime,state.stamp,"Visual",branches,1,NULL,NULL,&assembly));
    VERIFY(!cosmic_object(runtime,assembly,0,&item) && !item.body && assembly==created+2);
    cosmic_close(runtime);
    printf("C17 consumer, API %u, 65536 ticks, stale calls, isolated play and history passed\n",cosmic_version());
    return 0;
failed:
    cosmic_copy_close(copy);
    cosmic_scene_close(load);
    cosmic_close(runtime);
    return 1;
}

// The C ABI takes UTF-8. A Windows console's narrow argv may have already
// lost characters before main runs, including in directory names.
#if defined(_WIN32) && defined(_MSC_VER)
int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 1;
    const int size = WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,argv[1],-1,NULL,0,NULL,NULL);
    if (size <= 0) return 1;
    char* path = malloc((size_t)size);
    if (!path) return 1;
    int result = 1;
    if (WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,argv[1],-1,path,size,NULL,NULL) == size)
        result = checkScene(path);
    free(path);
    return result;
}
#else
int main(int argc, char** argv) {
    return argc == 2 ? checkScene(argv[1]) : 1;
}
#endif
