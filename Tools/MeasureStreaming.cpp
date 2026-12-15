#include <Content/LevelAssets.hpp>
#include <Core/Paths.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>

namespace {
namespace fs=std::filesystem;
namespace cc=cosmic::content;
namespace sc=cosmic::scene;
using Clock=std::chrono::steady_clock;

void check(bool valid,const char* why) {
    if (!valid) throw std::runtime_error(why);
}

template<class T> bool sameBytes(const std::vector<T>& a, const std::vector<T>& b) {
    static_assert(std::is_trivially_copyable_v<T>);
    return a.size()==b.size() && (a.empty() || !std::memcmp(a.data(),b.data(),a.size()*sizeof(T)));
}

// Compare all payloads against a conventional eager load outside timed work.
void verify(const cc::LevelAssets& view, const cc::Library& reference) {
    for (const auto& m : view.meshes()) {
        const auto* match=reference.mesh(m.id);
        check(match && sameBytes(m.data->vertices,match->data->vertices) &&
              sameBytes(m.data->indices,match->data->indices) && sameBytes(m.data->sections,match->data->sections) &&
              bool(m.charts)==bool(match->charts) && m.bounds.lower==match->bounds.lower &&
              m.bounds.upper==match->bounds.upper,"Different geometry");
        if (m.charts) check(m.charts->pages==match->charts->pages && m.charts->texels==match->charts->texels &&
            sameBytes(m.charts->ranges,match->charts->ranges) && sameBytes(m.charts->words,match->charts->words),
            "Different surface charts");
    }
    for (const auto& m : view.materials()) {
        const auto* match=reference.material(m.id);
        check(match && m.data->color==match->data->color && m.data->surface==match->data->surface &&
              m.data->cutoff==match->data->cutoff && m.data->decal==match->data->decal,"Different material data");
    }
}

using Scenes=std::vector<sc::Document>;
uint64_t walk(const cc::StreamPack& store,const Scenes& scenes,unsigned iterations,
              const cc::Library* reference,bool expectRefusal,cosmic::WorkBatch* team=nullptr,unsigned sample=0) {
    cc::LevelAssetsPtr active;
    unsigned refused=0;
    for (unsigned pass=0;pass<iterations;++pass) for (size_t i=0;i<scenes.size();++i) {
        const auto before=store.activeBytes();
        const auto start=Clock::now();
        cc::LevelAssetsPtr incoming;
        try {
            incoming=store.prepare(scenes[i],active,{},team);
        } catch (const cc::PayloadLimitExceeded& error) {
            check(expectRefusal && before==store.activeBytes() && error.active==before &&
                  error.active+error.requested==error.limit+1,"Unexpected budget refusal");
            ++refused;
            pass=iterations;
            break;
        }
        const auto end=Clock::now();
        const auto& u=incoming->usage();
        check(store.activeBytes()==before+u.addedBytes(),"Peak charge mismatch");
        if (reference) verify(*incoming,*reference);
        else if (!expectRefusal) {
            std::cout << (team ? team->concurrency() : 1) << ',' << sample << ',' << pass << ',' << i << ','
                      << incoming->meshes().size() << ',' << incoming->materials().size()
                      << ',' << u.geometryStreams << ',' << u.pixelStreams << ',' << u.residentBytes
                      << ',' << u.reusedBytes << ',' << u.bytesRead << ',' << store.activeBytes()
                      << ',' << std::chrono::duration<double,std::milli>(end-start).count() << '\n';
        }
        active=std::move(incoming);
        check(store.activeBytes()==u.residentBytes,"Retiring the previous selection leaked payload");
    }
    active.reset();
    check(store.activeBytes()==0 && expectRefusal==(refused>0),"Bad final streaming charge");
    return store.peakBytes();
}
} // namespace

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        if (argc<4) throw std::invalid_argument("Expected library, new output directory, then one or more scene paths");
        const fs::path path(argv[1]),output(argv[2]);
        const auto pack=output/"Game.cpack",index=output/"Game.cindex";
        Scenes scenes;
        for (int i=3;i<argc;++i) scenes.push_back(sc::Document::load(argv[i]));
        auto library=cc::Library::open(path);
        const auto full=library->stats().payloadBytes;
        check(fs::create_directory(output),"Choose a new output directory");
        std::vector<fs::path> files;
        for (int i=3;i<argc;++i) files.emplace_back(argv[i]);
        cc::StreamPack::saveGame(*library,pack,index,files);
        cosmic::WorkBatch four(4),eight(8);
        const uint64_t peak=walk(cc::StreamPack::open(pack,index,full),scenes,2,library.get(),false);
        check(walk(cc::StreamPack::open(pack,index,full),scenes,2,library.get(),false,&eight)==peak,
              "Parallel reading changed the payload");
        library.reset();
        if (peak) walk(cc::StreamPack::open(pack,index,peak-1),scenes,2,nullptr,true,&four);
        const auto start=Clock::now();
        const auto store=cc::StreamPack::open(pack,index,peak);
        const auto opened=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        const auto costs=store.plan();
        check(costs.levels==scenes.size() && costs.overlap>=peak && costs.together.payload<=full,
              "Invalid group projection");
        for (uint32_t i=0;i<costs.levels;++i) store.verifyLevel(i,scenes[i]);
        std::cerr << "Reachable " << costs.together.payload << ", upload " << costs.together.upload
                  << ", largest single " << costs.largest.payload << ", any pair " << costs.overlap << " bytes.\n";
        std::cerr << "Verified every selected stream. Full payload " << full << ", maximum overlap " << peak
                  << ", opened " << store.openBytes() << " bytes in " << opened << " ms. Index "
                  << fs::file_size(index) << " bytes. BLAKE3 " << store.packDigest().hex() << '\n';
        std::cout << "workers,sample,pass,scene,meshes,materials,shapes,layers,payloadBytes,reusedBytes,bytesRead,overlapBytes,ms\n";
        // Rotate order, retaining the previous selection within one sample
        // only. Cold starts are pass zero, scene zero. The second pass
        // exercises the last-to-first crossing for an open path.
        cosmic::WorkBatch* teams[]={nullptr,&four,&eight};
        for (unsigned sample=0;sample<6;++sample)
            for (unsigned i=0;i<3;++i)
                check(walk(store,scenes,2,nullptr,false,teams[(i+sample)%3],sample)==peak,
                      "Peak changed on repeated crossings");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Streaming study failed. " << e.what() << '\n';
        return 1;
    }
}
