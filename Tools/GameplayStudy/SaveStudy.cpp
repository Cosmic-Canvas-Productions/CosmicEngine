#include "StateSave.hpp"
#include "Runner.hpp"

namespace study::saved {
namespace {
constexpr uint32_t slot=7;
constexpr uint64_t serial=31;
using Data=std::vector<B>;

void reject(auto attempt) {
    try { attempt(); }
    catch (const std::logic_error&) { return; }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Invalid migration or state was accepted");
}

void validateLifetime() {
    // Check inverse scheduling against direct simulation at boundaries,
    // just before wrap and beyond the first full replacement period.
    for (uint32_t count=1024;count<=maxActors;count*=2) {
        for (auto tick : {0u,1u,count-1,count,count+19,UINT32_MAX-1}) {
            std::vector<uint64_t> expected(count);
            for (uint32_t i=0;i<count;++i) expected[i]=first+i;
            const auto replacements=count/1024;
            const auto begin=tick-std::min(tick,count);
            auto last=first-1+count+uint64_t(replacements)*begin;
            for (uint32_t t=begin+1;t<=tick;++t)
                for (uint32_t j=0;j<replacements;++j)
                    expected[(1009u*t+7919u*(j+count/64))&(count-1)]=++last;
            Lifetimes plan(Mode::Churn,count,tick);
            check(plan.last()==last,"High-water mismatch");
            for (uint32_t i=0;i<count;++i)
                check(plan.owner(i)==expected[i],"Incorrect live actor identity after slot reuse");
        }
    }
}

void checks() {
    validateLifetime();
    for (uint32_t i=0;i<names.size();++i) {
        const auto mode=Mode(i);
        Reference ref{make(mode,4096)};
        for (uint32_t t=0;t<96;++t) ref.step(mode);
        const auto encoded=encode(mode,ref.data,slot,serial);
        const auto original=checkpoint::encode(ref.data);
        check(encoded==migrate(mode,original,slot,serial) && decode(mode,encoded,slot,serial)==ref.data,
              "Small world failed to migrate");
        reject([&]{(void)migrate(mode,original+" ",slot,serial);});
        reject([&]{(void)decode(mode,encoded,slot+1,serial);});
        reject([&]{(void)decode(mode,encoded,slot,serial+1);});
        reject([&]{(void)decode(Mode((i+1)%4),encoded,slot,serial);});
        auto changed=encoded;
        changed.back()^=B{1};
        reject([&]{(void)decode(mode,changed,slot,serial);});
        auto bad=ref.data;
        bad.last++;
        reject([&]{(void)encode(mode,bad,slot,serial);});
        bad=ref.data;
        bad.rows[0].key.id=bad.rows[1].key.id;
        reject([&]{(void)encode(mode,bad,slot,serial);});
        bad=ref.data;
        bad.rows[0].position.x=65536;
        reject([&]{(void)encode(mode,bad,slot,serial);});
        bad=ref.data;
        bad.rows[0].key.family=families;
        reject([&]{(void)encode(mode,bad,slot,serial);});
        bad=ref.data;
        bad.models[0].drain=0;
        reject([&]{(void)encode(mode,bad,slot,serial);});

        // A valid envelope with an incorrect game version or a malformed
        // game field still fails before any replacement world is created.
        const archive::SaveView view(encoded);
        for (uint32_t test=0;test<7;++test) {
            auto meta=view.info();
            if (test==0) meta.game[0]^=B{0xff};
            Data temp(encoded.size());
            archive::SaveWriter writer(temp,meta,3);
            writer.append(view.at(0));
            writer.append(view.at(1));
            const auto actors=view.at(2);
            Data payload(actors.payload.begin(),actors.payload.end());
            if (test==2) payload[14]|=B{0x80};
            if (test==3) payload[8]=payload[9]=B{255};
            if (test==4) payload[0]^=B{1};
            if (test==5) payload[14]^=B{1};
            writer.append({test==6 ? archive::SaveKey{9999,0} : unitsKey,test==1 ? 2u : 1u,payload});
            writer.finish();
            reject([&]{(void)decode(mode,temp,slot,serial);});
        }
        check(decode(mode,encoded,slot,serial)==ref.data,"Rejections damaged the previous checkpoint");
    }
    std::cout<<"Archive migrations, four scenarios, 68 invalid cases and 42 lifetime schedules passed\n";
}

std::string read(const char* name,size_t maximum) {
    std::ifstream input(name,std::ios::binary|std::ios::ate);
    const auto length=input.tellg();
    check(input.good() && length>0 && uint64_t(length)<=maximum,"Missing or oversized checkpoint");
    std::string text(size_t(length),'\0');
    input.seekg(0);
    check(input.read(text.data(),std::streamsize(text.size())) && input.peek()==std::char_traits<char>::eof() &&
          !input.bad(),"Could not read the entire checkpoint");
    return text;
}

void publish(const char* file,const Data& data) {
    cosmic::platform::writeNew(file,std::string_view(reinterpret_cast<const char*>(data.data()),data.size()));
}

void convert(Mode mode) {
    const auto source=read("Previous.scene.json",64u<<20);
    const auto start=Clock::now();
    const auto result=migrate(mode,source,slot,serial);
    const auto elapsed=ms(start,Clock::now());
    const auto loaded=decode(mode,result,slot,serial);
    check(checkpoint::encode(loaded)==source,"Legacy bytes changed across migration");
    publish("Migrated.csave",result);
    std::cout<<"Previous bytes="<<source.size()<<" migrated bytes="<<result.size()
             <<" actors="<<loaded.rows.size()<<" tick="<<loaded.tick<<" migrationMs="<<elapsed<<'\n';
}

void profile(Mode mode,uint32_t repeats) {
    const auto text=read("Previous.scene.json",64u<<20);
    const auto gold=read("Migrated.csave",limits.bytes);
    const auto state=checkpoint::decode(text);
    std::ostringstream stream;
    stream<<"Iteration,Format,Size,WriteMs,ReadMs,WriteAllocations,WriteBytes,ReadAllocations,ReadBytes\n"
          <<std::fixed<<std::setprecision(6);
    auto run=[&]<bool binary>(uint32_t iteration) {
        const auto before=allocations.load(),startBytes=bytes.load();
        watching=true;
        const auto start=Clock::now();
        auto generated=[&] {
            if constexpr (binary) return encode(mode,state,slot,serial);
            else return checkpoint::encode(state);
        }();
        const auto encoded=Clock::now();
        const auto calls=allocations.load(),allocated=bytes.load();
        auto loaded=[&] {
            if constexpr (binary) return decode(mode,generated,slot,serial);
            else return checkpoint::decode(generated);
        }();
        const auto finish=Clock::now();
        watching=false;
        const auto readCalls=allocations.load()-calls,readBytes=bytes.load()-allocated;
        const std::string_view raw(reinterpret_cast<const char*>(generated.data()),generated.size());
        check(loaded==state && raw==(binary ? gold : text),"Checkpoint data changed in the timed pass");
        stream<<iteration<<','<<(binary ? "Archive" : "Scene")<<','<<raw.size()<<','<<ms(start,encoded)
              <<','<<ms(encoded,finish)<<','<<calls-before<<','<<allocated-startBytes<<','<<readCalls<<','<<readBytes<<'\n';
    };
    for (uint32_t i=0;i<=repeats;++i) {
        if (i%2) run.template operator()<true>(i);
        run.template operator()<false>(i);
        if (!(i%2)) run.template operator()<true>(i);
    }
    cosmic::platform::writeNew("Cycles.csv",stream.str());
    std::cout<<repeats<<" timed read and write pairs per format\n";
}

template<class Store>
void resume(Mode mode,uint32_t ticks) {
    const auto raw=read("Migrated.csave",limits.bytes);
    const auto state=decode(mode,std::as_bytes(std::span(raw)),slot,serial);
    check(state.tick<=10000,"Reference replay is limited to 10,000 prior ticks");
    Reference ref{make(mode,uint32_t(state.rows.size()))};
    for (uint32_t i=0;i<state.tick;++i) ref.step(mode);
    check(ref.data==state,"Restored state differs from uninterrupted reference");
    Trial<Store> restored(mode,state,true,false);
    for (uint32_t i=0;i<ticks;++i) {
        ref.step(mode);
        restored.step(true);
        if (i==0 || i%30==29 || i+1==ticks) restored.verify(ref.data,restored.read());
    }
    const auto next=encode(mode,restored.read(),slot,serial+1);
    check(decode(mode,next,slot,serial+1)==ref.data,"Continuation checkpoint mismatch");
    publish("After.csave",next);
    std::cout<<state.rows.size()<<" actor states restored at tick "<<state.tick
             <<", reference and publication matched through tick "<<ref.data.tick<<'\n';
}

} // namespace
} // namespace study::saved

int main(int argc,char** argv) try {
    using namespace study;
    using namespace study::saved;
    if (argc==2 && std::string_view(argv[1])=="--check") { checks(); return 0; }
    check(argc>=3,"Use --check, --migrate CASE, --measure CASE REPEATS or --resume CASE BACKEND TICKS");
    const auto name=std::ranges::find(names,std::string_view(argv[2]));
    check(name!=names.end(),"Unknown checkpoint scenario");
    const auto mode=Mode(name-names.begin());
    const std::string_view command=argv[1];
    if (command=="--migrate" && argc==3) convert(mode);
    else if (command=="--measure" && argc==4) profile(mode,number(argv[3],64));
    else if (command=="--resume" && argc==5) {
        const std::string_view backend=argv[3];
        const auto ticks=number(argv[4],10000);
        if (backend=="pools") resume<Pools<false>>(mode,ticks);
        else if (backend=="pools4") resume<Pools<true>>(mode,ticks);
        else if (backend=="indexed") resume<Registry<false,false>>(mode,ticks);
        else if (backend=="indexed4") resume<Registry<false,true>>(mode,ticks);
        else if (backend=="shared") resume<Registry<true,false>>(mode,ticks);
        else if (backend=="shared4") resume<Registry<true,true>>(mode,ticks);
        else throw std::invalid_argument("Unknown gameplay store");
    } else throw std::invalid_argument("Invalid save study arguments");
    return 0;
} catch(const std::exception& e) {
    watching=false;
    std::cerr<<e.what()<<'\n';
    return 1;
}
