#include <Renderer/RenderGraph.hpp>
#include <Core/WorkBatch.hpp>
#include <atomic>
#include <Renderer/ImageStorage.hpp>
#include <random>
#include <Renderer/Vulkan/FrameGraph.hpp>
#include <Renderer/Vulkan/LightingMarkers.hpp>
#include <Renderer/Vulkan/OverlayBands.hpp>
#include <Renderer/Vulkan/TransportMaterials.hpp>
#include <Renderer/Vulkan/Presentation.hpp>
#include <Renderer/Vulkan/TemporalAA.hpp>
#include <Renderer/Vulkan/TextureCopyPlan.hpp>
#include <Renderer/Vulkan/Metering.hpp>

#include <Renderer/Vulkan/PassProfiler.hpp>
#include <Renderer/Vulkan/RayScene.hpp>
#include <Renderer/Vulkan/PipelineBlob.hpp>
#include <Renderer/Vulkan/PipelineBatch.hpp>
#include <Renderer/Vulkan/PipelineProbe.hpp>
#include <thread>

#include <algorithm>
#include <bit>
#include <sstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using namespace cosmic::rg;
using cosmic::vk::FrameGraph;
using cosmic::RenderPath;
using cosmic::AmbientMode;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void rejects(std::string_view expected, auto operation) {
    try {
        operation();
    } catch (const std::invalid_argument& error) {
        if (std::string_view(error.what()).contains(expected)) return;
        throw;
    }
    throw std::runtime_error("Expected graph error: " + std::string(expected));
}

void workerLifetime() {
    rejects("caller",[] { cosmic::WorkBatch bad(0); });
    for (unsigned threads : {1u,2u,7u}) {
        cosmic::WorkBatch pool(threads);
        pool.run(0,{});
        rejects("Missing", [&] { pool.run(4,{}); });
        std::array<std::atomic_uint,41> visits{};
        std::atomic_uint live{};
        for (unsigned frame = 1; frame <= 128; ++frame) {
            pool.run(visits.size(),[&](size_t i) { ++visits[i]; });
            for (auto& v : visits) require(v == frame,"Missed work or duplicate visit");
            if (frame%8 == 0) {
                rejects("worker",[&] {
                    pool.run(visits.size(),[&](size_t i) {
                        ++live;
                        --live;
                        if (i == 9) throw std::invalid_argument("worker");
                    });
                });
                require(live == 0,"Task escaped after batch failure");
            }
        }
        bool rejected = false;
        try {
            pool.run(5,[&](size_t i) { if (!i) pool.run(1,[](size_t){}); });
        } catch (const std::logic_error&) { rejected = true; }
        require(rejected,"Recursive submit deadlock");
        pool.run(1,[&](size_t) { ++live; });
        require(live == 1,"Batch did not recover after exception");
    }
}

void rayPartitions() {
    using namespace cosmic;
    constexpr Bounds bounds{{-10,-1,0},{10,1,0}};
    std::array<Vertex,6> vertices{{
        {{-10,-1,0},{0,0,1}},{{-9,-1,0},{0,0,1}},{{-10,1,0},{0,0,1}},
        {{9,-1,0},{0,0,1}},{{10,-1,0},{0,0,1}},{{10,1,0},{0,0,1}}}};
    std::vector<uint32_t> indices{0,1,2};
    // Include gaps at the midpoint, off the uniform grid and at either
    // extreme of a detailed packet. Both boxes should stay tight.
    for (const auto sizes : std::array<glm::uvec2,5>{{{1,1},{1502,1502},{1387,1617},{1,6300},{6300,1}}}) {
        indices.resize(3);
        for (auto i : {0u,3u})
            for (unsigned j=0;j<sizes[i/3];++j) indices.insert(indices.end(),{i,i+1,i+2});
        const MeshRange range{3,3*(sizes.x+sizes.y)};
        std::array primitives{MeshPrimitive{range,bounds}};
        Geometry source{vertices,indices};
        auto draw=Draw{range};
        require(!vk::RayPartitions::plan(source).select(std::span(&draw,1),2).extra,"Missing primitive hints");
        source.rayPrimitives=primitives;
        const auto plan=vk::RayPartitions::plan(source);
        const auto choice=plan.select(std::span(&draw,1),UINT32_MAX);
        const auto pieces=plan.parts(draw,choice);
        require(pieces.size()==2 && pieces[0].firstIndex==3 && pieces[0].indexCount==3*sizes.x,
                "A partition straddled disconnected islands");
        uint32_t first=3;
        for (const auto& piece : pieces) {
            require(piece.firstIndex==first && piece.indexCount && piece.indexCount%3==0,
                    "Partition lost triangle order");
            first+=piece.indexCount;
        }
        require(first==indices.size(),"Partition lost the final triangle");
        auto masked=draw;
        masked.masked=masked.hidden=true;
        const std::array draws{draw,masked};
        const auto countBoth=2*pieces.size();
        require(plan.select(draws,countBoth).extra==countBoth-2 && !plan.select(draws,countBoth-1).extra,
                "Instance limit ignored a hidden packet or truncated a split");
        auto mismatch=draw;
        mismatch.mesh.firstIndex=0;
        require(plan.parts(mismatch,choice).size()==1,"Reused a different index range");
        mismatch=draw;
        mismatch.primitiveIndex=UINT32_MAX;
        require(plan.parts(mismatch,choice).size()==1,"Unknown primitive acquired partitions");
        require(!plan.select(std::vector<Draw>(8192,draw),UINT32_MAX).extra,"Unbounded crowd expansion");
        if (sizes.x+sizes.y==2) {
            source.deformation=std::make_shared<DeformationLayout>(vertices,indices,primitives,std::array{0u});
            require(vk::RayPartitions::plan(source).parts(draw,choice).size()==1,"Split a deformable primitive");
            source.deformation.reset();
        }
        primitives[0].range.indexCount+=3;
        require(vk::RayPartitions::plan(source).parts(draw,choice).size()==1,"Invalid hint overran the index stream");
    }
    // Uniform packets take one rejection per step. A later disconnected
    // wall should still get a search after several dense foreground pieces.
    std::vector<MeshPrimitive> many;
    indices.clear();
    for (unsigned i=0;i<8;++i) {
        many.push_back({{uint32_t(indices.size()),2048*3},bounds});
        for (unsigned j=0;j<2048;++j)
            indices.insert(indices.end(),{0,4,5});
    }
    const auto wall=uint32_t(many.size());
    for (unsigned i=0;i<2;++i) {
        many.push_back({{uint32_t(indices.size()),2048*3},bounds});
        for (auto k : {0u,3u})
            for (unsigned j=0;j<1024;++j) indices.insert(indices.end(),{k,k+1,k+2});
    }
    many.push_back({{0,3},{{-1e4f,-1e4f,0},{1e4f,1e4f,0}}});
    Geometry source{vertices,indices};
    source.rayPrimitives=many;
    const auto plan=vk::RayPartitions::plan(source);
    Draw prop{many[wall+1].range};
    prop.primitiveIndex=wall+1;
    std::vector<Draw> copies(4096,prop);
    copies.front().primitiveIndex=wall;
    copies.front().mesh=many[wall].range;
    require(plan.select(copies,UINT32_MAX).extra==4096,"Search allowance charged for skipped work");
    copies.push_back(prop);
    copies.back().hidden=true;
    const auto selected=plan.select(copies,UINT32_MAX);
    require(selected.extra==1 && plan.parts(copies.front(),selected).size()==2 &&
            plan.parts(copies[1],selected).size()==1 && plan.parts(copies.back(),selected).size()==1,
            "Crowd changed the BLAS layout of unrelated scenery");
    copies.pop_back();
    require(plan.select(copies,UINT32_MAX).extra==4096,"Split did not return after removing a clone");
    copies.resize(65536,prop);
    const auto large=plan.select(copies,UINT32_MAX);
    const auto capacity=large.capacity(65536,UINT32_MAX);
    require(large.extra==1 && capacity>=65537 && capacity<=65536+4096 &&
            large.capacity(65536,65540)==65540,"One split doubled a large ray hierarchy");
    const auto limited=plan.select(copies,65536);
    require(!limited.extra && limited.capacity(65536,65536)==65536,"Full ray hierarchy grew");
    require(limited.capacity(0,UINT32_MAX)==1 && limited.capacity(65537,UINT32_MAX)==131072,
            "Ordinary ray hierarchy lost geometric growth");
}

void rayBuildList() {
    using namespace cosmic::vk;
    std::vector<RayMesh> meshes(16384);
    std::vector<RayMesh*> pending;
    // Rotate the list between attempts. Every instance of a primitive
    // contributes exactly one build, even on an abandoned submission.
    for (unsigned first : {0u,37u,0u}) {
        pending.clear();
        for (size_t j=0;j<meshes.size();++j)
            require(meshes[(first+j)%meshes.size()].enqueue(pending),"Missed a ray build on retry");
        for (auto& m : meshes) require(!m.enqueue(pending),"Duplicate ray build");
        require(pending.size()==meshes.size(),"Wrong number of pending ray builds");
    }

    constexpr VkDeviceSize mib=1ull<<20;
    auto& dynamic = meshes[0];
    dynamic.bottom.scratchSize=192*mib;
    dynamic.bottom.updateScratch=12*mib;
    require(dynamic.scratch()==192*mib,"New mesh used refit storage");
    dynamic.submitted=true;
    RayScratch plan{2*mib};
    plan.add(dynamic.scratch());
    require(plan.capacity(256)==12*mib+256,"Refit retained build scratch");
    for (unsigned i=0;i<32;++i) plan.add(4*mib);
    require(plan.capacity(256)==RayScratch::batchBudget+256,"Unbounded ray batch");
    plan.add(151*mib);
    require(plan.capacity(256)==151*mib+256,"Single large refit truncated to batch budget");
}

void passTimestamps() {
    using cosmic::vk::PassClock;
    // A compute marker ends before the preceding shading work. It
    // contributes no extra interval and the next pass starts at 141.
    PassClock clock{100,UINT64_MAX};
    require(clock.advance(141)==41 && clock.advance(111)==0 && clock.advance(129)==0 &&
            clock.advance(141)==0 && clock.advance(147)==6,"Counted overlapping GPU intervals twice");
    PassClock wrapped{UINT64_MAX-2,UINT64_MAX};
    require(wrapped.advance(2)==5 && wrapped.advance(UINT64_MAX)==0 && wrapped.advance(3)==1,
            "Incorrect GPU timestamps at a 64-bit wrap");
    // Discard any non-counter high bits returned for a narrower queue.
    PassClock narrow{0x3fe,0xff};
    require(narrow.advance(0x102)==4 && narrow.advance(0x5ff)==0 && narrow.advance(0x204)==2,
            "Incorrect masked GPU timeline");
    using cosmic::vk::RayQueue;
    constexpr VkBufferUsageFlags ordinary=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    static_assert(RayQueue::usage(false,64)==ordinary && RayQueue::usage(true,0)==ordinary);
    static_assert(RayQueue::usage(true,64)==(ordinary|VK_BUFFER_USAGE_TRANSFER_SRC_BIT));
    // Enumerate all stage subsets. Missing optional stages cannot leave
    // unavailable query slots between the first and last written marker.
    for (unsigned active=0;active<256;++active) {
        cosmic::vk::GatherMarkers markers;
        require(!markers.append("before") && markers.start({3840,2160},{3840,1088}) &&
                !markers.start({3840,2160},{3840,1072}) && markers.region.height==1088,
                "A later gather region replaced the first one");
        uint32_t written=1;
        for (unsigned i=0;i<8;++i) {
            if (!(active & (1u<<i))) continue;
            require(markers.append("stage") && markers.count==++written && markers.names[written-2]=="stage",
                    "Gather timestamps left an unwritten slot");
        }
        require(markers.count<=markers.capacity && (active!=255 || !markers.append("overflow")),
                "Gather markers exceeded the timestamp pool");
        if (written<3) {
            require(!markers.finish(8),"Read back an incomplete gather");
            continue;
        }
        require(markers.finish(active) && markers.words==((active&8u) ? 6u : 5u) &&
                markers.flags==active && !markers.finish(0) && !markers.append("late"),
                "A gather copied an extra token or reused the first counter snapshot");
        markers.reset();
        require(!markers.count && !markers.flags && !markers.words && markers.start({1,1},{1,1}),
                "A frame slot retained stale gather counters");
    }
}

void lightingTimestamps() {
    using cosmic::vk::LightingMarkers;
    using Part=LightingMarkers::Part;
    using Times=std::array<uint64_t,size_t(Part::Count)>;
    LightingMarkers markers;
    require(!markers.active() && !markers.enter(Part::Alpha),"Lighting timestamps enabled by default");
    markers.start(3);
    require(markers.active() && markers.step==3 && !markers.enter(Part::Fullscreen) &&
            markers.split(17,9,UINT64_MAX,{})==Times{9},"Fullscreen lighting needs no extra timestamp");
    for (auto part : {Part::Unordered,Part::Alpha,Part::Transmission,Part::Alpha,Part::Backdrop,Part::Pane,Part::Other})
        require(markers.enter(part) && !markers.enter(part),"Repeated lighting draws consumed a query");
    // Narrow counter wraps after six ticks. The second boundary goes
    // backwards. The last lies beyond the entire enclosing lighting pass.
    const uint64_t narrow[]{0x300,0xfe,0x102,0x106,0x108,0x109,0x114};
    require(markers.count==7 && markers.split(250,16,0xff,narrow)==Times{6,0,4,4,1,1,0},
            "Overlapping lighting markers moved the pass boundary");
    markers.reset();
    require(!markers.active() && !markers.count && !markers.enter(Part::Backdrop),
            "Lighting markers survived a slot reset");
    markers.start(0);
    const uint64_t wide[]{2,UINT64_MAX,3};
    require(markers.enter(Part::Alpha) && markers.enter(Part::Transmission) && markers.enter(Part::Backdrop) &&
            markers.split(UINT64_MAX-2,8,UINT64_MAX,wide)==Times{5,0,0,1,2,0,0},
            "Wrapped lighting timestamps charged the wrong part");
    markers.start(1);
    std::array<uint64_t,LightingMarkers::capacity> values{};
    for (uint32_t i=0;i<values.size();++i) {
        const auto part=i%2 ? Part::Transmission : Part::Alpha;
        require(markers.enter(part) && markers.count==i+1,
                "Lighting timestamps left an unwritten slot");
        require(!markers.enter(part) && markers.count==i+1,"Duplicate draw consumed the reserved overflow query");
        values[i]=i+1;
    }
    require(!markers.enter(Part::Backdrop) && markers.count==values.size(),"Lighting timestamp pool overflow");
    const auto times=markers.split(0,41,UINT64_MAX,values);
    uint64_t sum=0;
    for (auto ticks : times) sum+=ticks;
    require(times==Times{1,0,16,15,0,0,9} && sum==41,"Lost or double-counted lighting overflow time");
}

void pipelineBuilds() {
    using namespace cosmic::vk::pipeline_jobs;
    struct Sink final : Probe {
        void batch(size_t,unsigned,uint32_t,uint32_t,uint32_t,std::span<const uint8_t>) override {}
        void begin(size_t,std::string_view,bool,uint64_t,uint64_t) override {}
        void end(size_t,bool) noexcept override {}
    } first,second;
    require(!Observe::active(),"Unexpected pipeline observer");
    {
        Observe outer(first);
        {
            Observe inner(second);
            require(Observe::active()==&second,"Nested pipeline observer lost");
            bool isolated=false;
            std::thread other([&] { isolated=Observe::active()==nullptr; });
            other.join();
            require(isolated,"Pipeline observer leaked to another construction thread");
        }
        require(Observe::active()==&first,"Prior pipeline observer lost");
    }
    require(!Observe::active(),"Pipeline observer retained after scope exit");
    require(execute({},0)==0,"Empty pipeline batch created workers");
    rejects("At most 16",[]{ execute({},17); });
    for (unsigned workers : {0u,1u,2u,6u,16u}) {
        std::atomic_uint live = 0, calls = 0;
        std::array<std::atomic_uint,97> seen{};
        std::vector<Job> jobs;
        for (size_t i = 0; i < seen.size(); ++i)
            jobs.push_back({i%5,[&,i] { ++live; ++seen[i]; ++calls; --live; }});
        const auto count = execute(jobs,workers);
        require(count >= 1 && count <= (workers ? workers : 6),"Exceeded compiler concurrency");
        require(live == 0 && calls == seen.size(),"A compiler task escaped its batch");
        for (auto& times : seen) require(times==1,"Missed or duplicated a compiler task");

        // A failed job must reach the calling thread only after every
        // in-flight task has stopped using the owner's resources.
        jobs[2].build = [] { throw std::invalid_argument("shader build failed"); };
        rejects("shader build failed",[&]{ execute(jobs,workers); });
        require(live == 0,"Compiler error escaped before worker shutdown");
    }
    std::vector<int> order;
    std::vector<Job> jobs;
    for (auto i : {1,4,0,9}) jobs.push_back({size_t(i),[&,i] { order.push_back(i); }});
    execute(jobs,1);
    require(order == std::vector<int>({9,4,1,0}),"Large pipeline was scheduled late");

    for (const bool hit : {false,true}) {
        std::atomic_uint probes=0, ordinary=0, large=0;
        std::array<Job,4> warm{{
            {12,[&]{ ++ordinary; }},
            {4,[&]{ ++ordinary; },[]() -> bool { throw std::logic_error("Probed two pipelines"); }},
            {10,[&]{ ++large; },[&]{ ++probes; return hit; }},
            {6,[&]{ ++ordinary; }}
        }};
        execute(warm,3);
        require(probes==1 && ordinary==3 && large==unsigned(!hit),
                "A probe skipped or duplicated an ordinary pipeline");
        probes=0; ordinary=0; large=0;
        execute(warm,1);
        require(!probes && ordinary==3 && large==1,"Serial batch performed a duplicate lookup");
        probes=0; ordinary=0; large=0;
        warm[1].cached=[&]() -> bool { ++probes; throw std::invalid_argument("cached graphics error"); };
        rejects("cached graphics error",[&]{ execute(warm,3); });
        require(probes==1 && !ordinary && !large,"Retried or ignored a pipeline creation error");
    }
}

void storagePlanning() {
    // All intervals are closed. Two simultaneous 32-byte images may share
    // disjoint halves of an earlier 64-byte target, but not each other.
    const ImageInterval split[]{{0,1,64,16,7}, {2,3,32,8,6}, {2,4,32,32,3}, {5,6,64,8,7}};
    const auto plan = placeImages(split);
    require(plan.size() == 1 && plan[0].placements.size() == 4 && plan[0].alignment == 32 &&
            plan[0].bytes == 64 && plan[0].memoryTypes == 2, "Incorrect transient suballocation");
    const ImageInterval concurrent[]{{0,1,64,16,1}, {1,2,64,16,1}, {3,4,64,16,2}};
    require(placeImages(concurrent).size() == 3, "Live or memory-incompatible targets overlap");
    constexpr auto max = std::numeric_limits<uint64_t>::max();
    const ImageInterval overflow[]{{0,0,max,16,1}, {1,2,max-3,16,1}, {2,3,4,8,1}};
    require(placeImages(overflow).size() == 2, "Overflow in image alignment");
    for (auto invalid : std::array<ImageInterval,5>{{
        {1,0,1,1,1}, {1,unused,1,1,1}, {0,0,1,3,1}, {0,0,0,1,1}, {0,0,1,1,0}
    }}) {
        rejects("image requirements", [&] { (void)placeImages(std::span(&invalid,1)); });
    }

    // Exercise fragmented address ranges, unequal alignments, and chains
    // whose pairwise memory types intersect without one common type.
    std::mt19937 random(0x22320);
    for (unsigned trial = 0; trial < 500; ++trial) {
        std::vector<ImageInterval> images;
        for (size_t j = 0; j < 1 + trial%97; ++j) {
            const size_t first = random()%40;
            images.push_back({first,first+random()%9,1+random()%500,1ull << (random()%9),1u+random()%31u});
        }
        std::vector<unsigned> seen(images.size());
        for (const auto& block : placeImages(images)) {
            require(block.memoryTypes != 0, "Empty alias type intersection");
            for (const auto& a : block.placements) {
                const auto& x = images.at(a.image);
                require(!seen[a.image]++, "Image bound more than once");
                require(a.offset%x.alignment == 0 && block.alignment%x.alignment == 0 &&
                        a.offset+x.bytes <= block.bytes && (block.memoryTypes & x.memoryTypes) == block.memoryTypes,
                        "Invalid alias requirement");
                for (const auto& b : block.placements) {
                    const auto& y = images[b.image];
                    if (a.image == b.image || x.last < y.first || x.first > y.last) continue;
                    require(a.offset+x.bytes <= b.offset || b.offset+y.bytes <= a.offset, "Live alias collision");
                }
            }
        }
        require(std::ranges::all_of(seen, [](unsigned n){ return n == 1; }), "Unassigned transient");
    }
}

bool transition(const Step& step, Access before, Access after) {
    return std::ranges::any_of(step.barriers, [&](const auto& barrier) {
        return barrier.before == before && barrier.after == after;
    });
}

// Exercise envelope validation without feeding synthetic data to Vulkan.
void pipelineFiles() {
    using namespace cosmic::vk::pipeline_files;
    VkPhysicalDeviceProperties gpu{};
    gpu.vendorID = 17;
    gpu.deviceID = 12;
    gpu.driverVersion = 77;
    gpu.pipelineCacheUUID[VK_UUID_SIZE-1] = 65;
    VkPipelineCacheHeaderVersionOne binary{};
    binary.headerSize = sizeof(binary);
    binary.headerVersion = VK_PIPELINE_CACHE_HEADER_VERSION_ONE;
    binary.vendorID = gpu.vendorID;
    binary.deviceID = gpu.deviceID;
    std::ranges::copy(gpu.pipelineCacheUUID,binary.pipelineCacheUUID);
    Payload payload(sizeof(binary)+64,std::byte{11});
    std::memcpy(payload.data(),&binary,sizeof(binary));
    Header header;
    header.driver = gpu.driverVersion;
    auto encode = [&] {
        header.bytes = payload.size();
        header.hash = checksum(payload);
        std::string source(reinterpret_cast<const char*>(&header),sizeof(header));
        return source.append(reinterpret_cast<const char*>(payload.data()),payload.size());
    };
    auto decode = [&](std::string bytes) {
        std::istringstream input(std::move(bytes));
        const auto archive=readArchive(input,gpu);
        return readGroup(input,archive,0,gpu);
    };
    const auto original = encode();
    require(decode(original) == payload,"Valid pipeline payload rejected");
    std::istringstream input(original);
    const auto legacy=readArchive(input,gpu);
    const CacheVersion known=legacy.index.entries[0].version;
    require(legacy.legacy && legacy.count==1 && readGroup(input,legacy,0,gpu)==payload &&
            known.bytes==payload.size() && known.hash==header.hash,"Verified pipeline hash lost");
    std::istringstream unchanged(original);
    require(readGroup(unchanged,readArchive(unchanged,gpu),0,gpu,known).empty() &&
            std::streamoff(unchanged.tellg())==std::streamoff(sizeof(Header)),"Re-read an unchanged sibling pipeline cache");
    // Two tabs may save different entries without changing the file size.
    payload.back() ^= std::byte{1};
    auto other=encode();
    std::istringstream sibling(other);
    const auto replacement=readArchive(sibling,gpu);
    require(readGroup(sibling,replacement,0,gpu,known)==payload &&
            replacement.index.entries[0].version.hash==header.hash &&
            header.hash!=known.hash,"Missed a replacement pipeline cache of the same size");
    other.back() ^= 1;
    std::istringstream corrupt(other);
    require(readGroup(corrupt,readArchive(corrupt,gpu),0,gpu,known).empty(),"Accepted corrupt sibling pipeline data");
    payload.back() ^= std::byte{1};
    auto maximum=header;
    maximum.bytes=limit;
    require(validLength(maximum,limit+sizeof(Header)),"Rejected a full-size v1 cache");
    ++maximum.bytes;
    require(!validLength(maximum,limit+sizeof(Header)+1),"Accepted an oversized v1 cache");
    maximum.magic=archiveMagic;
    maximum.bytes=prefix+capacity;
    require(validLength(maximum,limit),"Envelope is missing from the v2 cache budget");
    ++maximum.bytes;
    require(!validLength(maximum,limit+1),"Accepted an oversized v2 archive");
    require(snapshotSize(capacity,capacity)==capacity && !snapshotSize(1024,1023) &&
            snapshotSize(capacity+1,limit)==capacity && snapshotSize(size_t(-1),1024)==1024 &&
            !snapshotSize(limit+1,sizeof(binary)) && !snapshotSize(sizeof(binary),capacity),
            "Split a fitting group or exceeded the driver snapshot budget");
    for (size_t i = 0; i < original.size(); ++i) {
        auto wrong = original;
        wrong[i] ^= 1;
        require(decode(wrong).empty(),"Single bit corruption accepted");
        require(decode(original.substr(0,i)).empty(),"Truncated pipeline file accepted");
    }
    require(decode(original+"x").empty(),"Trailing bytes accepted");

    // Validate independent lookup, checksums and recency without Vulkan.
    constexpr auto surface=materialKey(1,0), layers=materialKey(0,1);
    static_assert(surface!=layers && materialKey(0,0)==common);
    Archive archive;
    Payload alternate=payload;
    alternate.back()^=std::byte{1};
    require(archive.append(common,known) && archive.append(surface,{alternate.size(),checksum(alternate)}) &&
            !archive.append(surface,known) && !archive.append(layers,{capacity,0}),
            "Accepted an invalid pipeline directory");
    archive.index.legacyKeys[0]=layers;
    archive.touch(surface);
    archive.touch(layers);
    std::ostringstream output;
    require(archive.writeHeader(output,gpu.driverVersion),"Could not encode pipeline directory");
    for (const Payload* part:{&payload,&alternate})
        output.write(reinterpret_cast<const char*>(part->data()),std::streamsize(part->size()));
    const auto grouped=output.str();
    std::istringstream stream(grouped);
    const auto loaded=readArchive(stream,gpu);
    require(!loaded.legacy && loaded.count==2 && loaded.find(surface)==1 && loaded.find(layers)==2 &&
            loaded.index.legacyKeys[0]==layers && loaded.usage.order[0]==1 &&
            std::streamoff(stream.tellg())==std::streamoff(sizeof(Header)+prefix),
            "Archive lookup lost metadata or loaded unrelated data");
    require(readGroup(stream,loaded,0,gpu,known).empty() &&
            std::streamoff(stream.tellg())==std::streamoff(sizeof(Header)+prefix) &&
            readGroup(stream,loaded,1,gpu,known)==alternate && readGroup(stream,loaded,0,gpu)==payload,
            "Cache groups cannot be read independently or missed an equal-size replacement");
    auto damaged=grouped;
    damaged.back()^=1;
    std::istringstream isolated(damaged);
    const auto salvage=readArchive(isolated,gpu);
    require(readGroup(isolated,salvage,1,gpu).empty() && readGroup(isolated,salvage,0,gpu)==payload,
            "Damaged group leaked into Vulkan or poisoned an intact sibling");
    damaged=grouped;
    damaged[sizeof(Header)+sizeof(Directory)]^=1;
    std::istringstream torn(damaged);
    const auto fallback=readArchive(torn,gpu);
    require(fallback.usage.order[0]==0 && readGroup(torn,fallback,1,gpu)==alternate,
            "Torn recency hint affected the driver data");
    damaged=grouped;
    damaged[sizeof(Header)]^=1;
    require(decode(damaged).empty() && decode(grouped+"x").empty() &&
            decode(grouped.substr(0,grouped.size()-1)).empty(),"Accepted a damaged cache directory");

    // Simulate pressure using lengths only. Promote the last group, admit
    // one new group, and retain the working set without trimming a binary.
    constexpr auto mib=1024u*1024u;
    Archive old, next;
    require(old.append(common,{48*mib,1}) && old.append(surface,{32*mib,2}) &&
            old.append(layers,{32*mib,3}) && next.append(materialKey(1,1),{32*mib,4}),
            "Unexpected snapshot size limit");
    old.touch(layers);
    for (size_t i=0;i<old.count;++i) {
        const auto& entry=old.index.entries[old.usage.order[i]];
        next.append(entry.key,entry.version);
    }
    require(next.count==3 && next.find(layers)==1 && next.find(common)==2 &&
            next.find(surface)==next.count && next.bytes==112*mib,"Did not retain the most recent complete groups");
    Archive full;
    for (size_t i=0;i<maxGroups;++i) require(full.append(i,known),"Short pipeline directory");
    require(!full.append(maxGroups,known),"Unbounded pipeline directory");

    // A v1 migration cannot assume that a driver's bounded subset still
    // contains every source key. Give an independent material a slot even
    // when the common v1 payload by itself exceeds the entire file budget.
    Archive migrated;
    require(migrated.append(surface,{32*mib,1}) &&
            migrated.append(common,{snapshotSize(limit+1,capacity-migrated.bytes),2}) &&
            migrated.bytes==capacity,"Saturated legacy cache displaced an active material");
    const decltype(Directory::legacyKeys) aliases{surface,layers};
    migrated.inheritAliases(aliases,false);
    require(migrated.index.legacyKeys==decltype(Directory::legacyKeys){},
            "A partial legacy snapshot retained stale routing aliases");
    migrated.inheritAliases(aliases,true);
    require(migrated.index.legacyKeys[0]==layers && !migrated.index.legacyKeys[1],
            "An inherited alias hid an independent material group");

    ++gpu.driverVersion;
    require(decode(original).empty() && decode(grouped).empty(),"Different driver accepted");
    --gpu.driverVersion;
    ++gpu.vendorID;
    require(decode(original).empty() && decode(grouped).empty(),"Different vendor accepted");
    --gpu.vendorID;
    ++gpu.deviceID;
    require(decode(original).empty() && decode(grouped).empty(),"Different device accepted");
    --gpu.deviceID;
    ++gpu.pipelineCacheUUID[VK_UUID_SIZE-1];
    require(decode(original).empty() && decode(grouped).empty(),"Different cache UUID accepted");
    --gpu.pipelineCacheUUID[VK_UUID_SIZE-1];
    payload[0] ^= std::byte{1};
    require(decode(encode()).empty(),"Invalid driver header size accepted");
    payload[0] ^= std::byte{1};
    payload.resize(sizeof(binary));
    require(decode(encode()).empty(),"Empty driver payload accepted");
}

void scheduling() {
    Graph graph;
    auto consumer = graph.pass("consume", true);
    auto unusedColor = graph.transient("diagnostic", Kind::Color);
    (void)graph.write(graph.pass("unused diagnostics"), unusedColor, Access::ColorWrite);
    auto hdr = graph.transient("HDR", Kind::Color);
    auto dead = graph.write(graph.pass("discarded clear"), hdr, Access::ColorWrite);
    auto image = graph.write(graph.pass("draw"), dead, Access::ColorWrite);
    graph.read(consumer, image, Access::Sampled);

    const auto plan = graph.compile();
    require(plan.steps.size() == 2 && plan.steps.front().name == "draw" &&
            plan.steps.back().name == "consume", "Data dependencies or culling");
    require(plan.resources.at(unusedColor.index).first == unused, "Unused allocation retained");
    const auto& lifetime = plan.resources.at(hdr.index);
    require(!lifetime.imported && lifetime.first == 0 && lifetime.last == 1 &&
            lifetime.finalState == Access::Sampled, "Incorrect transient lifetime");
    require(transition(plan.steps.front(), Access::Undefined, Access::ColorWrite) &&
            transition(plan.steps.back(), Access::ColorWrite, Access::Sampled), "HDR barriers");
}

void versionOrdering() {
    Graph graph;
    auto depth = graph.external("Shadow", Kind::Depth, Access::Sampled);
    auto overwrite = graph.pass("overwrite", true);
    auto updated = graph.write(overwrite, depth, Access::DepthWrite);
    graph.read(graph.pass("old reader A", true), depth, Access::Sampled);
    graph.read(graph.pass("old reader B", true), depth, Access::Sampled);
    graph.read(graph.pass("new reader", true), updated, Access::Sampled);

    const auto plan = graph.compile();
    require(plan.steps.size() == 4 && plan.steps[2].pass == overwrite.index, "Write before last reader");
    require(plan.steps[0].barriers.empty() && plan.steps[1].barriers.empty(), "Redundant read barriers");
    require(transition(plan.steps[2], Access::Sampled, Access::DepthWrite) &&
            transition(plan.steps[3], Access::DepthWrite, Access::Sampled), "Version transitions");
}

void invalidGraphs() {
    Graph graph, other;
    auto color = graph.transient("color", Kind::Color);
    auto pass = graph.pass("draw");
    rejects("no output", [&] { (void)graph.compile(); });
    rejects("incompatible", [&] { graph.read(pass, color, Access::DepthReadSampled); });
    rejects("read before initialization", [&] { graph.read(pass, color, Access::Sampled); });
    rejects("duplicate", [&] { graph.pass("draw"); });
    rejects("foreign", [&] { (void)graph.write(other.pass("foreign"), color, Access::ColorWrite); });
    rejects("incompatible", [&] { (void)graph.write(pass, color, Access::DepthWrite); });
    rejects("Invalid initial", [&] { (void)graph.transient("wrong", Kind::BackBuffer); });
    auto written = graph.write(pass, color, Access::ColorWrite);
    rejects("conflicting", [&] { graph.read(pass, written, Access::Sampled); });
    auto second = graph.pass("second", true);
    rejects("stale", [&] { (void)graph.write(second, color, Access::ColorWrite); });
    auto otherColor = graph.transient("other color", Kind::Color);
    auto depends = graph.write(second, otherColor, Access::ColorWrite);
    graph.read(pass, depends, Access::Sampled);
    graph.read(second, written, Access::Sampled);
    rejects("cycle", [&] { (void)graph.compile(); });
}

void presentationRecovery() {
    using namespace cosmic::vk;
    for (const char* operation : {"Acquire","Present"}) {
        Presentation state;
        require(state.pending() && !state.reconnect,"Missing initial swapchain");
        state.invalid = false;
        require(state.accept(VK_SUCCESS,operation) && !state.pending(),"Valid image invalidated the surface");
        require(state.accept(VK_SUBOPTIMAL_KHR,operation) && state.invalid && !state.reconnect,
                "Suboptimal image must be delivered and refreshed");
        state.invalid = false;
        require(!state.accept(VK_ERROR_OUT_OF_DATE_KHR,operation) && state.invalid && !state.reconnect,
                "Outdated swapchain needs a retry");
        state.invalid = false;
        require(!state.accept(VK_ERROR_SURFACE_LOST_KHR,operation) && state.invalid && state.reconnect,
                "Lost surface must be replaced");
        bool fatal = false;
        try {
            state.accept(VK_ERROR_DEVICE_LOST,operation);
        } catch (const cosmic::DeviceLost&) { fatal = true; }
        require(fatal,"Device loss reported as a recoverable surface error");
    }
    const auto alpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    require(Presentation::compositeAlpha(alpha) == alpha &&
            Presentation::compositeAlpha(alpha | VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ==
                VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,"Unsupported presentation alpha mode");
    unsigned tries = 0;
    auto values = enumerate<int>([&](uint32_t* n, int* out) {
        if (!out) { *n = tries ? 2 : 1; return VK_SUCCESS; }
        if (!tries++) return VK_INCOMPLETE;
        out[0] = 3;
        out[1] = 5;
        return VK_SUCCESS;
    });
    require(tries == 2 && values == std::vector<int>{3,5},"Changing surface list truncated");
}

void presentation() {
    Graph graph;
    auto image = graph.external("swap", Kind::BackBuffer, Access::Acquired);
    auto output = graph.write(graph.pass("display", true), image, Access::ColorWrite);
    rejects("Missing presentation", [&] { (void)graph.compile(); });
    graph.read(graph.pass("present"), output, Access::Present);
    graph.read(graph.pass("readback", true), output, Access::CopySource);
    auto plan = graph.compile();
    require(plan.steps.back().name == "present" &&
            transition(plan.steps.back(), Access::CopySource, Access::Present),
            "Presentation must follow the last consumer");
    graph.read(graph.pass("second present"), output, Access::Present);
    rejects("Duplicate export", [&] { (void)graph.compile(); });
}

void inPlaceCompute() {
    Graph graph;
    auto buffer = graph.transient("illumination", Kind::Buffer);
    auto seed = graph.pass("initialize");
    auto accumulate = graph.pass("integrate");
    rejects("read before initialization", [&] { (void)graph.write(accumulate, buffer, Access::ComputeReadWrite); });
    buffer = graph.write(seed, buffer, Access::ComputeWrite);
    auto result = graph.write(accumulate, buffer, Access::ComputeReadWrite);
    graph.read(graph.pass("render", true), result, Access::StorageRead);
    auto plan = graph.compile();
    require(plan.steps.size() == 3 && plan.steps.front().name == "initialize" &&
            transition(plan.steps[1], Access::ComputeWrite, Access::ComputeReadWrite) &&
            transition(plan.steps[2], Access::ComputeReadWrite, Access::StorageRead),
            "An in-place update lost its producer or memory dependency");
}

void indirectBarrier() {
    Graph graph;
    auto buffer = graph.transient("commands", Kind::Buffer);
    auto commands = graph.write(graph.pass("cull"), buffer, Access::ComputeWrite);
    graph.read(graph.pass("execute", true), commands, Access::IndirectRead);
    const auto plan = graph.compile();
    require(transition(plan.steps.back(), Access::ComputeWrite, Access::IndirectRead),
            "Missing indirect dependency");
    auto src = cosmic::vk::scope(Access::ComputeWrite);
    auto dst = cosmic::vk::scope(Access::IndirectRead);
    require(src.stage == VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT && src.access == VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT &&
            dst.stage == VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT && dst.access == VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
            "Incorrect Vulkan scopes for indirect commands");
}

void transferPlans() {
    using Plan=cosmic::vk::TextureCopyPlan;
    constexpr uint64_t budget=32ull<<20;
    for (uint32_t color:{2048u,4096u}) {
        const auto surface=color/2;
        uint64_t layer=0,total=0;
        uint32_t row=0,steps=0;
        while (layer<3) {
            const Plan plan(1,1,color,surface,1024,layer,row,budget);
            require(plan.bytes && plan.bytes<=budget && steps<10,"Texture prefetch exceeded its byte or progress contract");
            if (!steps && color==4096)
                require(plan.nextRow==2048 && !plan.nextLayer,"A 4K layer did not split at the 32 MiB boundary");
            total+=plan.bytes;
            row=plan.nextRow;
            layer=plan.nextLayer;
            ++steps;
        }
        require(!row && total==4ull*(color*color+surface*surface+1024*1024),"Missing or repeated texture rows");
        std::cout << color << "px array batch " << total << " bytes, " << steps << " bounded steps\n";
    }
    const Plan tiny(1000,0,1,1,0,0,0,budget);
    require(tiny.count==tiny.chunks.size() && tiny.bytes==4*tiny.count,"Unbounded tiny texture command batch");
}

void particlePlans() {
    using Command=FrameGraph::Command;
    using Capture=FrameGraph::Capture;
    for (auto path:{RenderPath::Forward,RenderPath::GBuffer,RenderPath::Visibility}) {
        for (auto capture:{Capture::None,Capture::Display,Capture::Linear}) {
            for (bool enabled:{false,true}) {
                const bool deferred=path!=RenderPath::Forward;
                FrameGraph graph(FrameGraph::Sun::Build,!deferred,capture,FrameGraph::Visibility::Direct,
                                 path,AmbientMode::Off,{.temporalAA=deferred,.defocus=true,.particles=enabled});
                const auto& steps=graph.plan().steps;
                auto find=[&](Command command) {
                    return std::ranges::find_if(steps,[&](const Step& step) { return graph.command(step)==command; });
                };
                auto compute=find(Command::ParticleMotion),draw=find(Command::ParticleDraw),resolve=find(Command::ParticleResolve);
                if (!enabled) {
                    require(compute==steps.end() && draw==steps.end() && resolve==steps.end(),
                            "Empty cameras retained particle passes");
                    continue;
                }
                auto pupil=find(Command::PupilBounds);
                require(compute<draw && draw<resolve && resolve<pupil && pupil!=steps.end(),
                        "Particle motion, draw and resolve must precede the lens");
                require(!deferred || find(Command::Antialias)<draw,"Particles entered the TAA history");
                require(transition(*draw,Access::ComputeWrite,Access::StorageRead) &&
                        transition(*draw,Access::ColorWrite,Access::Sampled),"Missing particle draw dependencies");
                require(transition(*resolve,Access::ColorWrite,Access::Sampled) &&
                        transition(*pupil,Access::ColorWrite,Access::RasterSample),"Missing particle resolve dependencies");
            }
        }
    }
}

void texturePlans() {
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    using Capture = FrameGraph::Capture;
    using Command = FrameGraph::Command;
    rejects("visibility buffer",[] {
        FrameGraph(Sun::Cached,false,Capture::None,Vis::Direct,RenderPath::GBuffer,AmbientMode::Off,{.textureFeedback=true});
    });
    rejects("Local decal history",[] {
        FrameGraph(Sun::Cached,false,Capture::None,Vis::Direct,RenderPath::GBuffer,AmbientMode::Off,
                   {.temporalAA=true,.decalHistory=true});
    });
    rejects("Local decal history",[] {
        FrameGraph(Sun::Cached,false,Capture::None,Vis::Direct,RenderPath::GBuffer,AmbientMode::Off,
                   {.textureStreaming=true,.decalHistory=true});
    });
    for (bool offscreen : {false,true})
        for (auto mode : {Vis::Direct,Vis::Indirect,Vis::Inspect})
            for (bool pose : {false,true}) {
                FrameGraph graph(Sun::Build,false,Capture::None,mode,RenderPath::Visibility,AmbientMode::Temporal,
                                 {.temporalAA=true,.deformation=pose,.offscreen=offscreen,.textureFeedback=true,
                                  .textureStreaming=true,.decalHistory=pose});
                const auto& plan = graph.plan();
                const auto ages = std::ranges::find(plan.resources,"Decal age",&Lifetime::name);
                require((ages != plan.resources.end()) == pose,"Unexpected decal age target");
                if (pose) require(!ages->imported && ages->first < ages->last &&
                                  graph.command(plan.steps.at(ages->first)) == Command::DecalHistory &&
                                  graph.command(plan.steps.at(ages->last)) == Command::Antialias &&
                                  transition(plan.steps.at(ages->last),Access::ColorWrite,Access::Sampled),
                                  "Decal age must remain valid through the local temporal reset");
                require(graph.command(plan.steps[plan.steps.size()-2]) == Command::TextureUpload &&
                        graph.command(plan.steps.back()) == Command::Finish,
                        "Texture upload was dropped or scheduled before shader reads");
                const auto hits = std::ranges::find(plan.resources,"Packet and triangle",&Lifetime::name);
                const auto demand = std::ranges::find(plan.resources,"Texture demand",&Lifetime::name);
                require(hits != plan.resources.end() && demand != plan.resources.end() &&
                        graph.command(plan.steps.at(hits->first)) == Command::Visibility &&
                        graph.command(plan.steps.at(demand->first)) == Command::TextureFeedback &&
                        hits->first < demand->first && hits->last >= demand->first &&
                        demand->finalState == Access::HostRead && demand->imported &&
                        transition(plan.steps.back(),Access::ComputeWrite,Access::HostRead),
                        "Texture demand did not see live packet IDs or publish a host result");
                const auto scope = cosmic::vk::scope(Access::ShaderSample);
                require((scope.stage & VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT) &&
                        (scope.stage & VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT) &&
                        std::ranges::any_of(plan.steps,[](const auto& step) {
                            return transition(step,Access::ColorWrite,Access::ShaderSample);
                        }),"Missing shared visibility transition for resolve and feedback");
            }
}

void viewportPlans() {
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    using Capture = FrameGraph::Capture;
    using Command = FrameGraph::Command;
    // Publishing to another graphics pass must keep the display transform
    // alive without a WSI image, host readback or diagnostic side effect.
    for (auto capture : {Capture::None,Capture::Linear,Capture::Display})
        for (auto path : {RenderPath::Visibility,RenderPath::GBuffer,RenderPath::Forward})
            for (bool reference : {false,true}) {
                if (reference && path == RenderPath::Forward) continue;
                FrameGraph graph(reference ? Sun::Absent : Sun::Build,false,capture,Vis::Direct,
                                 path,AmbientMode::Off,{.rays=reference,.pathTrace=reference,.offscreen=true});
                const auto& plan = graph.plan();
                const auto target = std::ranges::find(plan.resources,"Viewport output",&Lifetime::name);
                require(target != plan.resources.end() && target->imported && target->finalState == Access::Sampled &&
                        graph.command(plan.steps.at(target->first)) == Command::Display &&
                        plan.steps.back().name == "cosmic.publish",
                        "Offscreen output removed or published in wrong state");
                require(transition(plan.steps.at(target->first),Access::Sampled,Access::ColorWrite) &&
                        transition(plan.steps.back(),capture == Capture::Display ?
                                   Access::CopySource : Access::ColorWrite,Access::Sampled),
                        "Viewport use missing external image transitions");
            }
}

void framePlan(FrameGraph::Sun sun, bool msaa, bool capture, FrameGraph::Visibility mode,
               RenderPath path = RenderPath::Forward, AmbientMode ao = AmbientMode::Off, bool trace = false,
               bool clearcoat = false,bool optical = false) {
    using Sun = FrameGraph::Sun;
    using Command = FrameGraph::Command;
    using Vis = FrameGraph::Visibility;
    FrameGraph graph(sun, msaa, capture ? FrameGraph::Capture::Display : FrameGraph::Capture::None, mode, path, ao,
                     {.rays=trace, .clearcoat=clearcoat, .opticalLayers=optical});
    const auto& plan = graph.plan();
    auto step = plan.steps.begin();
    auto next = [&](Command expected) -> const Step& {
        require(step != plan.steps.end() && graph.command(*step) == expected, "Unexpected frame pass");
        return *step++;
    };
    if (sun == Sun::Traced)
        require(std::ranges::none_of(plan.resources, [](const auto& r) { return r.name == "Sun depth"; }),
                "Traced sun imported a shadow map");
    const bool writesShadow = sun == Sun::Build || sun == Sun::Refresh;
    if (writesShadow) {
        const auto& shadow = next(Command::Shadow);
        require(transition(shadow, sun == Sun::Build ? Access::Undefined : Access::Sampled,
                           Access::DepthWrite), "Shadow overwrite must wait for earlier readers");
    }
    if (trace) {
        const auto& build = next(Command::RayScene);
        require(transition(build, Access::Undefined, Access::AccelerationBuild), "Missing world acceleration build");
    }
    if (mode != Vis::Direct) {
        const auto& cull = next(Command::Cull);
        require(transition(cull, Access::Undefined, Access::ComputeWrite), "Missing command output");
    }
    const bool ids = path == RenderPath::Visibility;
    const bool deferred = path != RenderPath::Forward;
    const int attachments=optical ? 8 : clearcoat ? 7 : 6;
    auto resource = [&](std::string_view name) {
        return std::ranges::count(plan.resources,name,[](const auto& r) { return r.name; });
    };
    require(resource("Specular reflectance")==int(deferred) && resource("Clearcoat")==int(deferred && (clearcoat || optical)) &&
            resource("Optical layers")==int(deferred && optical),
            "Deferred material attachments must match the enabled layers");
    const auto& raster = next(ids ? Command::Visibility : deferred ? Command::GBuffer : Command::Scene);
    require(transition(raster, Access::ComputeWrite, Access::IndirectRead) == (mode != Vis::Direct),
            "Camera commands not synchronized before drawing");
    require(transition(raster, Access::Undefined, Access::DepthWrite), "Camera depth missing");
    const auto writes = std::ranges::count(raster.barriers, Access::ColorWrite, &Barrier::after);
    require(writes == (path == RenderPath::GBuffer ? attachments : msaa ? 2 : 1), "Incorrect number of color targets");
    if (ids) {
        const auto& resolve = next(Command::Resolve);
        require(transition(resolve, Access::ColorWrite, Access::Sampled) &&
                std::ranges::count(resolve.barriers, Access::ColorWrite, &Barrier::after) == attachments,
                "Material resolve must sample IDs and write all deferred layers");
    }
    if (ao != AmbientMode::Off) {
        const auto& pyramid = next(Command::DepthPyramid);
        require(transition(pyramid, Access::DepthWrite, Access::DepthReadSampled) &&
                transition(pyramid, Access::Undefined, Access::ColorWrite), "Depth hierarchy input and output");
        const auto& horizons = next(Command::Horizons);
        require(std::ranges::count(horizons.barriers, Access::ColorWrite, &Barrier::before) == 2,
                "GTAO must sample the pyramid and shading normals");
        const auto& filter = next(Command::Spatial);
        require(transition(filter, Access::ColorWrite, Access::Sampled), "Missing raw visibility");
        if (ao == AmbientMode::Temporal) {
            const auto& history = next(Command::Temporal);
            require(transition(history, Access::Sampled, Access::ColorWrite) &&
                    std::ranges::count(history.barriers, Access::ColorWrite, &Barrier::before) == 2,
                    "Temporal filtering needs prior history reads to finish and velocity and filtered AO to be ready");
        }
    }
    const auto& light = deferred ? next(Command::Lighting) : raster;
    require(transition(light, Access::AccelerationBuild, Access::RayRead) == trace, "Missing build-to-traversal barrier");
    require(transition(light, Access::DepthWrite, Access::Sampled) == writesShadow,
            "Cached shadow must not be transitioned again");
    if (deferred) {
        require(transition(light, Access::DepthWrite, Access::DepthReadSampled) == (ao == AmbientMode::Off) &&
                transition(light, Access::Undefined, Access::ColorWrite) &&
                std::ranges::count(light.barriers, Access::ColorWrite, &Barrier::before) ==
                    attachments-int(ao == AmbientMode::Temporal),
                "Lighting must sample remaining attachments and share depth with overlays");
    }
    if (mode == Vis::Inspect) {
        const auto& copy = next(Command::Inspect);
        require(transition(copy, Access::IndirectRead, Access::CopySource) &&
                transition(copy, Access::Undefined, Access::CopyDestination), "Visibility readback");
        require(std::ranges::any_of(copy.barriers, [](const auto& barrier) {
            return barrier.after == Access::CopySource && barrier.producer == Access::ComputeWrite;
        }), "Second buffer reader lost the compute producer");
    }
    const auto& display = next(Command::Display);
    require(transition(display, Access::Acquired, Access::ColorWrite) &&
            transition(display, Access::ColorWrite, Access::Sampled), "Invalid display pass");
    if (capture) {
        const auto& copy = next(Command::Capture);
        require(transition(copy, Access::ColorWrite, Access::CopySource), "Missing copy source");
    }
    const auto& finish = next(Command::Finish);
    require(transition(finish, capture ? Access::CopySource : Access::ColorWrite, Access::Present),
            "Invalid presentation barrier");
    const auto reads = std::ranges::count(finish.barriers, Access::HostRead, &Barrier::after);
    require(reads == int(capture) + int(mode == Vis::Inspect), "Missing host read barrier");
    require(step == plan.steps.end(), "Extra frame pass");
}

void posePlans() {
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    using Command = FrameGraph::Command;
    // Forward, two deferred paths with no rays, software or hardware
    // queries, then both progressive path tracers.
    auto check = [](RenderPath path, bool rays, bool software, bool reference) {
        FrameGraph g(reference ? Sun::Absent : Sun::Build,false,FrameGraph::Capture::Linear,
                     reference ? Vis::Direct : Vis::Indirect,path,AmbientMode::Off,
                     {.rays=rays,.pathTrace=reference,.cache=rays && !reference,
                      .software=software,.deformation=true});
        const auto& steps = g.plan().steps;
        require(g.command(steps.front()) == Command::UploadPose &&
                std::ranges::count(steps,Command::UploadPose,[&](auto& step) { return g.command(step); }) == 1,
                "Geometry reader preceded the shared pose upload");
        if (rays && !reference) {
            const auto update = std::ranges::find(steps,Command::SurfaceTransport,
                [&](const Step& step) { return g.command(step); });
            require(update != steps.end() &&
                    transition(*update,Access::ComputeReadWrite,Access::ComputeWrite) == !software,
                    "Motion selection must finish before transport reuses its output");
        }
    };
    check(RenderPath::Forward,false,false,false);
    for (auto path : {RenderPath::Visibility,RenderPath::GBuffer}) {
        check(path,false,false,false);
        for (bool software : {false,true}) check(path,true,software,false);
    }
    for (bool software : {false,true}) check(RenderPath::Visibility,true,software,true);
}

void referencePlans() {
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    using Command = FrameGraph::Command;
    constexpr auto path = RenderPath::Visibility;
    constexpr auto off = AmbientMode::Off;
    for (bool reference : {false, true}) {
        FrameGraph graph(reference ? Sun::Absent : Sun::Build, false, FrameGraph::Capture::Linear,
                         Vis::Direct, path, off, {.rays=true, .pathTrace=reference});
        const auto& steps = graph.plan().steps;
        const auto& copy = steps[steps.size()-3];
        require(graph.command(copy) == Command::CaptureLinear &&
                transition(copy, Access::ColorWrite, Access::CopySource) &&
                transition(steps[steps.size()-2], Access::CopySource, Access::Sampled) &&
                transition(steps.back(), Access::CopyDestination, Access::HostRead), "Linear output capture");
    }
    rejects("Path tracing", [] { FrameGraph(Sun::Cached, false, FrameGraph::Capture::None, Vis::Direct, path, off, {.rays=true, .pathTrace=true}); });
    rejects("Path tracing", [] { FrameGraph(Sun::Absent, false, FrameGraph::Capture::None, Vis::Indirect, path, off, {.rays=true, .pathTrace=true}); });
    rejects("Path tracing", [] { FrameGraph(Sun::Absent, false, FrameGraph::Capture::None, Vis::Direct, path, off, {.pathTrace=true}); });
    rejects("Path tracing", [] { FrameGraph(Sun::Absent, false, FrameGraph::Capture::None, Vis::Direct, RenderPath::Forward, off, {.rays=true, .pathTrace=true}); });
    for (bool capture : {false, true}) {
        FrameGraph graph(Sun::Absent, false, capture ? FrameGraph::Capture::Display : FrameGraph::Capture::None, Vis::Direct, path, off, {.rays=true, .pathTrace=true});
        const auto& steps = graph.plan().steps;
        require(steps.size() == 4 + capture && graph.command(steps[0]) == Command::RayScene &&
                graph.command(steps[1]) == Command::TracePaths && graph.command(steps[2]) == Command::Display &&
                graph.command(steps.back()) == Command::Finish, "Unexpected raster pass on the path tracing graph");
        require(transition(steps[1], Access::AccelerationBuild, Access::RayRead) &&
                transition(steps[1], Access::Sampled, Access::ColorWrite) &&
                transition(steps[2], Access::ColorWrite, Access::Sampled), "Path tracing history synchronization");
    }
}

void softwarePlans() {
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    using Capture = FrameGraph::Capture;
    using Command = FrameGraph::Command;
    constexpr auto path = RenderPath::Visibility;
    rejects("Software traversal", [] {
        FrameGraph(Sun::Cached,false,Capture::None,Vis::Direct,path,AmbientMode::Off,{.software=true});
    });
    for (bool cache : {false,true}) {
        for (auto capture : {Capture::None,Capture::Display,Capture::Linear}) {
            FrameGraph g(Sun::Build,false,capture,Vis::Direct,path,AmbientMode::Temporal,
                        {.rays=true,.cache=cache,.filterLighting=cache,.volumeTile=12,.software=true});
            for (const Step& step : g.plan().steps) {
                require(g.command(step) != Command::RayScene, "Unexpected hardware build on a software device");
                for (const auto& barrier : step.barriers)
                    require(barrier.after != Access::AccelerationBuild && barrier.after != Access::RayRead,
                            "Hardware traversal barrier on a software device");
            }
        }
    }
    for (bool lens : {false,true}) {
        for (auto capture : {Capture::None,Capture::Display,Capture::Linear}) {
            FrameGraph g(Sun::Absent,false,capture,Vis::Direct,path,AmbientMode::Off,
                        {.rays=true,.pathTrace=true,.optics=lens,.meter=lens,.software=true});
            const auto& steps = g.plan().steps;
            require(g.command(steps[0]) == Command::TracePaths &&
                    transition(steps[0],Access::ShaderSample,Access::StorageImageWrite),
                    "Software accumulation image missing compute transition");
            const auto after = capture == Capture::Linear ? Access::CopySource : Access::ShaderSample;
            const auto consumer = capture == Capture::Linear ? Command::CaptureLinear :
                                  lens ? Command::Meter : Command::Display;
            const auto firstUse = std::ranges::find_if(steps,[&](const Step& step) {
                return g.command(step) == consumer;
            });
            require(firstUse != steps.end() && transition(*firstUse,Access::StorageImageWrite,after),
                    "Software path result not visible to next consumer");
        }
    }
}

void skyPlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Vis = FrameGraph::Visibility;
    using Sun = FrameGraph::Sun;
    for (auto capture : {Capture::None,Capture::Linear,Capture::Display}) {
        for (auto path : {RenderPath::Forward, RenderPath::GBuffer, RenderPath::Visibility}) {
            for (int mode = 0; mode < (path == RenderPath::Forward ? 1 : 5); ++mode) {
                const bool reference = mode >= 3, cache = mode == 2;
                FrameGraph g(reference ? Sun::Absent : Sun::Build,false,capture,Vis::Direct,path,AmbientMode::Off,
                             {.rays=mode>0,.pathTrace=reference,.cache=cache,.filterLighting=cache,
                              .volumeTile=cache ? 12u : 0u,.software=mode==4,.atmosphere=true});
                const auto consumer = reference ? Command::TracePaths : cache ? Command::MediumTransport :
                    path == RenderPath::Forward ? Command::Scene : Command::Lighting;
                const auto& steps = g.plan().steps;
                const auto find = [&](Command command) {
                    return std::ranges::find_if(steps,[&](const Step& s) { return g.command(s) == command; });
                };
                const auto sky = find(Command::Atmosphere), read = find(consumer);
                if (cache) {
                    auto surface = find(Command::SurfaceCapture);
                    require(surface != steps.end() && transition(*surface,Access::StorageRead,Access::ComputeReadWrite),
                            "Solar visibility needs the receiver data from the last frame");
                }
                require(sky < read && read != steps.end() && transition(*sky,Access::StorageRead,Access::ComputeWrite) &&
                        transition(*read,Access::ComputeWrite,Access::StorageRead),
                        "Sky update must wait for prior work and precede the first lighting consumer");
            }
        }
    }
}

void sharedLightingPlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Vis = FrameGraph::Visibility;
    using Sun = FrameGraph::Sun;
    rejects("Shared transport", [] {
        FrameGraph(Sun::Cached,false,Capture::None,Vis::Direct,RenderPath::Visibility,
                   AmbientMode::Off,{.rays=true,.sharedTransport=true});
    });
    for (auto path : {RenderPath::Visibility, RenderPath::GBuffer})
        for (auto capture : {Capture::None,Capture::Linear,Capture::Display})
            for (bool offscreen : {false,true})
                for (bool software : {false,true})
                    for (auto tile : {0u,12u}) {
                        FrameGraph graph(Sun::Cached,false,capture,Vis::Indirect,path,AmbientMode::Temporal,
                            {.rays=true,.cache=true,.temporalAA=true,.volumeTile=tile,.software=software,
                             .deformation=true,.offscreen=offscreen,.sharedTransport=true,.surfaceLookup=true});
                        const auto& plan = graph.plan();
                        for (const auto& step : plan.steps) {
                            const auto cmd = graph.command(step);
                            require(cmd != Command::SurfaceCapture && cmd != Command::SurfaceLookup && cmd != Command::SurfaceTransport &&
                                    cmd != Command::MediumTransport,
                                    "Companion camera advanced scene lighting");
                        }
                        auto imported = [&](std::string_view name) {
                            const auto r = std::ranges::find(plan.resources,name,&Lifetime::name);
                            return r != plan.resources.end() && r->imported && r->finalState == Access::StorageRead &&
                                   r->first < plan.steps.size();
                        };
                        require(imported("Surface attributes") && imported("Outgoing light") &&
                                imported("Medium probes") == bool(tile) &&
                                std::ranges::find(plan.resources,"Last outgoing light",&Lifetime::name) == plan.resources.end(),
                                "Camera did not consume the shared transport solution");
                        require((plan.steps.back().name == "cosmic.publish") == offscreen,
                                "Shared lighting changed the submission destination");
                    }
}

void surfacePlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Vis = FrameGraph::Visibility;
    using Sun = FrameGraph::Sun;
    for (auto path : {RenderPath::Visibility, RenderPath::GBuffer}) {
        for (auto capture : {Capture::None, Capture::Linear, Capture::Display}) {
            FrameGraph g(Sun::Cached, false, capture, Vis::Direct, path, AmbientMode::Temporal, {.rays=true, .cache=true});
            const auto& steps = g.plan().steps;
            require(g.command(steps[0]) == Command::RayScene &&
                    g.command(steps[1]) == Command::SurfaceCapture &&
                    g.command(steps[2]) == Command::SurfaceTransport, "Incorrect surface cache pass order");
            require(transition(steps[1], Access::AccelerationBuild, Access::RayRead) &&
                    transition(steps[1], Access::StorageRead, Access::ComputeWrite) &&
                    transition(steps[2], Access::StorageRead, Access::ComputeWrite) &&
                    transition(steps[2], Access::ComputeWrite, Access::StorageRead), "Missing surface cache dependencies");
            const auto shade = std::ranges::find_if(steps, [&](const Step& s) { return g.command(s) == Command::Lighting; });
            require(shade != steps.end() && transition(*shade, Access::ComputeWrite, Access::StorageRead),
                    "Lighting reads unfinished outgoing radiance");
        }
    }
}

void surfaceLookupPlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Vis = FrameGraph::Visibility;
    using Sun = FrameGraph::Sun;
    rejects("Surface lookup", [] {
        FrameGraph(Sun::Cached,false,Capture::None,Vis::Direct,RenderPath::Visibility,
                   AmbientMode::Off,{.rays=true,.surfaceLookup=true});
    });
    const auto readWrite=cosmic::vk::scope(Access::ComputeReadWrite);
    constexpr auto storage=VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    require((readWrite.stage & VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT) &&
            (readWrite.access & storage)==storage,"Pending samples need compute storage reads and writes");

    for (bool software : {false,true})
        for (bool deformation : {false,true})
            for (auto tile : {0u,12u})
                for (bool filter : {false,true})
                    for (bool lookup : {false,true}) {
                        FrameGraph graph(Sun::Traced,false,Capture::Display,Vis::Indirect,
                            RenderPath::Visibility,AmbientMode::Temporal,
                            {.rays=true,.cache=true,.filterLighting=filter,.splitLighting=filter,
                             .volumeTile=tile,.software=software,.atmosphere=true,.deformation=deformation,
                             .grouped=filter && !software,.surfaceLookup=lookup});
                        const auto& plan=graph.plan();
                        const auto& steps=plan.steps;
                        const auto command=[&](const Step& step) { return graph.command(step); };
                        const auto find=[&](Command stage) { return std::ranges::find(steps,stage,command); };
                        const auto outgoing=[&](const Step& step, Access before, Access after) {
                            return std::ranges::any_of(step.barriers,[&](const Barrier& b) {
                                return plan.resources.at(b.resource).name=="Outgoing light" &&
                                       b.before==before && b.after==after;
                            });
                        };
                        require(std::ranges::count(steps,Command::SurfaceLookup,command)==int(lookup) &&
                                std::ranges::count(steps,Command::SurfaceTransport,command)==1,
                                "Surface bounce repeated or missing a stage");
                        const auto resolve=find(Command::SurfaceTransport);
                        const auto first=lookup ? find(Command::SurfaceLookup) : resolve;
                        const auto lastInput=find(tile ? Command::MediumTransport : Command::SurfaceCapture);
                        const auto prior=deformation && !software ? Access::ComputeReadWrite : Access::StorageRead;
                        const auto state=lookup ? Access::ComputeReadWrite : Access::ComputeWrite;
                        require(lastInput<first && outgoing(*first,prior,state),
                                "Surface bounce overwrites a live motion list or starts before capture");
                        if (lookup)
                            require(first+1==resolve && first->name=="cosmic.surfaceLookup" &&
                                    outgoing(*resolve,state,Access::ComputeReadWrite),
                                    "Pending samples are not visible to the second surface pass");
                        const auto shade=find(filter ? Command::Gather : Command::Lighting);
                        require(resolve<shade && shade!=steps.end() && outgoing(*shade,state,Access::StorageRead),
                                "Lighting reads unresolved surface samples");
                    }
}

void gatherPrograms() {
    using cosmic::vk::GatherProgram;
    // Opaque test tokens only. These handles never reach a Vulkan function.
    const auto first=std::bit_cast<VkPipeline>(uint64_t{1});
    const auto complete=std::bit_cast<VkPipeline>(uint64_t{2});
    GatherProgram custom,standard,absent;
    {
        std::array code{3u,7u,9u};
        custom.initial(code,false)=first;
        standard.initial(code,true)=first;
        code.fill(0);
    }
    unsigned builds=0;
    const auto compile=[&](VkPipeline& output,std::span<const uint32_t> code) {
        ++builds;
        require(std::ranges::equal(code,std::array{3u,7u,9u}),"Gather retained a borrowed shader span");
        output=complete;
    };
    custom.prepare(true,compile);
    absent.prepare(true,compile);
    require(!builds && !absent && custom.select(false)==first && custom.select(true)==first,
            "A custom or missing shader compiled a redundant gather pipeline");
    bool rejected=false;
    try { (void)standard.select(true); }
    catch (const std::logic_error&) { rejected=true; }
    require(rejected,"Gather silently selected an incomplete material profile");
    try {
        standard.prepare(true,[](VkPipeline&,auto) { throw std::runtime_error("Compilation refused"); });
    } catch (const std::runtime_error&) {}
    require(standard.select(false)==first,"Refused expansion lost an in-flight gather program");
    standard.prepare(true,compile);
    standard.compiled();
    standard.prepare(true,compile);
    require(builds==1 && standard.select(true)==complete && standard.select(false)==first,
            "Switching cameras lost or recompiled an existing gather program");

    // A wet camera can first appear after the startup shader bytes are
    // gone, including after a different camera needed the full materials.
    for (bool masked:{false,true}) for (bool fullFirst:{false,true}) {
        GatherProgram film;
        {
            std::array code{3u,7u,9u};
            film.defer(code,masked);
            code.fill(0);
        }
        require(!film,"A deferred gather already has a pipeline");
        builds=0;
        for (bool full:{fullFirst,!fullFirst,fullFirst,!fullFirst}) {
            const auto expected=masked && full ? complete : first;
            film.prepare(full,[&](VkPipeline& output,auto code) {
                compile(output,code);
                output=expected;
            });
            film.compiled();
            require(film && film.select(full)==expected,"A wet camera selected the wrong material profile");
        }
        require(builds==(masked ? 2u : 1u),"Wet camera toggles rebuilt an existing gather program");
    }
}

void transportMaterials() {
    using namespace cosmic;
    using vk::NativeMaterialFeatures;
    SceneMaterial solid{{0,0,0,0}};
    SceneMaterial alpha{{1,7,0,0},false,true};
    alpha.sourceAlpha=true;
    alpha.frontOnly=true;
    SceneMaterial decal{{2,3,0,0},false,true};
    decal.decal=true;
    RenderScene scene({}, {}, {solid,alpha,decal});
    auto textures=std::make_shared<NativeTextures>();
    textures->layers.resize(3);
    auto& receiver=textures->layers[0];
    receiver.active=true;
    receiver.images[0]=1;
    receiver.factors.physical.mask=MaterialOptics::anisotropyBit;
    auto& overlay=textures->layers[1];
    overlay.active=true;
    overlay.images[1]=2;
    overlay.motion.active=overlay.motion.coat=true;
    overlay.factors.physical.mask=MaterialOptics::anisotropyBit | MaterialOptics::retroreflectionBit;
    overlay.factors.transforms.emplace_back();
    overlay.expressions.steps={{1,TextureStep::primary},{1,TextureStep::sample},{1,TextureStep::firstBlend}};
    textures->layers[2].active=true;
    textures->layers[2].images[3]=3;
    NativeMaterialFeatures all;
    for (const auto& layer:textures->layers) all.include(layer);
    require(all.active && all.clearcoat && all.maps==(11u | (MaterialOptics::anisotropyBit<<15) | (3u<<22)) &&
            all.additional==(MaterialOptics::retroreflectionBit | (1u<<16)),
            "Full material mask lost an animated layer, map or expression");

    Geometry geometry{};
    geometry.nativeTextures=textures;
    vk::RenderProfile complete;
    complete.nativeMaps=all.maps;
    complete.additionalMaterialFeatures=all.additional;
    complete.nativeTextures=complete.clearcoatMaterials=true;
    complete.attributeFlags=16u|32u|128u|(1u<<22);
    RayShaders shaders{};
    vk::TransportMaterials selection;
    geometry.surfaceMaterials=Geometry::SurfaceMaterials::collect(scene.materials(),textures->layers.size());
    require(!selection.select(geometry,shaders,complete),"Custom shaders inherited a standard ray mask");
    shaders.surfaceMaterialMask=true;
    const auto selected=selection.select(geometry,shaders,complete);
    require(selected && selected->nativeMaps==1 && !selected->additionalMaterialFeatures &&
            selected->nativeTextures && selected->opaqueQueries && !selected->clearcoatMaterials &&
            selected->attributeFlags==(16u|32u|(1u<<22)) && selection.accepts(scene,{}),
            "Camera-only features expanded the transport pipeline");

    // Unknown directory capabilities must reach the full shader unchanged.
    const auto unsupported=[&](uint32_t vk::RenderProfile::*field,uint32_t mask) {
        auto extended=complete;
        extended.*field|=mask;
        vk::TransportMaterials probe;
        require(!probe.select(geometry,shaders,extended),"An unknown feature reached a narrowed shader");
    };
    for (unsigned bit=0;bit<32;++bit) {
        const auto mask=1u<<bit;
        if (bit==14 || bit>23) unsupported(&vk::RenderProfile::nativeMaps,mask);
        if ((bit<4 || bit>7) && bit!=22) unsupported(&vk::RenderProfile::attributeFlags,mask);
        if (bit!=9 && (bit<16 || bit>20)) unsupported(&vk::RenderProfile::additionalMaterialFeatures,mask);
    }

    // Precision is a directory-wide shader capability. Narrowing the
    // material subset must not lose linear sampling on receivers.
    textures->images.resize(3);
    auto& input=textures->images.front();
    input.wide=true;
    require(!vk::floatTextureFeatures(*textures),"Normalized input requested floating texture reads");
    input.floating=FloatTexture::Rgba16;
    auto floating=complete;
    floating.additionalMaterialFeatures|=vk::floatTextureFeatures(*textures);
    vk::TransportMaterials hdr;
    const auto mapped=hdr.select(geometry,shaders,floating);
    require(mapped && mapped->additionalMaterialFeatures==(1u<<20) && (mapped->attributeFlags&(1u<<22)) &&
            hdr.accepts(scene,{}),
            "Transport specialization dropped HDR decoding or retained unrelated operations");
    textures->images.clear();

    PointLight light{};
    light.projectionMaterial=1;
    require(!selection.accepts(scene,{&light,1}),"A projected overlay used an incomplete material shader");
    light.projectionMaterial=0;
    require(selection.accepts(scene,{&light,1}),"An unrelated projector disabled material specialization");
    light.emitterMaterial=2;
    require(!selection.accepts(scene,{&light,1}),"A light material bypassed the source mask");
    auto alternate=solid;
    alternate.parameters.x=1;
    RenderScene edited({}, {}, {solid,alpha,alternate});
    require(!selection.accepts(edited,{}) && selection.accepts(scene,{}),
            "Changing a catalog reused a stale source mask");
    alternate.parameters.x=0;
    alternate.frontOnly=true;
    RenderScene masked({}, {}, {alternate});
    require(!selection.accepts(masked,{}) && selection.accepts(scene,{}),
            "A later single-sided catalog incorrectly forced opaque rays");

    // A numeric patch can enable a lobe already in the full profile.
    // Its source, texture layout and scene identity all stay unchanged.
    receiver.factors.physical.surface[0]=.5f;
    selection.refresh(*textures);
    require(!selection.accepts(scene,{}),"An edited physical layer used the old specialization");
    receiver.factors.physical.surface[0]=0;
    selection.refresh(*textures);
    require(selection.accepts(scene,{}),"Restoring material factors did not restore eligibility");

    alternate.parameters.x=1;
    for (const auto& table : {std::array{alpha,decal,alternate},std::array{alternate,decal,alpha}}) {
        const auto usage=Geometry::SurfaceMaterials::collect(table,3);
        require(usage.sources.size()==3 && usage.sources[1] && usage.candidates && usage.singleSided,
                "A shared opaque material lost a camera source");
    }
    SceneMaterial pane{{1,1,-1.5f,-1},false,true};
    pane.pane=true;
    auto transmission=pane;
    transmission.pane=false;
    transmission.transmission=true;
    auto emitter=solid;
    emitter.parameters.x=1;
    emitter.emissive=true;
    for (const auto& material : {pane,transmission,emitter}) {
        const std::array table{alpha,solid,decal,material};
        geometry.surfaceMaterials=Geometry::SurfaceMaterials::collect(table,3);
        const auto mixed=selection.select(geometry,shaders,complete);
        require(mixed && mixed->clearcoatMaterials && mixed->additionalMaterialFeatures==all.additional &&
                mixed->nativeMaps==(all.maps&~8u),"A shared transport material lost native features");
    }
    geometry.surfaceMaterials={};
    require(!selection.select(geometry,shaders,complete),"Missing source information narrowed a shader");
}

void overlayBands() {
    using cosmic::vk::OverlayBands;
    constexpr uint32_t full = 0xffff0000u;
    const auto check = [](VkExtent2D extent, uint32_t region, uint32_t indices) {
        const auto plan = OverlayBands::plan(extent,region,indices);
        const auto floor = [](uint32_t n) { return n / 255u; };
        const auto ceil = [](uint32_t n) { return (n + 254u) / 255u; };
        const auto x0 = floor((region & 255u) * extent.width);
        const auto y0 = floor((region >> 8 & 255u) * extent.height);
        const auto x1 = ceil((region >> 16 & 255u) * extent.width);
        const auto y1 = ceil((region >> 24) * extent.height);
        uint32_t draws = 0, row = 0;
        plan.visit(extent,[&](VkRect2D scissor) {
            require(scissor.offset.x == 0 && scissor.extent.width == extent.width &&
                    scissor.offset.y == int32_t(row) && !(row & 1u) &&
                    scissor.extent.height > 0 && scissor.extent.height <= extent.height - row,
                    "Overlay split lost rows, duplicated pixels or split derivative quads");
            const auto start = std::max(row,y0);
            row += scissor.extent.height;
            const auto end = std::min(row,y1);
            if (start < end && x0 < x1)
                require(uint64_t(end - start) * (x1 - x0) <= std::max(OverlayBands::targetPixels,indices),
                        "Ordered overlay exceeded projected area budget");
            ++draws;
        });
        require(row == extent.height && bool(plan) == (draws > 1),
                "Ordered overlay did not cover the original viewport exactly");
        return draws;
    };
    for (auto extent : {VkExtent2D{1,1},{1,65536},{256,256},{257,256},{385,217},{1280,720},
                        {3841,2161},{8192,4320},{16384,16385},{32768,17}})
        for (auto region : {0u,full,0x81807f7eu,0xbfd7423fu,0xff800000u,0xfeff0080u})
            for (auto indices : {6u,65535u,131079u,1000002u}) check(extent,region,indices);
    require(check({1280,720},full,6) == 15 && check({257,256},full,6) == 2 &&
            check({256,256},full,6) == 1 && check({1280,720},full,921600) == 1 &&
            check({8192,4320},0x81807f7eu,6) == 1 && check({8192,4320},0,6) == 1,
            "Ordered overlay repeated small, off-screen or vertex-heavy packets");
}

void lightingPlans() {
    using cosmic::vk::RayQueue;
    // groupedCS indexes the retry and primary lists using the global
    // dispatch ID. Count workgroups independently of the host planner,
    // including odd final columns and the maximum live queue capacity.
    for (uint32_t pixels : {0u,1u,63u,64u,65u,16383u,16384u,16385u,65535u,65536u,65537u,
                            385u*217u,1280u*720u,2560u*1440u,RayQueue::capacity({8192,4320})}) {
        uint32_t next=0;
        RayQueue::gatherDispatches(pixels,[&](uint32_t y,uint32_t columns,uint32_t rows) {
            require(columns && columns<=256 && rows && columns*rows<=1024,"Unbounded gather dispatch");
            for (uint32_t r=0;r<rows;++r) {
                require((y+r)*256*64==next,"A gather token was skipped or repeated");
                next+=columns*64;
            }
        });
        require(next>=pixels && next-pixels<64,"Wrong gather token coverage");
    }
    static_assert(RayQueue::region({2560,1440}).width == 2560);
    static_assert(RayQueue::region({2560,1440}).height == 1440);
    static_assert(RayQueue::region({3105,1409}).height == 1344);
    static_assert(RayQueue::bytes({1,1}) == 32);
    static_assert(RayQueue::bytes({385,217}) == 24+8*385*217);
    static_assert(RayQueue::bytes({8192,4320}) == 24+16*2048*1024);
    for (uint32_t w : {1u,385u,2048u,2049u,2560u,4096u,16384u,16385u}) {
        for (uint32_t h : {1u,15u,16u,217u,1024u,1025u,1440u,4320u,65537u}) {
            const auto tile = RayQueue::region({w,h});
            require(RayQueue::bytes({w,h}) <= 32ull + 16ull*std::min(w,2048u)*std::min(h,1024u),
                    "Shared queue exceeded the two-slot memory budget");
            require(tile.width > 0 && tile.width <= (1u << 14),"Ray region exceeds packed x");
            require(tile.height > 0 && tile.height <= (1u << 16),"Ray region exceeds packed y");
            require((tile.width >= w || tile.width%16 == 0) && (tile.height >= h || tile.height%16 == 0),"Ray region shifts variance tile origins");
            require(std::min(w,tile.width)*std::min(h,tile.height) <= RayQueue::capacity({w,h}),"Ray region exceeds queue allocation");
        }
    }
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Vis = FrameGraph::Visibility;
    using Sun = FrameGraph::Sun;
    for (auto path : {RenderPath::Visibility, RenderPath::GBuffer}) {
        for (auto ao : {AmbientMode::Off, AmbientMode::Spatial, AmbientMode::Temporal}) {
            for (unsigned mode : {0,1,2}) {
                const bool split = mode != 0, grouped = mode == 2;
                FrameGraph g(Sun::Cached, false, Capture::Display, Vis::Indirect, path, ao,
                             {.rays=true, .cache=true, .filterLighting=true, .splitLighting=split, .grouped=grouped});
                for (uint32_t channel=0;channel<4;++channel) {
                    const auto first=cosmic::vk::scope(g.lightHistoryAccess(channel));
                    const bool classifier=grouped && (channel==0 || channel==3);
                    require(bool(first.stage&VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT)==classifier &&
                            (first.stage&VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT) &&
                            (first.access&VK_ACCESS_2_SHADER_SAMPLED_READ_BIT) &&
                            first.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            "First light history transition omitted a shader reader");
                }
                const auto& steps = g.plan().steps;
                auto gather = std::ranges::find_if(steps, [&](const Step& s) { return g.command(s) == Command::Gather; });
                require(gather != steps.end() && steps.end() - gather == 10 + int(split), "Incomplete lighting reconstruction");
                const auto write = grouped ? Access::StorageImageWrite : Access::ColorWrite;
                require(transition(*gather, Access::ComputeWrite, Access::StorageRead) &&
                        std::ranges::count(gather->barriers, write, &Barrier::after) == (split ? 2 : 3),
                        "Noisy signal outputs");
                const auto& resources = g.plan().resources;
                const auto index = size_t(gather-steps.begin());
                for (const char* name : {"Previous diffuse", "Previous geometry"}) {
                    const auto info = std::ranges::find(resources, name, &Lifetime::name);
                    require(info != resources.end() && info->imported && info->first == index &&
                            info->last == index+1+int(split) && info->finalState == Access::Sampled,
                            "Adaptive ray history missing from lighting graph");
                }
                if (split) {
                    const auto& direct = *++gather;
                    require(g.command(direct) == Command::DirectLight &&
                            std::ranges::count(direct.barriers, Access::ColorWrite, &Barrier::after) == 1,
                            "Direct light signal output");
                }
                const auto& temporal = *++gather;
                require(transition(temporal,write,Access::Sampled),"Missing indirect read barrier");
                require(g.command(temporal) == Command::ReprojectLight &&
                        std::ranges::count(temporal.barriers, Access::ColorWrite, &Barrier::after) == 4 &&
                        transition(temporal, Access::Sampled, Access::ColorWrite), "Incorrect lighting history");
                for (auto cmd : {Command::Blur1, Command::Blur2, Command::Blur4, Command::Blur8}) {
                    const auto& blur = *++gather;
                    require(g.command(blur) == cmd && transition(blur, Access::ColorWrite, Access::Sampled) &&
                            (cmd == Command::Blur1 || transition(blur, Access::Sampled, Access::ColorWrite)),
                            "Missing filter feedback barrier");
                }
                require(g.command(*++gather) == Command::Lighting &&
                        transition(*gather, Access::ColorWrite, Access::Sampled), "Reconstruction output not visible");
            }
        }
    }
}

void temporalReconstruction() {
    using AA = cosmic::vk::TemporalAA;
    using Capture = FrameGraph::Capture;
    using Command = FrameGraph::Command;
    using Vis = FrameGraph::Visibility;
    using Sun = FrameGraph::Sun;
    glm::vec2 mean(0);
    require(AA::sample(0) == glm::vec2(0), "Cut must start on pixel center");
    for (unsigned phase = 1; phase <= 16; ++phase) {
        const auto jitter = AA::sample(phase);
        mean += jitter;
        require(glm::all(glm::lessThan(glm::abs(jitter), glm::vec2(0.5f))) && AA::sample(phase+16) == jitter,
                "Invalid subpixel sampling cycle");
        const auto projection = AA::jitter(glm::mat4(1), jitter, {1920,1080});
        const auto shifted = projection * glm::vec4(0,0,0.5f,4);
        const auto displacement = glm::vec2(shifted) * glm::vec2(960,540) / shifted.w;
        require(glm::length(displacement-jitter) < 1e-5f && shifted.z == 0.5f && shifted.w == 4,
                "Projection jitter changed depth or depended on distance");
    }
    require(glm::length(mean) < 1e-5f, "Jitter cycle is biased");
    for (auto capture : {Capture::None, Capture::Display, Capture::Linear}) {
        for (bool rays : {false,true}) {
            FrameGraph g(Sun::Build, false, capture, Vis::Direct, RenderPath::Visibility, AmbientMode::Temporal,
                         {.rays=rays, .cache=rays, .filterLighting=rays, .temporalAA=true});
            const auto& steps = g.plan().steps;
            const auto resolve = std::ranges::find_if(steps, [&](const Step& s) { return g.command(s) == Command::Antialias; });
            require(resolve != steps.end() && transition(*resolve, Access::ColorWrite, Access::Sampled) &&
                    transition(*resolve, Access::Sampled, Access::ColorWrite), "Incorrect TAA history reuse");
            require(transition(*(resolve+1), Access::ColorWrite,
                    capture == Capture::Linear ? Access::CopySource : Access::Sampled), "Wrong reconstruction consumer");
        }
    }
}

void temporalUpscaling() {
    using AA = cosmic::vk::TemporalAA;
    using Capture = FrameGraph::Capture;
    using Command = FrameGraph::Command;
    using Vis = FrameGraph::Visibility;
    using Sun = FrameGraph::Sun;
    auto half = AA::rasterSize({1537,865},0.5f);
    auto tiny = AA::rasterSize({1,1},0.5f);
    auto native = AA::rasterSize({1937,1057},1.f);
    require(half.width == 769 && half.height == 433 && tiny.width == 1 && tiny.height == 1 &&
            native.width == 1937 && native.height == 1057, "Incorrect internal resolution");
    for (auto s : {0.f,0.499f,1.001f,std::numeric_limits<float>::quiet_NaN()})
        rejects("Render scale",[&] { (void)AA::rasterSize({1920,1080},s); });
    glm::vec2 mean{};
    std::array<unsigned,32> x{}, y{};
    std::array<unsigned,4> quadrants{};
    require(AA::sample(0,true) == glm::vec2(0), "Scale reset jitter");
    for (unsigned phase = 1; phase <= 32; ++phase) {
        const auto jitter = AA::sample(phase,true);
        require(glm::all(glm::lessThan(glm::abs(jitter),glm::vec2(0.5f))) && AA::sample(phase+32,true) == jitter,
                "Invalid temporal upscale jitter");
        ++x.at(unsigned(32*(jitter.x+0.5f)));
        ++y.at(unsigned(32*(jitter.y+0.5f)));
        if (phase <= 4) ++quadrants[unsigned(jitter.x > 0) + 2*unsigned(jitter.y > 0)];
        mean += jitter;
    }
    require(glm::length(mean) < 1e-5f && std::ranges::count(x,1u) == 32 &&
            std::ranges::count(y,1u) == 32 && std::ranges::count(quadrants,1u) == 4,
            "Upscale cycle lost subpixel coverage");
    rejects("Temporal scaling", [] { FrameGraph(Sun::Build,false,Capture::None,Vis::Direct,
        RenderPath::GBuffer,AmbientMode::Off,{.upscale=true}); });
    for (auto path : {RenderPath::Visibility, RenderPath::GBuffer}) {
        for (auto capture : {Capture::None,Capture::Display,Capture::Linear}) {
            for (bool full : {false,true}) {
                FrameGraph graph(Sun::Build,false,capture,Vis::Indirect,path,AmbientMode::Temporal,
                    {.rays=full, .cache=full, .filterLighting=full, .splitLighting=full, .temporalAA=true,
                     .upscale=true, .volumeTile=full ? 12u : 0u, .optics=full, .meter=full, .defocus=full, .motion=full});
                const auto& steps = graph.plan().steps;
                const auto resolve = std::ranges::find_if(steps,[&](const Step& s) { return graph.command(s)==Command::Antialias; });
                require(resolve != steps.end() && resolve->name == "cosmic.temporalScale" &&
                    std::ranges::count(resolve->barriers,Access::ColorWrite,&Barrier::after) == 2 &&
                    transition(*resolve,Access::Sampled,Access::ColorWrite), "Upscale color and confidence targets");
                require(transition(steps.back(),Access::ColorWrite,Access::Sampled),
                        "Confidence history must be visible to the next frame");
                if (full) require(graph.command(*(resolve+1)) == Command::PupilBounds,
                                  "Upscaling needs to precede pupil and shutter integration");
            }
        }
    }
}

void volumetricPlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    using cosmic::vk::Volumetrics;
    const auto write = cosmic::vk::scope(Access::StorageImageWrite);
    const auto read = cosmic::vk::scope(Access::ShaderSample);
    require(write.stage == VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT && write.layout == VK_IMAGE_LAYOUT_GENERAL &&
            write.access == VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT &&
            read.stage == (VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT) &&
            read.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "Compute image scope");
    require(cosmic::vk::scope(Access::Sampled).stage == VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            "Graphics-only queues cannot use compute barriers");
    rejects("Froxel", [] { FrameGraph(Sun::Build, false, Capture::None, Vis::Direct, RenderPath::Forward,
                                      AmbientMode::Off, {.volumeTile=12}); });
    rejects("Froxel", [] { FrameGraph(Sun::Absent, false, Capture::None, Vis::Direct, RenderPath::Visibility,
                                      AmbientMode::Off, {.rays=true, .pathTrace=true, .volumeTile=12}); });
    Volumetrics::validate({});
    rejects("Invalid fog", [] { Volumetrics::validate({.extinction = -1}); });
    rejects("Invalid fog", [] { Volumetrics::validate({.falloff = NAN}); });
    rejects("Invalid fog", [] { Volumetrics::validate({.radius = 0}); });
    rejects("Invalid fog", [] { Volumetrics::validate({.center = {0,0,NAN}}); });
    rejects("Invalid fog", [] { Volumetrics::validate({.albedo = {1,1,1.1f}}); });
    rejects("Invalid fog", [] { Volumetrics::validate({.anisotropy = 1}); });
    for (auto capture : {Capture::None, Capture::Display, Capture::Linear}) {
        for (auto sun : {Sun::Build, Sun::Cached}) for (bool aa : {false,true}) for (int mode : {0,1,2}) {
            FrameGraph g(sun, false, capture, Vis::Direct, RenderPath::Visibility, AmbientMode::Temporal,
                         {.rays=mode>0, .cache=mode==2, .filterLighting=mode==2, .temporalAA=aa, .volumeTile=12});
            const auto& steps = g.plan().steps;
            auto probes = std::ranges::find_if(steps, [&](const Step& s) { return g.command(s) == Command::MediumTransport; });
            require((probes != steps.end()) == (mode == 2), "Medium probe pass selection");
            if (mode == 2) {
                require(transition(*probes, Access::StorageRead, Access::ComputeReadWrite) &&
                        g.command(*(probes+1)) == Command::SurfaceTransport &&
                        transition(*(probes+1), Access::ComputeReadWrite, Access::StorageRead),
                        "Incorrect dependency for medium probes");
            }
            auto p = std::ranges::find_if(steps, [&](const Step& s) { return g.command(s) == Command::FogBounds; });
            require(p != steps.end() && steps.end() - p >= 5 &&
                    transition(*p, Access::ColorWrite, Access::ShaderSample) &&
                    transition(*p, Access::Undefined, Access::StorageImageWrite), "Fog column bounds");
            ++p;
            require(g.command(*p) == Command::Scatter &&
                    transition(*p, Access::StorageImageWrite, Access::ShaderSample) &&
                    transition(*p, Access::ShaderSample, Access::StorageImageWrite), "Scatter history dependency");
            ++p;
            require(g.command(*p) == Command::Integrate &&
                    transition(*p, Access::StorageImageWrite, Access::ShaderSample) &&
                    transition(*p, Access::ShaderSample, Access::StorageImageWrite), "Missing segment integration");
            ++p;
            require(g.command(*p) == Command::ApplyFog && transition(*p, Access::StorageImageWrite, Access::Sampled),
                    "In-scattering composition");
            ++p;
            require(g.command(*p) == (aa ? Command::Antialias :
                    capture == Capture::Linear ? Command::CaptureLinear : Command::Display), "Fog applied in wrong order");
        }
    }
}

void pickingPlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    for (auto capture : {Capture::None,Capture::Display,Capture::Linear}) {
        for (int i = 0; i < 5; ++i) {
            const bool pt = i >= 3;
            const auto render = i == 0 ? RenderPath::Forward : i == 1 ? RenderPath::GBuffer : RenderPath::Visibility;
            FrameGraph g(pt ? Sun::Absent : Sun::Build,i == 0,capture,pt ? Vis::Direct : Vis::Inspect,
                render,AmbientMode::Off,{.rays=pt,.pathTrace=pt,.temporalAA=i == 1,.upscale=i == 1,
                                         .software=i == 4,.deformation=true,.picking=true});
            const auto& steps = g.plan().steps;
            auto p = std::ranges::find_if(steps,[&](const Step& s) { return g.command(s) == Command::Pick; });
            require(p != steps.end() && p != steps.begin() && g.command(steps.front()) == Command::UploadPose,
                    "Pick must see this frame's deformed vertices");
            require(transition(*p,Access::Undefined,Access::DepthWrite) &&
                    transition(*p,Access::Undefined,Access::ColorWrite),"Missing selection attachment barriers");
            auto copy = std::ranges::find_if(steps,[&](const Step& s) { return g.command(s) == Command::CopyPick; });
            require(copy != steps.end() && copy > p && transition(*copy,Access::ColorWrite,Access::CopySource) &&
                    transition(*copy,Access::Undefined,Access::CopyDestination),"Missing pick transfer barriers");
            const auto results = std::ranges::count_if(steps.back().barriers,[](const auto& barrier) {
                return barrier.before == Access::CopyDestination && barrier.after == Access::HostRead;
            });
            require(results == 1+int(!pt)+int(capture != Capture::None),"Readback buffers need independent host barriers");
        }
    }
}

void cameraFrames() {
    using namespace cosmic;
    constexpr float aspect = 16.f/9.f;
    for (glm::vec3 up : {glm::vec3(0,1,0),glm::vec3(.74f,.91f,-.2f),glm::vec3(0,0,-1)}) {
        const auto center = glm::vec3(.1f,1.3f,-3.f);
        const auto eye = up.z == -1 ? center+glm::vec3(0,4,0) : glm::vec3(1,.2f,2);
        const CameraPose pose{eye,center,glm::radians(65.f),up};
        require(pose.valid(),"Expected a valid camera");
        CameraFrame camera(pose,aspect);
        require(glm::length(camera.ray({.5f,.5f})-glm::normalize(center-eye)) < 1e-5f,"Camera center ray");
        require(!camera.project(eye) && !camera.project(eye+2.f*(eye-center)) &&
                !camera.project(eye+camera.ray({.5f,.5f})*200.f),"Camera depth clipping");
        for (auto uv : {glm::vec2(.5f,.5f),glm::vec2(.015f,.91f),glm::vec2(1.1f,-.06f)})
            for (float depth : {.15f,1.1f,27.f,127.f}) {
                const auto point = camera.unproject({uv,depth});
                const auto screen = camera.project(point);
                require(screen && glm::length(screen->uv-uv) < 1e-5f && std::abs(screen->depth-depth) < .00006f,
                        "Camera projection round trip");
                require(glm::length(glm::normalize(point-eye)-camera.ray(uv)) < .00001f,"Camera ray and point");
                for (bool reverse : {true,false}) {
                    const auto clip = camera.viewProjection(reverse)*glm::vec4(point,1);
                    const auto image = .5f*(glm::vec2(clip)/clip.w+1.f);
                    require(glm::length(image-uv) < .00001f && clip.z > 0 && clip.z < clip.w,"Camera GPU projection");
                }
            }
        rejects("aspect",[&] { CameraFrame bad(pose,0); });
        rejects("height",[&] { CameraFrame bad(pose,aspect,-1); });
        rejects("height",[&] { CameraFrame bad(pose,aspect,std::numeric_limits<float>::quiet_NaN()); });
        CameraFrame parallel(pose,aspect,8);
        for (auto uv : {glm::vec2(.5f,.5f),glm::vec2(.015f,.91f),glm::vec2(1.1f,-.06f)}) {
            require(glm::length(parallel.ray(uv)-parallel.ray({.5f,.5f})) < 1e-6f,"Parallel orthographic rays");
            for (float depth : {.15f,1.1f,27.f,127.f}) {
                const auto point = parallel.unproject({uv,depth});
                const auto screen = parallel.project(point);
                require(screen && glm::length(screen->uv-uv) < 1e-5f && std::abs(screen->depth-depth) < .00006f,
                        "Orthographic projection round trip");
                for (bool reverse : {true,false}) {
                    const auto clip = parallel.viewProjection(reverse)*glm::vec4(point,1);
                    require(glm::length(.5f*(glm::vec2(clip)+1.f)-uv) < 1e-5f && clip.w == 1 &&
                            clip.z > 0 && clip.z < 1,"Orthographic GPU projection");
                }
            }
        }
        rejects("depth",[&] { camera.unproject({{0,0},-1}); });
        rejects("coordinate",[&] { camera.ray({0,std::numeric_limits<float>::quiet_NaN()}); });
    }
    CameraPose distant{{0,0,0},{0,0,-1},glm::radians(65.f),{0,1,0},{.002f,3000,0,1.8f}};
    CameraFrame wide(distant,.75f);
    require(!wide.project({0,0,-.001f}) && wide.project({0,0,-.004f}) &&
            wide.project({0,0,-2700}) && !wide.project({0,0,-3100}),"Authored camera depth interval");
    distant.projection={0,3000,4,1.8f};
    CameraFrame parallel(distant,.75f);
    require(parallel.orthographic() && parallel.project({0,0,0}) &&
            glm::length(parallel.unproject({{1,.5f},2500})-glm::vec3(3.6f,0,-2500))<.001f,
            "Parallel camera did not retain the authored horizontal span");
    distant.projection.nearClip=distant.projection.farClip;
    rejects("projection",[&] { CameraFrame bad(distant,aspect); });
    CameraPose invalid{{0,1,0},{0,0,0},1};
    rejects("pose",[&] { CameraFrame bad(invalid,aspect); });
    invalid.up = {0,0,-1};
    invalid.eye = invalid.target;
    rejects("pose",[&] { CameraFrame bad(invalid,aspect); });
    invalid.eye = {0,1,0};
    invalid.verticalFovRadians = 1e-35f;
    rejects("pose",[&] { CameraFrame bad(invalid,aspect); });
    invalid.verticalFovRadians = std::numeric_limits<float>::infinity();
    rejects("pose",[&] { CameraFrame bad(invalid,aspect); });
}

void shutterPlans() {
    using namespace cosmic::vk;
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    const VkExtent2D extent{513,257};
    const auto aspect = float(extent.width)/extent.height;
    cosmic::View view{{1,2,-4},{0,1.9f,2},1.15f,0};
    cosmic::View before{{0.98f,1.98f,-4.04f},{0.5f,1.75f,2},1.09f,0};
    view.up = glm::normalize(glm::vec3(.65f,1,-.1f));
    before.up = glm::normalize(glm::vec3(-.2f,1,.05f));
    view.shutter.fraction = 0.6f;
    for (bool deferred : {false,true}) {
        auto old = cosmic::visibility::camera(before,aspect,deferred);
        const auto matrix = ExposureMotion::reproject(view,extent,old);
        const auto inverse = glm::inverse(cosmic::visibility::camera(view,aspect,deferred));
        for (auto z : {0.003f,0.3f,0.95f}) {
            const glm::vec4 clip{0.4f,-0.55f,z,1};
            const auto world = inverse*clip;
            const auto expected = old*world;
            const auto actual = matrix*glm::vec4(clip.x,clip.y,1,world.w);
            require(glm::length(glm::vec2(expected)/expected.w-glm::vec2(actual)/actual.w) < 0.00015f,
                    "Unjittered shutter reprojection");
        }
        auto cut = ExposureMotion::prepare(view,extent,deferred,false,old,before.eye,0);
        require(cut.fraction == 0,"Invalid history left a shutter trail");
        for (uint32_t phase : {1u,2u,8u,16u,17u,34u}) {
            auto jitter = TemporalAA::sample(phase-1);
            auto sampled = TemporalAA::jitter(old,jitter,extent);
            auto prior = ExposureMotion::prepare(view,extent,deferred,true,sampled,before.eye,phase);
            require(prior.fromGeometry == deferred && prior.fraction == view.shutter.fraction &&
                    prior.jitterDelta == TemporalAA::sample(phase)-jitter,"Duplicate camera jitter in shutter");
            for (int i = 0; i < 4; ++i)
                require(glm::length(prior.previous[i]-old[i]) < 0.000001f,"Shutter pose includes camera jitter");
        }
    }
    view.shutter.previous = before.camera();
    auto exposure = ExposureMotion::prepare(view,extent,true,false,glm::mat4(1),{},0);
    require(exposure.previous == cosmic::visibility::camera(before,aspect,true) &&
            exposure.eye == before.eye && !exposure.fromGeometry && exposure.fraction > 0,"Fixed motion pose");
    rejects("pose",[&] {
        view.shutter.previous->eye = before.target;
        ExposureMotion::prepare(view,extent,false,false,glm::mat4(1),{},1);
    });
    rejects("fraction",[&] {
        view.shutter.fraction = 1.1f;
        ExposureMotion::prepare(view,extent,false,false,glm::mat4(1),{},0);
    });
    rejects("shutter",[] {
        FrameGraph(Sun::Absent,false,Capture::None,Vis::Direct,RenderPath::Visibility,AmbientMode::Off,
                   {.rays=true,.pathTrace=true,.motion=true});
    });

    for (auto path : {RenderPath::Forward, RenderPath::GBuffer, RenderPath::Visibility}) {
        for (auto capture : {Capture::None,Capture::Display,Capture::Linear}) {
            for (int mode : {0,1,2}) {
                const bool deferred = path != RenderPath::Forward;
                FrameGraph graph(Sun::Build,!deferred,capture,Vis::Direct,path,AmbientMode::Off,
                    {.temporalAA=deferred,.optics=mode>0,.captureLens=mode==2,.meter=mode==2,
                     .defocus=mode>0,.motion=true});
                const auto& steps = graph.plan().steps;
                auto it = std::ranges::find_if(steps,[&](const Step& s) {
                    return graph.command(s) == Command::MotionBounds;
                });
                require(it != steps.end() && it != steps.begin() && steps.end()-it > 3,"Shutter passes missing");
                require(graph.command(it[-1]) == (mode > 0 ? Command::PupilResolve :
                        deferred ? Command::Antialias : Command::Scene),"Wrong shutter input");
                require(transition(it[0],Access::ColorWrite,Access::Sampled) &&
                        graph.command(it[1]) == Command::MotionDilate && graph.command(it[2]) == Command::MotionResolve &&
                        transition(it[1],Access::ColorWrite,Access::Sampled) &&
                        transition(it[2],Access::ColorWrite,Access::Sampled),"Shutter ordering and transitions");
                if (capture == Capture::Linear && mode != 2)
                    require(graph.command(it[3]) == Command::CaptureLinear &&
                            transition(it[3],Access::ColorWrite,Access::CopySource),"Shutter readback");
            }
        }
    }
}

void defocusPlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    rejects("aperture", [] {
        FrameGraph(Sun::Absent,false,Capture::None,Vis::Direct,RenderPath::Visibility,AmbientMode::Off,
                   {.rays=true,.pathTrace=true,.defocus=true});
    });
    require(cosmic::vk::scope(Access::RasterSample).stage & VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
            "Pupil source not visible to vertex shader");
    for (auto path : {RenderPath::Forward, RenderPath::GBuffer, RenderPath::Visibility}) {
        for (auto capture : {Capture::None,Capture::Display,Capture::Linear}) {
            for (int mode : {0,1,2}) {
                const bool deferred = path != RenderPath::Forward;
                FrameGraph graph(Sun::Build,!deferred,capture,Vis::Direct,path,AmbientMode::Off,
                    {.temporalAA=deferred,.volumeTile=deferred ? 8u : 0u,.optics=mode>0,
                     .captureLens=mode==2,.meter=mode==2,.defocus=true});
                const auto& steps = graph.plan().steps;
                auto first = std::ranges::find_if(steps,[&](const Step& s) {
                    return graph.command(s) == Command::PupilNear;
                });
                require(first != steps.end() && steps.end()-first > 3,"Defocus passes missing");
                require(transition(first[0],Access::ColorWrite,Access::RasterSample) &&
                        transition(first[0],Access::Undefined,Access::ColorWrite),"Missing pupil input");
                require(first != steps.begin() && graph.command(first[-1]) == Command::PupilBounds &&
                        transition(first[-1],Access::ColorWrite,Access::RasterSample),"Pupil range source");
                if (deferred)
                    require(first - steps.begin() >= 2 && graph.command(first[-2]) == Command::Antialias,
                            "Defocus must read the reconstructed pinhole frame");
                require(graph.command(first[1]) == Command::PupilFar &&
                        transition(first[1],Access::Undefined,Access::ColorWrite),"Missing background bokeh");
                require(graph.command(first[2]) == Command::PupilResolve &&
                        std::ranges::count_if(first[2].barriers,[](const auto& barrier) {
                            return barrier.before == Access::ColorWrite && barrier.after == Access::Sampled;
                        }) == 2,"Both layers required for aperture composition");
                if (capture == Capture::Linear && mode != 2)
                    require(graph.command(first[3]) == Command::CaptureLinear &&
                            transition(first[3],Access::ColorWrite,Access::CopySource),"Wrong defocus EXR source");
                if (mode == 2) {
                    auto meter = std::ranges::find_if(first+3,steps.end(),[&](const Step& s) {
                        return graph.command(s) == Command::Meter;
                    });
                    require(meter != steps.end() && transition(*meter,Access::ColorWrite,Access::ShaderSample),
                            "Meter did not see reconstructed defocus");
                }
            }
        }
    }
}

void opticalPlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    using cosmic::vk::Optics;
    using cosmic::vk::OpticalTargets;

    Optics::validate({});
    rejects("Lens", [] { Optics::validate({.bloom = 1.01f}); });
    rejects("Lens", [] { Optics::validate({.bloomAngle = 0}); });
    rejects("Lens", [] { Optics::validate({.sharpness = NAN}); });
    rejects("Lens", [] { Optics::validate({.whiteBalance = 1000}); });
    rejects("Lens", [] { Optics::validate({.tint = -1.5f}); });
    const glm::vec3 white(1);
    auto warm = Optics::balance({.whiteBalance = 9600.f}) * white;
    auto cool = Optics::balance({.whiteBalance = 3500.f}) * white;
    require(Optics::balance({}) == glm::mat3(1) && warm.r > warm.b && cool.r < cool.b,
            "Incorrect chromatic adaptation");
    for (float radius : {0.01f, 0.1f, 0.5f, 2.f, 8.f, 25.f, 80.f}) {
        float residual = 1, total = 0;
        for (uint32_t i = 0; i + 1 < OpticalTargets::levels; ++i) {
            float weight = Optics::coarseWeight(i, radius);
            require(weight >= 0 && weight <= 1, "Invalid glare weight");
            total += residual * (1 - weight);
            residual *= weight;
        }
        require(std::abs(total + residual - 1) < 1e-6f, "Glare kernel adds light");
    }
    rejects("Lens capture", [] {
        FrameGraph(Sun::Absent, false, Capture::Linear, Vis::Direct, RenderPath::Forward, AmbientMode::Off,
                   {.captureLens=true});
    });
    for (auto capture : {Capture::None, Capture::Display, Capture::Linear}) {
        for (bool lens : {false,true}) for (int path : {0,1,2}) {
            FrameGraph g(path == 1 ? Sun::Build : Sun::Absent, false, capture, Vis::Direct,
                         path == 0 ? RenderPath::Forward : RenderPath::Visibility, AmbientMode::Off,
                         {.rays=path==2, .pathTrace=path==2, .temporalAA=path==1, .optics=true, .captureLens=lens});
            const auto& steps = g.plan().steps;
            auto p = std::ranges::find_if(steps, [&](const Step& s) { return g.command(s) == Command::Optical; });
            require(p != steps.end() && steps.end() - p >= OpticalTargets::passes + 2, "Incomplete optical chain");
            require(transition(*p, capture == Capture::Linear && !lens ? Access::CopySource : Access::ColorWrite,
                               Access::Sampled), "Wrong first lens input");
            for (uint32_t i = 0; i < OpticalTargets::passes; ++i, ++p) {
                require(g.command(*p) == Command::Optical && g.opticalIndex(*p) == i &&
                        transition(*p, Access::Undefined, Access::ColorWrite), "Broken lens allocation");
                if (i) require(transition(*p, Access::ColorWrite, Access::Sampled), "Unfinished bloom level");
            }
            if (lens && capture == Capture::Linear) {
                require(g.command(*p) == Command::CaptureLinear &&
                        transition(*p, Access::ColorWrite, Access::CopySource), "Wrong optical capture point");
                ++p;
            }
            require(g.command(*p) == Command::Display &&
                    transition(*p, lens && capture == Capture::Linear ? Access::CopySource : Access::ColorWrite,
                               Access::Sampled), "Display used unprocessed scene");
        }
    }
}

void localExposurePlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    using cosmic::vk::ExposureGridTargets;
    using cosmic::vk::Optics;

    rejects("Local exposure requires optics", [] {
        FrameGraph(Sun::Absent,false,Capture::None,Vis::Direct,RenderPath::Forward,AmbientMode::Off,
                   {.localExposure=true});
    });
    rejects("Lens", [] { Optics::validate({.localExposure=NAN}); });
    rejects("Lens", [] { Optics::validate({.highlightContrast=-0.01f}); });
    rejects("Lens", [] { Optics::validate({.shadowContrast=1.1f}); });
    require(ExposureGridTargets::cellSize({385,217},256) == 8 &&
            ExposureGridTargets::cellSize({2560,1440},2048) == 40 &&
            ExposureGridTargets::cellSize({8192,128},256) == 32 &&
            ExposureGridTargets::cellSize({8192,4320},2048) == 64, "Incorrect exposure volume dimensions");
    rejects("Exposure grid exceeds", [] { ExposureGridTargets::cellSize({16385,720},256); });

    for (bool meter : {false,true}) for (bool lens : {false,true}) {
        for (int path : {0,1,2,3}) {
            FrameGraph g(path == 1 ? Sun::Build : Sun::Absent, false, Capture::Linear, Vis::Direct,
                         path == 0 ? RenderPath::Forward : RenderPath::Visibility, AmbientMode::Off,
                         {.rays=path>=2,.pathTrace=path>=2,.temporalAA=path==1,.upscale=path==1,
                          .optics=true,.captureLens=lens,.meter=meter,.software=path==3,
                          .defocus=path==1,.motion=path==1,.localExposure=true});
            const auto& steps = g.plan().steps;
            auto p = std::ranges::find_if(steps,[&](auto& step) { return g.command(step) == Command::ExposureGrid; });
            require(p != steps.end() && steps.end()-p >= ExposureGridTargets::passes, "Missing local exposure");
            const auto prior = !lens ? Access::CopySource : path == 3 ? Access::StorageImageWrite : Access::ColorWrite;
            if (!meter) require(transition(*p, prior, Access::ShaderSample), "Exposure grid missing source");
            for (uint32_t i = 0; i < ExposureGridTargets::passes; ++i, ++p) {
                require(g.command(*p) == Command::ExposureGrid && g.gridIndex(*p) == i &&
                        transition(*p,Access::Undefined,Access::StorageImageWrite), "Unallocated exposure grid");
                if (i) require(transition(*p,Access::StorageImageWrite,Access::ShaderSample), "Grid blur hazard");
            }
            auto resolve = std::ranges::find_if(steps, [](auto& step) { return step.name == "cosmic.lens"; });
            require(resolve >= p && resolve != steps.end() &&
                    transition(*resolve,Access::StorageImageWrite,Access::Sampled), "Bilateral grid missing from lens");
        }
    }
}

void meteringPlans() {
    using Command = FrameGraph::Command;
    using Capture = FrameGraph::Capture;
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    using cosmic::vk::Metering;
    Metering::validate({}, 0);
    rejects("Invalid metering", [] { Metering::validate({.minEV = 12, .maxEV = 2}, 1); });
    rejects("Invalid metering", [] { Metering::validate({.lowPercentile = 0.9f}, 1); });
    rejects("Invalid metering", [] { Metering::validate({.key = 0}, 1); });
    rejects("Invalid metering", [] { Metering::validate({.speedDown = -1}, 1); });
    rejects("Invalid metering", [] { Metering::validate({}, NAN); });
    rejects("Metering requires optics", [] {
        FrameGraph(Sun::Absent, false, Capture::None, Vis::Direct, RenderPath::Forward, AmbientMode::Off, {.meter=true});
    });
    for (auto capture : {Capture::None, Capture::Display, Capture::Linear}) {
        for (bool lens : {false,true}) for (bool path : {false,true}) {
            FrameGraph g(path ? Sun::Absent : Sun::Build, false, capture, Vis::Direct, RenderPath::Visibility,
                         AmbientMode::Off, {.rays=true, .pathTrace=path, .temporalAA=!path,
                                            .optics=true, .captureLens=lens, .meter=true});
            const auto& steps = g.plan().steps;
            auto p = std::ranges::find_if(steps, [&](const Step& s) { return g.command(s) == Command::ResetMeter; });
            require(p != steps.end() && steps.end() - p >= 4 &&
                    transition(*p, Access::Undefined, Access::ComputeWrite), "Histogram not initialized");
            ++p;
            require(g.command(*p) == Command::Meter && transition(*p, Access::ComputeWrite, Access::ComputeReadWrite) &&
                    transition(*p, capture == Capture::Linear && !lens ? Access::CopySource : Access::ColorWrite,
                               Access::ShaderSample), "Missing luminance histogram inputs");
            ++p;
            require(g.command(*p) == Command::Adapt && transition(*p, Access::ComputeReadWrite, Access::StorageRead) &&
                    transition(*p, Access::StorageRead, Access::ComputeWrite), "Invalid exposure history");
            auto resolve = std::ranges::find_if(steps, [](auto& step) { return step.name == "cosmic.lens"; });
            require(resolve != steps.end() && transition(*resolve, Access::ComputeWrite, Access::StorageRead),
                    "Lens used unfinished metering");
            require(transition(steps.back(), Access::StorageRead, Access::HostRead) == (capture != Capture::None),
                    "Unexpected exposure readback");
        }
    }
}

void framePlans() {
    using Sun = FrameGraph::Sun;
    using Vis = FrameGraph::Visibility;
    const auto depth = cosmic::vk::scope(Access::DepthReadSampled);
    require(depth.layout == cosmic::vk::readOnlyDepth &&
            depth.access == (VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT) &&
            (depth.stage & VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT), "Sampled depth scope");
    require(cosmic::vk::levelCount({1, 1}) == 1 && cosmic::vk::levelCount({1, 15}) == 4 &&
            cosmic::vk::levelCount({1280, 719}) == 11, "Pyramid level count");
    rejects("deferred", [] { FrameGraph(Sun::Build, false, FrameGraph::Capture::None, Vis::Direct, RenderPath::Forward, AmbientMode::Spatial); });
    rejects("single-sample", [] { FrameGraph(Sun::Build, true, FrameGraph::Capture::None, Vis::Direct, RenderPath::Visibility); });
    rejects("Traced sunlight", [] { FrameGraph(Sun::Traced,false,FrameGraph::Capture::None,Vis::Direct,
                                               RenderPath::GBuffer,AmbientMode::Off); });
    rejects("Traced sunlight", [] { FrameGraph(Sun::Traced,false,FrameGraph::Capture::None,Vis::Direct,
                                               RenderPath::Forward,AmbientMode::Off,{.rays=true}); });
    rejects("raster shadows", [] { FrameGraph(Sun::Traced,false,FrameGraph::Capture::None,Vis::Direct,
                                               RenderPath::GBuffer,AmbientMode::Off,{.rays=true,.voxelLighting=true}); });
    rejects("mutually exclusive", [] { FrameGraph(Sun::Build,false,FrameGraph::Capture::None,Vis::Direct,
        RenderPath::GBuffer,AmbientMode::Off,{.rays=true,.cache=true,.voxelLighting=true}); });
    for (auto [path,rays] : {std::pair{RenderPath::Forward,false},std::pair{RenderPath::Visibility,false},
                            std::pair{RenderPath::GBuffer,false},std::pair{RenderPath::Visibility,true},
                            std::pair{RenderPath::GBuffer,true}}) {
        for (auto sun : {Sun::Build,Sun::Refresh,Sun::Cached,Sun::Relight}) {
            FrameGraph g(sun,false,FrameGraph::Capture::Display,Vis::Direct,path,AmbientMode::Off,
                         {.rays=rays,.voxelLighting=true});
            const auto& steps = g.plan().steps;
            auto find = [&](auto command) {
                return std::ranges::find_if(steps,[&](const auto& step){ return g.command(step)==command; });
            };
            const auto update = find(FrameGraph::Command::Voxelize);
            const auto integrate = find(FrameGraph::Command::VoxelLighting);
            require((update != steps.end()) == (sun == Sun::Build || sun == Sun::Refresh) &&
                    (integrate != steps.end()) == (sun != Sun::Cached),"Incorrect voxel refresh cadence");
            if (sun == Sun::Cached) continue;
            const auto light = find(path == RenderPath::Forward ? FrameGraph::Command::Scene : FrameGraph::Command::Lighting);
            if (rays) require(find(FrameGraph::Command::RayScene) < light,"Volume lighting lost ray visibility");
            if (sun == Sun::Relight) {
                require(find(FrameGraph::Command::Shadow) == steps.end() && integrate < light && light != steps.end() &&
                        transition(*integrate,Access::StorageRead,Access::ComputeReadWrite) &&
                        transition(*light,Access::ComputeReadWrite,Access::StorageRead),
                        "A stationary pose must reuse geometry and depth when settling");
                continue;
            }
            require(find(FrameGraph::Command::Shadow) < update && update < integrate && integrate < light && light != steps.end() &&
                    transition(*integrate,Access::DepthWrite,Access::ShaderSample) &&
                    transition(*update,Access::StorageRead,Access::ComputeReadWrite) &&
                    transition(*integrate,Access::ComputeReadWrite,Access::ComputeReadWrite) &&
                    transition(*light,Access::ComputeReadWrite,Access::StorageRead),
                    "Voxel irradiance was not ordered between shadow and lighting");
        }
    }
    for (auto path : {RenderPath::Visibility, RenderPath::GBuffer})
        for (auto mode : {Vis::Direct, Vis::Indirect, Vis::Inspect})
            for (auto ao : {AmbientMode::Off, AmbientMode::Spatial, AmbientMode::Temporal})
                for (bool capture : {false,true})
                    for (bool clearcoat : {false,true})
                        for (bool optical : {false,true})
                            framePlan(Sun::Traced,false,capture,mode,path,ao,true,clearcoat,optical);
    for (auto sun : {Sun::Absent, Sun::Build, Sun::Cached, Sun::Refresh}) {
        for (bool msaa : {false, true}) {
            for (bool capture : {false, true}) {
                framePlan(sun, msaa, capture, Vis::Direct);
                if (sun != Sun::Absent) {
                    framePlan(sun, msaa, capture, Vis::Indirect);
                    framePlan(sun, msaa, capture, Vis::Inspect);
                    if (!msaa) {
                        for (auto path : {RenderPath::Visibility, RenderPath::GBuffer})
                            for (auto mode : {Vis::Direct, Vis::Indirect, Vis::Inspect})
                                for (auto ao : {AmbientMode::Off, AmbientMode::Spatial, AmbientMode::Temporal})
                                    for (bool trace : {false, true})
                                        for (bool clearcoat : {false,true})
                                            framePlan(sun, false, capture, mode, path, ao, trace,clearcoat);
                    }
                }
            }
        }
    }
}
} // namespace

#ifdef COSMIC_TEST_SAMPLE_DAYLIGHT
void checkSunClock();
#endif
void checkSurfaceRefresh();
void checkDeformation();
void checkSkinning();
void checkFaults();

int main() {
    try {
        workerLifetime();
        rayBuildList();
        rayPartitions();
        passTimestamps();
        lightingTimestamps();
        pipelineBuilds();
#ifdef COSMIC_TEST_SAMPLE_DAYLIGHT
        checkSunClock();
#endif
        checkSurfaceRefresh();
        checkDeformation();
        checkSkinning();
        checkFaults();
        storagePlanning();
        pipelineFiles();
        scheduling();
        versionOrdering();
        invalidGraphs();
        presentationRecovery();
        presentation();
        indirectBarrier();
        inPlaceCompute();
        framePlans();
        transferPlans();
        particlePlans();
        texturePlans();
        viewportPlans();
        sharedLightingPlans();
        posePlans();
        referencePlans();
        softwarePlans();
        skyPlans();
        surfacePlans();
        surfaceLookupPlans();
        gatherPrograms();
        transportMaterials();
        overlayBands();
        lightingPlans();
        temporalReconstruction();
        temporalUpscaling();
        volumetricPlans();
        cameraFrames();
        pickingPlans();
        shutterPlans();
        defocusPlans();
        opticalPlans();
        meteringPlans();
        localExposurePlans();
        std::cout << "Graph validation, lifetimes, dependencies and Vulkan frame plans with optional clearcoat passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Graph test failed: " << error.what() << '\n';
        return 1;
    }
}
