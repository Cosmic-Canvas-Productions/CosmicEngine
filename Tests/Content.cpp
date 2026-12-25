#include "ContentFixture.hpp"
#include <Content/LevelAssets.hpp>

#include <Core/Diagnostics.hpp>
#include <Scene/Session.hpp>
#include <Platform/PublishFile.hpp>
#include <Platform/FilePath.h>

#include <cmath>
#include <cstring>
#include <future>
#include <iostream>

namespace {
using namespace content_test;

void checkGeometry(const cc::Library& lib) {
    check(lib.meshes().size() == 1 && lib.materials().size() == 2 && !lib.mesh(0) && !lib.material(3),
          "Wrong imported resources");
    const auto& m = *lib.meshes()[0].data;
    const auto& bounds = lib.meshes()[0].bounds;
    check(bounds.lower == glm::vec3(-1,-1,0) && bounds.upper == glm::vec3(1,1,0),
          "Incorrect bounds for indexed vertices");
    check(lib.meshes()[0].cookedBytes()+2*1024*2+lib.material(1)->data->native.bytes()+
          lib.material(2)->data->native.bytes() == lib.stats().cookedBytes,
          "Wrong mesh or pixel byte counts");
    check(m.vertices.size() == 6 && m.indices.size() == 6 && m.sections.size() == 2 &&
          m.sections[0].firstIndex == 0 && m.sections[1].firstIndex == 3 && m.sections[1].indexCount == 3,
          "Incorrect primitive layout");
    check(m.vertices[0].uv == glm::vec2(0,1) && m.vertices[3].uv == glm::vec2(1,0) &&
          m.vertices[4].position == glm::vec3(-1,1,0) && m.vertices[5].normal == glm::vec3(0,0,1),
          "Incorrect interleaved corner data");
}

void importModel() {
    Fixture f;
    auto first = f.create();
    checkGeometry(*first);
    check(first->stats().chartsBaked == 1 && first->stats().chartBytes && first->stats().chartScratchPeak &&
          first->mesh(1)->charts && first->mesh(1)->charts->texels,"No mesh-local lighting charts");
    check(first->stats().imagesDecoded == 3 && first->stats().imageScratchPeak &&
          first->files().size() == 4 && first->warnings().empty(),
          "Missing source files or material images");
    uint64_t bytesRead{};
    for (auto& file : first->files().subspan(1)) {
        bytesRead += file.size;
        const auto staged = f.directory/cosmic::pathFromUtf8(file.path);
        check(read(staged) == read(f.root/staged.filename()),"Importer staged different source bytes");
    }
    check(bytesRead == first->stats().bytesRead,"Project creation reread its sources");
    check(first->mesh(1)->origin.files.size() == 2 && first->material(1)->origin.files.size() == 2 &&
          first->material(2)->origin.files.size() == 1,"Wrong resource dependencies");
    check(std::ranges::equal(first->sourceUsers(0),std::array{0u,1u,2u}) &&
          std::ranges::equal(first->sourceUsers(first->mesh(1)->origin.files.back()),std::array{0u}) &&
          std::ranges::equal(first->sourceUsers(first->material(1)->origin.files.back()),std::array{1u}),
          "Wrong reverse file index");
    try {
        (void)first->sourceUsers(4);
        throw std::runtime_error("Invalid source index accepted");
    } catch (const std::out_of_range&) {}
    const auto& p = *first->material(1)->data;
    check(p.color.size() == 1024 && p.surface.size() == 1024 && p.cutoff == .2f && !p.decal,
          "Incorrect material data");
    for (size_t i = 0; i < p.color.size(); i += 4) {
        check(p.color[i] == 100 && p.color[i+1] == 131 && p.color[i+2] == 200 && p.color[i+3] == 96,
              "Incorrect sRGB multiplication or alpha");
        check(p.surface[i] == 171 && p.surface[i+1] == 43 && p.surface[i+2] == 101 && p.surface[i+3] == 36,
              "Wrong normal orientation, roughness or metallic channel");
    }
    const auto& gold = *first->material(2)->data;
    check(gold.color[0] == 237 && gold.color[1] == 206 && gold.color[2] == 75 &&
          gold.surface[0] == 128 && gold.surface[2] == 115 && gold.surface[3] == 255,
          "Incorrect factor-only material");
    auto session = cosmic::scene::Session::load(f.scene);
    session.setCatalog(session.revision(),first->catalog());
    const auto& objects = session.document().objects;
    check(objects.size() == 3 && objects[0].name == "Anchor" && objects[1].name == "Child" &&
          objects[1].transform.parent == objects[0].transform.id && objects[2].camera &&
          session.world().matrices()[1][3].x == .125f,"Lost initial hierarchy or camera");
    reject([&] { f.create(); });
    check(read(f.original) == model() && read(f.root/f.texture) == image(blue),"Modified source material");
    auto second = cc::Library::open(f.recipe,first,1);
    check(second->digest() == first->digest() && second->stats().meshesReused == 1 &&
          second->mesh(1)->charts == first->mesh(1)->charts && !second->stats().chartsBaked &&
          second->stats().materialsReused == 2 && !second->stats().imagesDecoded,"Unchanged import was rebuilt");

    const auto time = fs::last_write_time(f.source/f.texture);
    write(f.source/f.texture,image(red));
    fs::last_write_time(f.source/f.texture,time);
    auto third = cc::Library::open(f.recipe,second);
    check(first->sameLayout(*third) && first->digest() != third->digest() &&
          third->mesh(1)->charts == first->mesh(1)->charts && !third->stats().chartsBaked &&
          first->mesh(1)->data == third->mesh(1)->data && first->material(2)->data == third->material(2)->data &&
          first->material(1)->data != third->material(1)->data &&
          third->material(1)->data->surface == p.surface && third->material(1)->data->color[0] == 212 &&
          third->stats().imagesDecoded == 1 && p.color[0] == 100,"Wrong image invalidation or changed old revision");
    write(f.source/"Shape.bin",shape(-.9f));
    auto fourth = cc::Library::open(f.recipe,third);
    check(fourth->mesh(1)->data != third->mesh(1)->data && fourth->stats().materialsReused == 2 &&
          fourth->mesh(1)->charts != third->mesh(1)->charts && fourth->stats().chartsBaked == 1 &&
          !fourth->stats().imagesDecoded,"Binary changes invalidated independent surfaces or missed a chart");
    write(f.source/"Panel.gltf",change(model(),std::string(firstPart)+","+secondPart,
                                                    std::string(secondPart)+","+firstPart));
    auto reordered = cc::Library::open(f.recipe,fourth);
    check(reordered->digest() != fourth->digest() && reordered->stats().meshesReused == 1 &&
          reordered->mesh(1)->charts == fourth->mesh(1)->charts && !reordered->stats().chartsBaked &&
          reordered->stats().materialsReused == 2 && reordered->sameLayout(*first),
          "Primitive reordering moved overrides");
    auto adjusted = change(model(),R"("roughnessFactor":0.5)",R"("roughnessFactor":0.125)");
    write(f.source/"Panel.gltf",adjusted);
    auto edited = cc::Library::open(f.recipe,reordered);
    check(edited->stats().meshesReused == 1 && edited->stats().materialsReused == 1 &&
          edited->stats().imagesDecoded == 1 && edited->material(1)->data->surface[2] == 25,
          "Changing roughness should recook only the roughness map");
    write(f.source/"Panel.gltf",change(adjusted,"Tile","Gold"));
    reject([&] { cc::Library::open(f.recipe,edited); });
    check(edited->material(1)->data->surface[2] == 25 && session.catalog()->entries().size() == 3,
          "Bad reload altered active resources");
    // Both paints borrow all three images, with different factors.
    // The alpha-weighted color cannot share a filter with an opaque one.
    auto shared = change(model(),R"("name":"Gold","pbrMetallicRoughness":{)",
        R"("name":"Gold","alphaMode":"MASK","normalTexture":{"index":2},"pbrMetallicRoughness":{"metallicRoughnessTexture":{"index":1},"baseColorTexture":{"index":0},)");
    write(f.source/"Panel.gltf",shared);
    auto together = cc::Library::open(f.recipe,{},4);
    auto single = cc::Library::open(f.recipe,{},1);
    check(together->stats().imagesDecoded == 3 && single->stats().imagesDecoded == 3 &&
          together->material(1)->data->color != together->material(2)->data->color &&
          together->material(2)->data->color == single->material(2)->data->color &&
          together->material(2)->data->surface == single->material(2)->data->surface,
          "Shared image filtering repeated work or reused material factors");
    write(f.source/"Panel.gltf",change(shared,R"("name":"Gold","alphaMode":"MASK")",
                                              R"("name":"Gold","alphaMode":"OPAQUE")"));
    auto distinct = cc::Library::open(f.recipe);
    check(distinct->stats().imagesDecoded == 4 && distinct->material(2)->data->color[3] == 255,
          "Opaque color incorrectly shared alpha-weighted filtering");
    std::stop_source stop;
    stop.request_stop();
    reject([&] { cc::Library::open(f.recipe,edited,4,stop.get_token()); });
}

// 7x7 with red at (0,0), blue at (3,3) and partial purple at
// (4,4). The remaining green pixels have zero alpha.
constexpr std::array<uint8_t,92> maskOdd{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,7,0,0,0,7,8,6,0,0,
    0,196,82,87,211,0,0,0,35,73,68,65,84,120,218,99,184,196,192,240,159,161,129,129,1,43,198,41,
    65,154,36,195,137,255,120,117,198,48,20,176,80,110,39,0,96,213,27,105,50,191,198,123,0,0,0,0,
    73,69,78,68,174,66,96,130};
constexpr std::array<uint8_t,74> maskEmpty{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,7,0,0,0,7,8,6,0,0,
    0,196,82,87,211,0,0,0,17,73,68,65,84,120,218,99,96,96,120,193,128,27,15,37,73,0,134,210,
    44,105,239,9,142,160,0,0,0,0,73,69,78,68,174,66,96,130};

void cutoutColors() {
    Fixture f;
    write(f.root/f.texture,image(maskPink));
    const auto pink=f.create();
    // Above-one masks are legal. Keeping the exact threshold matters for
    // both fully opaque texels and blends into another animation.
    write(f.source/"Panel.gltf",change(model(),R"("alphaCutoff":0.2)",R"("alphaCutoff":1.25)"));
    const auto maskedLibrary=cc::Library::open(f.recipe,pink);
    const auto packed=f.root/"AboveOne.cpack";
    maskedLibrary->saveNew(packed);
    check(maskedLibrary->material(1)->data->cutoff==1.25f &&
          cc::Library::open(packed)->material(1)->data->cutoff==1.25f,
          "The packed material clamped a legal cutoff");
    const auto profile=maskedLibrary->material(1)->data->profile;
    check(!profile.valid(-1,false) && !profile.valid(std::numeric_limits<float>::infinity(),false) &&
          !profile.valid(std::numeric_limits<float>::quiet_NaN(),false),"Accepted a malformed mask");
    write(f.source/"Panel.gltf",model());
    write(f.source/f.texture,image(maskDark));
    const auto dark=cc::Library::open(f.recipe,pink);
    const auto& base=pink->material(1)->data->color;
    check(dark->material(1)->data->color==base,"Hidden background color leaked into a cutout");
    for (size_t i=0;i<256;++i) {
        const auto covered=(i%16+i/16)%2==0;
        check(base[4*i]==12 && base[4*i+1]==base[1] && base[4*i+2]==54 &&
              base[4*i+3]==(covered ? 191 : 0),"Padding changed mask or visible color");
    }
    dark->saveNew(f.pack);
    check(cc::Library::open(f.pack)->material(1)->data->color==base &&
          cc::Library::open(f.recipe)->material(1)->data->color==base,"Cooked mask changed on reopen");
    check(read(f.root/f.texture)==image(maskPink) && read(f.source/f.texture)==image(maskDark),
          "Padding rewrote authored pixels");
    write(f.source/"Panel.gltf",change(model(),R"("alphaMode":"MASK","alphaCutoff":0.2)",R"("alphaMode":"OPAQUE")"));
    const auto opaque=cc::Library::open(f.recipe,dark);
    const auto& color=opaque->material(1)->data->color;
    check(!color[4] && !color[5] && !color[6] && color[7]==255,"Opaque RGB was filled from the mask");

    Fixture odd;
    odd.options.textureSize=7;
    write(odd.root/odd.texture,image(maskOdd));
    const auto wrapped=odd.create();
    const auto& rgba=wrapped->material(1)->data->color;
    for (size_t i : {0,6,42,48})
        check(rgba[4*i]==210 && !rgba[4*i+1] && !rgba[4*i+2] && rgba[4*i+3]==(i ? 0 : 191),
              "Cutout did not wrap across both texture axes");
    check(rgba[4*24+2]==200 && rgba[4*25+2]==200 && rgba[4*32]==92 &&
          rgba[4*32+2]==112 && rgba[4*32+3]==3,"Padding lost a second color or partial coverage");
    write(odd.source/odd.texture,image(maskEmpty));
    const auto empty=cc::Library::open(odd.recipe,wrapped);
    const auto& hidden=empty->material(1)->data->color;
    for (size_t i=0;i<hidden.size();i+=4)
        check(hidden[i+2]==232 && !hidden[i+3],"All-transparent layer changed without a source color");
}

void largeImageReload() {
    Fixture f;
    const auto source = f.create();
    const auto path = f.source/f.texture;
    // Both images exceed the heap snapshot threshold and have the same
    // length. Preserve the old view even across a same-timestamp edit.
    auto large = [](const auto& pixels) { return annotatedImage(pixels,17); };
    const auto paint = large(blue);
    write(path,paint);
    const auto first = cc::Library::open(f.recipe,source);
    const auto same = cc::Library::open(f.recipe,first);
    check(!first->stats().hashOnlyBytes && same->stats().hashOnlyBytes == paint.size() &&
          same->stats().bytesRead == first->stats().bytesRead && !same->stats().imagesDecoded &&
          same->material(1)->data == first->material(1)->data,"Unexpected large image work");

    auto pending = f.directory/"pending";
    fs::create_directory(pending);
    cc::Loader verifier(2);
    auto next = verifier.stageSource(f.recipe,same,f.original,pending/"Table");
    check(next.library->stats().hashOnlyBytes >= paint.size() &&
          next.library->material(1)->data == same->material(1)->data &&
          next.library->mesh(1)->charts == same->mesh(1)->charts &&
          next.library->stats().meshesReused == 1 && next.library->stats().materialsReused == 2,
          "The previous revision was not retained while staging a large dependency");
    const auto time = fs::last_write_time(path);
    write(path,large(red));
    fs::last_write_time(path,time);
    reject([&] { (void)verifier.stageSource(f.recipe,same,f.original,pending/"Different"); });
    check(!fs::exists(pending/"Different"),"Late model change reached staging");
    const auto changed = cc::Library::open(f.recipe,same);
    check(changed->stats().hashOnlyBytes == paint.size() && changed->stats().imagesDecoded == 1 &&
          changed->stats().bytesRead == first->stats().bytesRead+paint.size() &&
          changed->material(1)->data->color[0] == 212 && same->material(1)->data->color[0] == 100,
          "Missed a large edited image or lost the accepted revision");
    auto partial = paint;
    partial[partial.size()-17] ^= 1;
    write(path,partial);
    reject([&] { (void)cc::Library::open(f.recipe,changed); });
    const auto& original=same->material(1)->data->native.maps[0].encoded;
    const auto& updated=changed->material(1)->data->native.maps[0].encoded;
    const auto intact=[](const auto& image,std::string_view expected) {
        return image.digest()==cc::Digest::compute(expected) &&
            std::string_view(reinterpret_cast<const char*>(image.data()),image.size())==expected;
    };
    check(intact(original,paint) && intact(updated,large(red)),
          "A rejected edit changed an accepted image or its digest");
}

void composition() {
    Fixture f;
    const auto first = f.create();
    const auto old = read(f.recipe), scene = read(f.scene);
    const auto next = f.directory/"Extended.library.json";
    const auto extra = cosmic::pathFromUtf8("Source/Spare Ω.gltf");
    const auto spare = change(model(),"Shape.bin","Extra.bin");
    write(f.directory/extra,spare);
    cc::Loader loader(3);
    reject([&] { loader.addSource(f.recipe,extra,next); }); // missing Extra.bin
    write(f.source/"Extra.bin",shape(-2.f));
    reject([&] { loader.addSource(f.recipe,extra,f.recipe); });
    reject([&] { loader.addSource(f.recipe,extra,f.root/"Escaped.json"); });
    reject([&] { loader.addSource(f.recipe,"../Panel.gltf",next); });
    reject([&] { loader.addSource(f.recipe,f.original,next); });
    reject([&] { loader.addSource(f.recipe,"Source/Panel.gltf",next); });
    reject([&] { loader.addSource(f.recipe,extra,next,{{"Absent"}}); });
    reject([&] { loader.addSource(f.recipe,extra,next,{{},2}); });
    std::stop_source cancelled;
    cancelled.request_stop();
    reject([&] { loader.addSource(f.recipe,extra,next,{},first,cancelled.get_token()); });
    const auto cancelledPack = f.root/"Cancelled.cpack";
    reject([&] { first->saveNew(cancelledPack,cancelled.get_token()); });
    check(!fs::exists(cancelledPack),"Cancelled cooking left a pack");
    check(!fs::exists(next) && !fs::exists(f.root/"Escaped.json") &&
          read(f.recipe) == old && read(f.scene) == scene,"Failed extension left output");
    auto combined = loader.addSource(f.recipe,extra,next,{{"Panel"},0},first);
    check(combined->files().size() == 6 && combined->meshes().size() == 2 &&
          combined->materials().size() == 4 && combined->files()[0].path == "Extended.library.json" &&
          combined->mesh(1)->data == first->mesh(1)->data && combined->mesh(1)->charts == first->mesh(1)->charts &&
          combined->material(1)->data == first->material(1)->data && combined->stats().chartsBaked == 1 &&
          combined->mesh(2)->materials == std::vector<uint64_t>{3,4} &&
          combined->mesh(2)->bounds.lower.x == -2.f && read(f.scene) == scene && read(f.recipe) == old,
          "Adding art changed prior bindings, discarded reusable charts or failed to remap the new model");
    const auto texture = combined->material(1)->origin.files.back();
    check(std::ranges::equal(combined->sourceUsers(texture),std::array{2u,4u}),
          "Lost a shared texture dependency across files");
    const auto opened = loader.open(next,combined);
    check(opened->sameLayout(*combined) && opened->digest() == combined->digest() &&
          opened->stats().meshesReused == 2 && opened->stats().materialsReused == 4 &&
          !opened->stats().chartsBaked && !opened->stats().imagesDecoded,
          "Different combined project after reopening");
    auto session = cosmic::scene::Session::load(f.scene);
    session.setCatalog(session.revision(),first->catalog());
    session.setCatalog(session.revision(),opened->catalog());
    write(f.source/f.texture,image(red));
    const auto changed = loader.open(next,opened);
    check(changed->stats().materialsReused == 2 && changed->stats().meshesReused == 2 &&
          changed->material(1)->data->color == changed->material(3)->data->color &&
          changed->material(1)->data->color != first->material(1)->data->color,
          "Shared source failed to invalidate both models");
    changed->saveNew(f.pack);
    const auto cooked = loader.open(f.pack);
    check(cooked->digest() == changed->digest() && cooked->sameLayout(*changed) &&
          std::ranges::equal(cooked->sourceUsers(texture),std::array{2u,4u}),"Missed packed shared source");
    // Two distinct sources, identical data. Keep the two bindings and
    // provenance records, but share the heavy immutable parts.
    write(f.source/"Extra.bin",shape());
    const auto shared = loader.open(next);
    uint64_t expected{};
    for (const auto& file : shared->files()) expected += file.size;
    check(shared->stats().bytesRead == expected && shared->stats().imagesDecoded == 3 &&
          shared->stats().chartsBaked == 1 && shared->mesh(1)->data == shared->mesh(2)->data &&
          shared->mesh(1)->charts == shared->mesh(2)->charts &&
          shared->mesh(1)->origin.files != shared->mesh(2)->origin.files &&
          shared->mesh(1)->materials != shared->mesh(2)->materials &&
          shared->material(1)->data == shared->material(3)->data &&
          shared->stats().chartBytes == shared->mesh(1)->charts->bytes() &&
          shared->stats().resourceBytes+shared->stats().chartBytes==shared->stats().payloadBytes,
          "Duplicate work or lost identity on shared layers and geometry");
    const auto compact = f.root/"Shared.cpack";
    shared->saveNew(compact);
    auto offline = loader.open(compact);
    check(offline->mesh(1)->data == offline->mesh(2)->data &&
          offline->mesh(1)->charts == offline->mesh(2)->charts &&
          offline->mesh(1)->materials != offline->mesh(2)->materials &&
          offline->material(1)->data == offline->material(3)->data &&
          offline->mesh(2)->storage == cc::Storage{0,0} && offline->material(4)->storage == cc::Storage{1,1} &&
          offline->stats().payloadBytes == shared->stats().payloadBytes &&
          offline->stats().resourceBytes == shared->stats().resourceBytes &&
          offline->stats().chartBytes == shared->stats().chartBytes &&
          offline->stats().payloadBytes*2 == offline->stats().cookedBytes &&
          offline->stats().geometryStreams == 1 && offline->stats().pixelStreams == 2,
          "Shared payload expanded or changed in the pack");
    offline->saveNew(f.root/"Second.cpack");
    check(read(compact) == read(f.root/"Second.cpack"),"Shared pack round trip changed its representation");
    write(f.source/"Extra.bin",shape(-3.f));
    const auto separated = loader.open(next,shared);
    check(separated->mesh(1)->data == shared->mesh(2)->data &&
          separated->mesh(2)->data != shared->mesh(2)->data && separated->stats().chartsBaked == 1 &&
          separated->mesh(1)->bounds.lower.x == -1 && separated->mesh(2)->bounds.lower.x == -3 &&
          !separated->stats().imagesDecoded,"Shared data did not detach cleanly on edit");
    // Merge in the other direction. The second object's existing data
    // may be reused, but the pack must match a fresh load either way.
    write(f.source/"Shape.bin",shape(-3.f));
    const auto joined = loader.open(next,separated);
    check(joined->mesh(1)->data == joined->mesh(2)->data && joined->stats().geometryStreams == 1,
          "Merging a changed first mesh retained a redundant stream");
    joined->saveNew(f.root/"Incremental.cpack");
    loader.open(next)->saveNew(f.root/"Fresh.cpack");
    check(read(f.root/"Incremental.cpack") == read(f.root/"Fresh.cpack"),
          "Hot edits changed the canonical cooked result");
    // Sparse IDs are not equivalent to the number of records.
    const auto gap = f.directory/"Sparse.library.json";
    write(gap,change(old,R"("id": "1")",R"("id": "18446744073709551614")"));
    auto sparse = loader.addSource(gap,extra,f.directory/"Last.library.json");
    check(sparse->mesh(UINT64_MAX) && sparse->mesh(UINT64_MAX-1),"Failed to extend sparse ID space");
    write(gap,change(old,R"("id": "1")",R"("id": "18446744073709551615")"));
    reject([&] { loader.addSource(gap,extra,f.directory/"Overflow.library.json"); });
    check(!fs::exists(f.directory/"Overflow.library.json"),"Published overflowing IDs");
}

void liveAddition() {
    Fixture f;
    const auto first = f.create();
    const auto prior = read(f.recipe), authored = read(f.scene);
    const auto pending = f.directory/"pending";
    const auto mount = cosmic::pathFromUtf8("Second Ω");
    const auto target = pending/mount;
    fs::create_directory(pending);
    cc::Loader loader(2);
    auto clean = [&] {
        check(read(f.recipe) == prior && read(f.scene) == authored && !fs::exists(target) &&
              !fs::exists(f.directory/mount),"Staging affected live project files");
    };
    // Managed Studio can create a staging tree deeper than MAX_PATH.
    // Verify the ordinary project path and retain unexpected-child checks.
    {
        const auto deepRoot=pending/"Long staging";
        const auto parent=deepRoot/std::string(88,'a')/std::string(88,'b')/std::string(88,'c');
        const auto folder=parent/mount;
        fs::create_directories(cosmic::platform::fileIoPath(parent,true));
        auto deep=loader.stageSource(f.recipe,first,f.original,folder);
        loader.verifyAddition(f.recipe,first,deep.library,folder);
        const auto packed=parent/"Long.cpack";
        const auto indexPath=parent/"Long.cindex";
        const std::array scenes{parent/"Long.scene.json"};
        fs::copy_file(f.scene,cosmic::platform::fileIoPath(scenes.front()));
        cc::StreamPack::saveGame(*first,packed,indexPath,scenes);
        (void)cc::StreamPack::open(packed,indexPath,first->stats().resourceCapacity);
        const auto restored=loader.open(packed);
        check(restored->stats().packed && restored->digest()==first->digest(),"Long-path pack changed its source");
        check(cc::Digest::readFile(folder/"Panel.gltf",model().size())==cc::Digest::compute(model()),
              "Long-path verification changed the source file");
        fs::create_directory(cosmic::platform::fileIoPath(folder/"Unexpected",true));
        reject([&] { loader.verifyAddition(f.recipe,first,deep.library,folder); });
        fs::remove_all(cosmic::platform::fileIoPath(deepRoot,true));
    }
    reject([&] { loader.stageSource(f.recipe,{},f.original,target); });
    reject([&] { loader.stageSource(f.recipe,first,f.original,f.directory/mount); });
    reject([&] { loader.stageSource(f.recipe,first,f.original,pending/"Source"); });
    reject([&] { loader.stageSource(f.recipe,first,f.original,target,{{"Absent"}}); });
    reject([&] { loader.stageSource(f.recipe,first,f.original,target,{{"Panel","Panel"}}); });
    reject([&] { loader.stageSource(f.recipe,first,f.original,target,{{},2}); });
    std::stop_source cancelled;
    cancelled.request_stop();
    reject([&] { loader.stageSource(f.recipe,first,f.original,target,{},cancelled.get_token()); });
    const auto kept = pending/"existing";
    fs::create_directory(kept);
    write(kept/"mine","original");
    reject([&] { loader.stageSource(f.recipe,first,f.original,kept); });
    check(read(kept/"mine") == "original","Failed staging corrupted a prior directory");
    write(f.original,change(model(),"Shape.bin","Absent.bin"));
    reject([&] { loader.stageSource(f.recipe,first,f.original,target); });
    write(f.original,change(model(),"Shape.bin","../Shape.bin"));
    reject([&] { loader.stageSource(f.recipe,first,f.original,target); });
    write(f.original,model());
    clean();

    // Deliberately keep both lengths and timestamps. Neither a changed
    // dependency nor a changed recipe may silently replace the live set.
    const auto oldTime = fs::last_write_time(f.recipe);
    auto changed = prior;
    const auto digit = changed.find("Panel");
    if (digit == changed.npos) throw std::runtime_error("No Panel selection");
    changed[digit]='p';
    write(f.recipe,changed);
    fs::last_write_time(f.recipe,oldTime);
    reject([&] { loader.stageSource(f.recipe,first,f.original,target); });
    check(read(f.recipe) == changed,"Replaced concurrent recipe");
    write(f.recipe,prior);
    const auto bin = f.source/"Shape.bin";
    const auto date = fs::last_write_time(bin);
    write(bin,shape(-2.f));
    fs::last_write_time(bin,date);
    reject([&] { loader.stageSource(f.recipe,first,f.original,target); });
    check(read(bin) == shape(-2.f),"Replaced concurrent geometry");
    write(bin,shape());
    clean();

    // Choose the same display names and texture bytes as the first model
    // while changing the geometry. Only the new shape needs a surface chart.
    write(f.root/"Shape.bin",shape(-3.f));
    write(f.root/"Unused.png","unused");
    auto plan = loader.stageSource(f.recipe,first,f.original,target,{{"Panel"},0});
    const auto& result = *plan.library;
    check(read(f.recipe) == prior && read(f.scene) == authored && !fs::exists(f.directory/mount) &&
          read(target/"Panel.gltf") == model() && read(target/"Shape.bin") == shape(-3.f) &&
          read(target/f.texture) == image(blue) && !fs::exists(target/"Unused.png"),
          "Staging did not isolate selected dependencies");
    check(result.meshes().size() == 2 && result.materials().size() == 4 && result.files().size() == 7 &&
          result.files()[0].path == "Game.library.json" &&
          result.files()[0].digest == cc::Digest::compute(plan.recipe) &&
          result.mesh(1)->data == first->mesh(1)->data && result.mesh(1)->charts == first->mesh(1)->charts &&
          result.mesh(2)->materials == std::vector<uint64_t>{3,4} &&
          result.mesh(2)->bounds.lower.x == -3.f && result.material(1)->data == result.material(3)->data &&
          result.stats().chartsBaked == 1 && result.stats().pixelStreams == 2,
          "The staged library lost IDs, provenance, slot defaults or payload sharing");
    const auto& branch = plan.scene.objects;
    check(branch.size() == 2 && branch[0].name == "Anchor" && branch[1].name == "Child" &&
          branch[1].mesh && branch[1].mesh->asset == 2 && branch[1].mesh->materials == result.mesh(2)->materials &&
          branch[1].transform.parent == branch[0].transform.id && branch[0].transform.local[3].x == .125f,
          "Staging lost the imported transforms or bindings");

    // Simulate the editor's final directory publication and recipe switch.
    cosmic::platform::publishNewDirectory(target,f.directory/mount);
    write(f.recipe,plan.recipe);
    write(f.root/"Shape.bin","original is now unavailable");
    const auto reopened = loader.open(f.recipe);
    check(reopened->digest() == result.digest() && reopened->stats().pixelStreams == result.stats().pixelStreams &&
          reopened->mesh(2)->bounds.lower.x == -3.f && read(f.scene) == authored,
          "The prepared revision differs from a cold open");
    result.saveNew(f.pack);
    reopened->saveNew(f.root/"Cold.cpack");
    check(read(f.pack) == read(f.root/"Cold.cpack"),"Hot and cold additions cooked different bytes");
    reject([&] { loader.stageSource(f.pack,loader.open(f.pack),f.original,pending/"Pack"); });
    check(!fs::exists(pending/"Pack"),"Pack accepted an edit");

    write(f.root/"Shape.bin",shape());
    const auto next = pending/"Third";
    auto shared = loader.stageSource(f.recipe,reopened,f.original,next);
    check(shared.library->meshes().size() == 3 && shared.library->mesh(1)->data == shared.library->mesh(3)->data &&
          shared.library->stats().geometryStreams == 2 && shared.library->stats().chartsBaked == 0 &&
          read(f.recipe) == plan.recipe,"Repeated addition lost payload sharing");
    std::cout << "Staged two external models with stable slots, transformed hierarchies, "
                 "digest conflicts, rollback and cold-open parity\n";
}

void importedLights() {
    namespace sc=cosmic::scene;
    Fixture f;
    cc::Loader loader(2);
    f.options.selection.model=sc::PrefabInfo{{std::byte{1}}, {std::byte{2}}, "Panel Ω"};
    auto gltf=change(model(),R"("asset":)",R"(
 "extensionsRequired":["KHR_lights_punctual"],"extensionsUsed":["KHR_lights_punctual"],
 "extensions":{"KHR_lights_punctual":{"lights":[
    {"name":"Warm","type":"spot","intensity":320,"range":18,"color":[1,0.5,0.25],
     "spot":{"innerConeAngle":0.2,"outerConeAngle":0.6}},
    {"name":"Fill Ω","type":"point"},
    {"type":"directional","intensity":5000,"color":[0.5,1,0.25]},
    {"type":"spot","spot":{}}]}},
 "asset":)");
    gltf=change(gltf,R"("children":[1])",R"("children":[1,2,3,4,5],"scale":[2,3,4])");
    gltf=change(gltf,R"("scale":[1,1,1]}])",R"("scale":[1,1,1]},
        {"name":"Key","translation":[1,2,3],"extensions":{"KHR_lights_punctual":{"light":0}}},
        {"extensions":{"KHR_lights_punctual":{"light":1}}},
        {"rotation":[0,0.70710678,0,0.70710678],"extensions":{"KHR_lights_punctual":{"light":2}}},
        {"extensions":{"KHR_lights_punctual":{"light":3}}},
        {"name":"Unused","extensions":{"KHR_lights_punctual":{"light":1}}}])");
    write(f.original,gltf);
    const auto initial=f.create();
    const auto session=sc::Session::load(f.scene);
    const auto& doc=session.document();
    const auto& objects=doc.objects;
    check(initial->warnings().empty() && objects.size()==7 && objects[1].mesh &&
          objects[2].name=="Key" && objects[2].transform.parent==objects[0].transform.id &&
          objects[2].light==sc::PointLight{{320,160,80},18,0,.2,.6} &&
          glm::vec3(session.world().matrices()[2][3])==glm::vec3(2.125f,6,12) &&
          objects[3].name=="Fill Ω" && objects[3].light==sc::PointLight{glm::vec3(1),0,0} &&
          objects[4].light && objects[4].light->directional &&
          objects[4].light->intensity==glm::vec3(2500,5000,1250) &&
          objects[5].light && objects[5].light->innerRadians==0 &&
          std::abs(objects[5].light->outerRadians-.78539816f)<1e-6f && objects[6].camera,
          "Punctual light hierarchy, units or defaults lost");
    check(doc.environment && doc.environment->skyLux==0 &&
          doc.environment->metering==sc::MeterMode::Automatic &&
          doc.environment->sunLux==0 &&
          glm::length(glm::normalize(glm::vec3(session.world().matrices()[4][2]))-glm::vec3(1,0,0))<1e-5f,
          "Imported directional light was rotated or double counted");
    auto loaded=loader.open(f.recipe);
    auto tree=loader.readModel(f.recipe,*loaded,0);
    const auto copy=sc::Prefab::decode(tree.encode());
    check(loaded->digest()==initial->digest() && copy.objects().size()==7 &&
          copy.objects()[3].light==objects[2].light && copy.objects()[4].light==objects[3].light &&
          copy.objects()[5].light==objects[4].light && copy.objects()[6].light==objects[5].light,
          "Placed model lost its light rig");

    auto selection=f.options.selection;
    selection.model->id[0]=std::byte{3};
    selection.model->name="Second rig";
    fs::create_directory(f.root/"Stage");
    const auto staged=loader.stageSource(f.recipe,loaded,f.original,f.root/"Stage"/"Rig",selection);
    check(!staged.scene.environment && staged.scene.objects.size()==6 &&
          staged.scene.objects[2].light==objects[2].light &&
          sc::Prefab::fromModel(*selection.model,staged.scene).objects()[5].light==objects[4].light,
          "Staging a lit model lost local lights or imported a global sun");

    const auto recipe=read(f.recipe);
    write(f.recipe,change(recipe,R"("localLights": true)",R"("localLights": "true")"));
    reject([&]{loader.open(f.recipe);});
    write(f.recipe,change(recipe,R"("localLights": true,)",R"()"));
    auto legacy=loader.open(f.recipe);
    check(loader.readModel(f.recipe,*legacy,0).objects().size()==3,"Old placement acquired new lights");

    auto subset=f.options;
    subset.selection.meshes={"Panel"};
    const auto named=f.root/"Named";
    cc::createProject(f.original,named,subset);
    const auto extracted=sc::Session::load(named/"Game.scene.json");
    check(!extracted.document().environment && extracted.document().objects.size()==3,
          "Named mesh unexpectedly imported the stage lights");

    auto invalid=[&](std::string_view from,std::string_view to) {
        write(f.original,change(gltf,from,to));
        reject([&]{cc::createProject(f.original,f.root/"Rejected",f.options);});
    };
    invalid(R"("type":"spot")",R"("type":"area")");
    invalid(R"("range":18)",R"("range":0)");
    for (const auto& range:{"100001","0.00006"}) {
        write(f.original,change(gltf,R"("range":18)",std::string("\"range\":")+range));
        const auto output=f.root/(std::string("Cutoff-")+range);
        cc::createProject(f.original,output,f.options);
        const auto cutoff=sc::Session::load(output/"Game.scene.json");
        check(cutoff.document().objects[2].light->range==std::stof(range),
              "A finite authored light cutoff was clipped");
    }
    invalid(R"("range":18)",R"("range":-1)");
    invalid(R"("range":18)",R"("range":1e-80)");
    invalid(R"("intensity":320)",R"("intensity":-1)");
    invalid(R"("intensity":320)",R"("intensity":-1e-80)");
    invalid("1,0.5,0.25","1,0.5,-1");
    invalid("1,0.5,0.25","1.00000000001,0.5,0.25");
    invalid(R"("outerConeAngle":0.6)",R"("outerConeAngle":1.57079633)");
    invalid(R"("outerConeAngle":0.6)",R"("outerConeAngle":0.1)");
    const auto beam=R"("innerConeAngle":0.2,"outerConeAngle":0.6)";
    invalid(beam,R"("innerConeAngle":0.6,"outerConeAngle":0.6)");
    invalid(beam,R"("innerConeAngle":1.570796325,"outerConeAngle":1.57079632)");
    write(f.original,change(gltf,beam,R"("innerConeAngle":1.57079632,"outerConeAngle":1.5707963267948966)"));
    const auto narrow=f.root/"Narrow";
    cc::createProject(f.original,narrow,f.options);
    const auto precise=sc::Session::load(narrow/"Game.scene.json");
    const auto& beamLight=*precise.document().objects[2].light;
    check(beamLight.innerRadians==1.57079632 && beamLight.outerRadians==1.5707963267948966,
          "Distinct spot edges collapsed into an invalid or hard beam");
    invalid(R"("spot":{})",R"("extras":{})");
    invalid(R"("light":0)",R"("light":9)");
    invalid(R"("light":0)",R"("light":"0")");
    auto repeatedSun=change(gltf,R"("light":0)",R"("light":2)");
    write(f.original,repeatedSun);
    const auto parallel=f.root/"Parallel";
    auto whole=f.options;
    whole.selection.model.reset();
    cc::createProject(f.original,parallel,whole);
    const auto daylight=sc::Session::load(parallel/"Game.scene.json");
    const auto& sunRig=daylight.document();
    check(sunRig.environment && sunRig.environment->sunLux==0 && sunRig.objects[2].light==objects[4].light &&
          sunRig.objects[4].light==objects[4].light &&
          sunRig.objects[2].transform.local!=sunRig.objects[4].transform.local,
          "Independent directional sources on the same definition were dropped or merged");
    reject([&]{sc::Document::decode(change(sunRig.encode(),R"("cosmicScene":9)",R"("cosmicScene":8)"));});
    auto badLamp=sunRig.objects[2];
    badLamp.light->outerRadians=.5f;
    reject([&]{badLamp.validateComponents();});
    invalid(R"("extensionsRequired":["KHR_lights_punctual"])",R"("extensionsRequired":["KHR_lights_punctual","FUTURE"])");
    check(!fs::exists(f.root/"Rejected"),"Invalid light left a partial project");

    // Retain live node instances across pages, including a lamp attached
    // directly to a mesh. A repeated table index is not a shared slot.
    auto repeated=[&](unsigned count) {
        auto result=gltf;
        const auto start=result.find(R"("nodes":[{)");
        const auto end=result.find(R"("meshes":)",start);
        check(start<end && end!=result.npos,"Missing rig nodes");
        std::string list=R"("nodes":[{"mesh":0,"extensions":{"KHR_lights_punctual":{"light":1}},"children":[)";
        for (unsigned i=1;i<count;++i) {
            if (i>1) list+=',';
            list+=std::to_string(i);
        }
        list+="]}";
        for (unsigned i=1;i<count;++i)
            list+=R"(,{"extensions":{"KHR_lights_punctual":{"light":1}}})";
        list+="],";
        result.replace(start,end-start,list);
        write(f.original,result);
    };
    for (unsigned count : {64u,65u,129u,260u}) {
        repeated(count);
        const auto full=f.root/("Full"+std::to_string(count));
        cc::createProject(f.original,full,f.options);
        const auto lightProject=sc::Session::load(full/"Game.scene.json");
        const auto& rig=lightProject.document().objects;
        check(rig.size()==count+1 && rig[0].mesh && rig[0].light && rig.back().camera &&
              lightProject.document().environment && lightProject.document().environment->sunLux==0,
              "Punctual light hierarchy changed during import");
        for (unsigned i=1;i<count;++i)
            check(rig[i].light==rig[0].light && rig[i].transform.id!=rig[0].transform.id,
                  "A repeated punctual source was dropped or merged");
    }
}

void placedSources() {
    namespace sc=cosmic::scene;
    Fixture f;
    cc::Loader loader(2);
    const auto original=f.create();
    check(original->models().empty() && read(f.recipe).find("\"cosmicLibrary\": 1")!=std::string::npos,
          "Legacy creation unexpectedly changed recipes");
    reject([&]{loader.readModel(f.recipe,*original,0);});
    const auto pending=f.root/"Staging", target=pending/"Turntable";
    fs::create_directory(pending);
    auto gltf=change(model(),R"("scene":0, "scenes":[{"nodes":[0]}])",
        R"("scene":0, "scenes":[{"nodes":[0]},{"nodes":[2]}])");
    gltf=change(gltf,R"("scale":[1,1,1]}])",R"("scale":[1,1,1]},{"name":"Second","mesh":0}])");
    write(f.original,gltf);
    const sc::PrefabInfo info{{std::byte{1}}, {std::byte{2}}, "Panel Ω"};
    const cc::SourceSelection alternate{{"Panel"},1,info};
    // A project may start with one reusable model. Its assembly should
    // use exactly the same active nodes as the original scene but omit
    // the framing camera added by the importer.
    {
        auto setup=f.options;
        setup.selection=alternate;
        const auto initial=f.root/"Initial";
        const auto recipe=initial/"Game.library.json";
        const auto id=sc::PrefabInfo::parseId("01000000000000000000000000000000");
        check(id==info.project,"Unexpected UUID byte order");
        reject([]{sc::PrefabInfo::parseId("0100000000000000000000000000000A");});
        reject([]{sc::PrefabInfo::parseId("1");});
        auto created=cc::createProject(f.original,initial,setup);
        auto loaded=loader.open(recipe);
        auto tree=loader.readModel(recipe,*loaded,0);
        check(created->models().size()==1 && loaded->models().front().info==info &&
              std::ranges::equal(created->models(),loaded->models()) &&
              tree.objects().size()==2 && tree.objects()[1].name=="Second" &&
              tree.objects()[1].mesh && tree.objects()[1].mesh->asset==1 && !tree.objects()[1].camera,
              "Model identity or active nodes changed after project creation");
    }
    auto plan=loader.stageSource(f.recipe,original,f.original,target,alternate);
    const auto& lib=*plan.library;
    check(lib.models().size()==1,"No active model");
    const auto& file=lib.models().front();
    check(lib.models().size()==1 && file.info==info && file.sceneIndex==1 && file.objects==2 &&
          file.materials==2 && file.meshes==1 && file.file==4 && lib.files()[file.file].path=="Turntable/Panel.gltf" &&
          plan.recipe.find("\"cosmicLibrary\": 2")!=std::string::npos,"Lost alternate scene metadata");
    const auto ready=sc::Prefab::fromModel(info,std::move(plan.scene)).encode();
    reject([&]{loader.readModel(f.recipe,lib,0);});
    cosmic::platform::publishNewDirectory(target,f.directory/"Turntable");
    write(f.recipe,plan.recipe);
    check(loader.readModel(f.recipe,lib,0).encode()==ready,"Different tree immediately after publication");
    const auto reopened=loader.open(f.recipe);
    auto layout=loader.readModel(f.recipe,*reopened,0);
    check(layout.encode()==ready && layout.objects()[1].name=="Second" && layout.objects()[1].mesh->asset==2 &&
          layout.objects()[1].mesh->materials[1]==4 && reopened->digest()==lib.digest() &&
          std::ranges::equal(reopened->models(),lib.models()),"Alternate glTF scene lost on reopen");
    reject([&]{loader.readModel(f.recipe,*reopened,1);});
    std::stop_source cancelled;
    cancelled.request_stop();
    reject([&]{loader.readModel(f.recipe,*reopened,0,cancelled.get_token());});
    const auto base=f.directory/"Turntable", path=base/"Panel.gltf";
    const auto date=fs::last_write_time(path);
    write(path,change(gltf,"Second","Backup"));
    fs::last_write_time(path,date);
    reject([&]{loader.readModel(f.recipe,*reopened,0);});
    const auto refreshed=loader.open(f.recipe,reopened);
    check(loader.readModel(f.recipe,*refreshed,0).objects()[1].name=="Backup" &&
          layout.objects()[1].name=="Second","Reload changed a previously detached model");
    write(path,gltf);
    // Hierarchy reads are independent of textures and external geometry.
    write(base/f.texture,"bad");
    write(base/"Shape.bin","bad");
    check(loader.readModel(f.recipe,*reopened,0).encode()==ready,"A placement recooked payloads");
    write(base/f.texture,image(blue));
    write(base/"Shape.bin",shape());
    const auto date2=fs::last_write_time(f.recipe);
    for (const auto& invalid : {
        change(plan.recipe,"\"cosmicLibrary\": 2","\"cosmicLibrary\": 1"),
        change(plan.recipe,"\"scene\": 1","\"scene\": 2"),
        change(plan.recipe,"\"scene\": 1","\"scene\": -1"),
        change(plan.recipe,"\"scene\": 1","\"scene\": 0, \"scene\": 1"),
        change(plan.recipe,"\"scene\": 1","\"scene\": 4294967296"),
        change(plan.recipe,"\"scene\": 1","\"script\": 1"),
        change(plan.recipe,"Panel Ω"," Panel Ω"),
        change(plan.recipe,"02000000000000000000000000000000","00000000000000000000000000000000"),
        change(plan.recipe,"02000000000000000000000000000000","A2000000000000000000000000000000")}) {
        write(f.recipe,invalid);
        fs::last_write_time(f.recipe,date2);
        reject([&]{loader.readModel(f.recipe,*reopened,0);});
        reject([&]{loader.open(f.recipe);});
    }
    write(f.recipe,plan.recipe);
    reject([&]{loader.stageSource(f.recipe,reopened,f.original,pending/"Duplicate",alternate);});
    auto second=info;
    second.id[0]=std::byte{3};
    second.project[0]=std::byte{7};
    reject([&]{loader.stageSource(f.recipe,reopened,f.original,pending/"Another",{{},{},second});});
    check(fs::is_empty(pending),"Failed identity checks left a staged folder");
    second.project=info.project;
    const auto target2=pending/"Default";
    auto other=loader.stageSource(f.recipe,reopened,f.original,target2,{{},{},second});
    check(other.library->models().size()==2 && other.library->models()[0]==file &&
          !other.library->models()[1].sceneIndex && other.library->models()[1].objects==3,
          "New source discarded the previous model index");
    cosmic::platform::publishNewDirectory(target2,f.directory/target2.filename());
    write(f.recipe,other.recipe);
    const auto cold=loader.open(f.recipe);
    check(std::ranges::equal(cold->models(),other.library->models()) &&
          loader.readModel(f.recipe,*cold,0).encode()==ready &&
          loader.readModel(f.recipe,*cold,1).objects()[1].name=="Anchor","Model table changed in a cold open");
    cold->saveNew(f.pack);
    const auto packed=loader.open(f.pack);
    check(packed->digest()==cold->digest() && packed->models().empty(),"Unexpected authoring data in cooked pack");
    reject([&]{loader.readModel(f.pack,*packed,0);});
}

void aliasAddition() {
    // Two distinct bindings in one source can share geometry. Preserve
    // the old view across a same-length edit, restoration and addition.
    Fixture f;
    auto modelText = model();
    const auto firstMesh = modelText.find(R"({"name":"Panel","primitives")");
    const auto end = modelText.find("]}",firstMesh);
    check(firstMesh != modelText.npos && end != modelText.npos,"Expected panel definition");
    const auto other = change(modelText.substr(firstMesh,end+2-firstMesh),"Panel","Second");
    modelText.insert(end+2,","+other);
    write(f.original,modelText);
    f.options.selection.meshes = {"Panel","Second"};
    auto original = f.create();
    const auto verify=[](const cc::Library& value) {
        check(value.meshes().size()==2 && value.stats().geometryStreams==1 &&
              value.mesh(1)->data==value.mesh(2)->data && value.mesh(1)->charts==value.mesh(2)->charts &&
              value.stats().resourceBytes+value.stats().chartBytes==value.stats().payloadBytes &&
              value.stats().chartBytes==value.mesh(1)->charts->bytes() &&
              value.stats().cookedBytes==value.stats().payloadBytes+value.mesh(1)->cookedBytes(),
              "Identical meshes in one document were charged twice");
    };
    verify(*original);
    auto target = f.directory/"prepare"/"Model";
    fs::create_directory(target.parent_path());
    cc::Loader loader(2);
    auto cached=loader.openCached(f.recipe,f.root/"Cache");
    cached=loader.openCached(f.recipe,f.root/"Cache");
    check(cached->stats().cache.state==cc::CacheState::Hit,"Missed a shared source cache");
    verify(*cached);
    auto splitText=change(modelText,other,change(other,R"("indices":2)",R"("indices":3)"));
    write(f.source/"Panel.gltf",splitText);
    auto split=loader.open(f.recipe,original);
    check(split->stats().geometryStreams==2 && split->mesh(1)->data==original->mesh(1)->data &&
          split->mesh(2)->data!=original->mesh(2)->data &&
          split->stats().resourceBytes+split->stats().chartBytes==split->stats().payloadBytes,
          "A same-document mesh edit retained the wrong alias");
    write(f.source/"Panel.gltf",modelText);
    verify(*loader.open(f.recipe,split));
    auto draft = loader.stageSource(f.recipe,original,f.original,target);
    const auto& result = *draft.library;
    check(result.meshes().size() == 3 && result.stats().geometryStreams == 1 &&
          result.stats().chartsBaked == 0 && result.stats().meshesReused == 2 &&
          result.mesh(1)->data == result.mesh(2)->data && result.mesh(2)->data == result.mesh(3)->data &&
          original->mesh(1)->data == result.mesh(1)->data &&
          result.stats().resourceBytes == original->stats().resourceBytes &&
          result.stats().chartBytes == original->stats().chartBytes,"Repeated source charged its geometry again");
    cosmic::platform::publishNewDirectory(target,f.directory/"Model");
    write(f.recipe,draft.recipe);
    auto cold = loader.open(f.recipe);
    check(result.digest() == cold->digest() && result.stats().cookedBytes == cold->stats().cookedBytes &&
          result.stats().payloadBytes == cold->stats().payloadBytes &&
          result.stats().resourceBytes == cold->stats().resourceBytes &&
          result.stats().chartBytes == cold->stats().chartBytes,"Mismatched memory charge");
    result.saveNew(f.pack);
    cold->saveNew(f.root/"Cold.cpack");
    check(read(f.pack) == read(f.root/"Cold.cpack"),"Live addition changed the serialized model");
}

void chartBudget() {
    using Atlas = cosmic::SurfaceAtlas;
    std::vector<cosmic::Vertex> vertices;
    std::vector<uint32_t> indices;
    for (uint32_t i = 0; i < 256; ++i) {
        const auto z = float(i);
        for (auto v : {glm::vec3(0,0,z),glm::vec3(.75f,0,z),glm::vec3(0,.75f,z)}) {
            indices.push_back(uint32_t(vertices.size()));
            vertices.push_back({v,{0,0,1}});
        }
    }
    const std::array requests{Atlas::Request{{0,3*255},1}};
    const auto dense = Atlas::bake(vertices,indices,requests);
    check(dense.texels == 255,"Lost a representable surface layer");
    const auto bake = [&](Atlas::BakeBudget& budget) {
        Atlas result;
        result.append(vertices,indices,requests,{},&budget);
        return result;
    };
    cosmic::TrackingResource scratch;
    Atlas::BakeBudget exact{scratch,dense.bytes()};
    check(bake(exact).words == dense.words && exact.available == 0 &&
          !scratch.stats().bytes && scratch.stats().peakBytes,"Incorrect chart accounting");
    Atlas::BakeBudget small{scratch,dense.bytes()-1};
    try { bake(small); throw std::runtime_error("Missed the cooked chart budget"); }
    catch (const std::length_error&) {}
    check(small.available == dense.bytes()-1 && !scratch.stats().bytes,"Leaked chart budget");
    cosmic::TrackingResource tiny(4096);
    Atlas::BakeBudget limited{tiny,dense.bytes()};
    try { bake(limited); throw std::runtime_error("Missed the projection scratch budget"); }
    catch (const std::bad_alloc&) {}
    check(tiny.stats().failures == 1 && !tiny.stats().bytes,"Retained failed chart scratch");
    const auto full=std::array{Atlas::Request{{0,3*256},1}};
    const auto extended=Atlas::bake(vertices,indices,full);
    const auto pageEntry=extended.words[extended.words[14]];
    const auto page=pageEntry & Atlas::pageAddress;
    check(extended.texels==256 && (pageEntry & Atlas::widePage) &&
          extended.words[page]==0 && extended.words[page+1]==256 &&
          extended.words[page+64]==256 && extended.words.size()==dense.words.size()+3,
          "Deep cell should extend just its page and keep every layer");
    for (uint32_t i=0;i<256;++i)
        check(extended.words[extended.ranges[0].samples+2*i]==255-i,"Deep surface order changed");
    Atlas combined;
    combined.appendCooked(dense,0);
    combined.appendCooked(extended,3*255);
    const std::array<cosmic::MeshRange,2> parts{{{0,3*255},{3*255,3*256}}};
    combined.validate(parts,1);
    check(combined.texels==511 && combined.words[combined.words[combined.ranges[1].projection+14]]==
          (Atlas::widePage | uint32_t(dense.words.size()+page)),"Deep page relocation lost its prefix flag");
    auto rejectCorruption=[&](size_t address,uint32_t value) {
        auto wrong=extended;
        wrong.words[address]=value;
        const std::array sections{full[0].mesh};
        reject([&]{wrong.validate(sections,1);});
        reject([&]{Atlas{}.appendCooked(wrong,0);});
    };
    rejectCorruption(extended.words[14],page);
    rejectCorruption(page,1);
    rejectCorruption(page+1,257);
    rejectCorruption(page+2,0);
    rejectCorruption(page+64,UINT32_MAX);
    // Stress the indexed insertion path with many real layers, repeated
    // triangles and a second sample in the next cell on the page.
    for (unsigned i=256;i<4096;++i) {
        for (auto v:{glm::vec3(0,0,i),glm::vec3(.75f,0,i),glm::vec3(0,.75f,i)}) {
            indices.push_back(uint32_t(vertices.size()));
            vertices.push_back({v,{0,0,1}});
        }
    }
    const auto once=indices;
    indices.insert(indices.end(),once.begin(),once.end());
    for (auto v:{glm::vec3(1,0,0),glm::vec3(1.75f,0,0),glm::vec3(1,.75f,0)}) {
        indices.push_back(uint32_t(vertices.size()));
        vertices.push_back({v,{0,0,1}});
    }
    const auto stress=std::array{Atlas::Request{{0,uint32_t(indices.size())},1}};
    const auto deep=Atlas::bake(vertices,indices,stress);
    const auto at=deep.words[deep.words[14]] & Atlas::pageAddress;
    check(deep.texels==4097 && deep.words[at+1]==4096 && deep.words[at+2]==4097,
          "Indexed layer merging lost overlaps or crossed a cell boundary");
    Atlas::BakeBudget exactDeep{scratch,deep.bytes()};
    Atlas repeat;
    repeat.append(vertices,indices,stress,{},&exactDeep);
    check(repeat.words==deep.words && !exactDeep.available && !scratch.stats().bytes,
          "Deep chart bake was nondeterministic or escaped the scratch budget");
}

// A failed surface capture should tell a creator which part to fix in a
// multi-material model. A valid first primitive guards the slot number.
void densePanel(unsigned count, bool denseFirst, bool oversized=false) {
    Fixture f;
    std::string bin;
    auto triangle = [&](float z) {
        for (auto point : {glm::vec2{0,0},glm::vec2{.09375f,0},glm::vec2{0,.09375f}}) {
            if (oversized && z>=0) point*=65536.f;
            append(bin,point.x);
            append(bin,point.y);
            append(bin,z);
            append(bin,uint16_t(point.x == 0 ? 0 : 65535));
            append(bin,uint16_t(point.y == 0 ? 0 : 65535));
        }
    };
    triangle(-1.f);
    for (unsigned i=0;i<count;++i) triangle(float(i)*.125f);
    const auto vertices = 3*(count+1);
    const auto bytes = bin.size();
    for (unsigned i=0;i<vertices;++i) append(bin,uint16_t(i));
    auto source = change(model(),R"("byteLength":76)",R"("byteLength":)"+std::to_string(bin.size()));
    source = change(source,R"("byteOffset":64,"byteLength":12)",
                    R"("byteOffset":)"+std::to_string(bytes)+R"(,"byteLength":)"+std::to_string(2*vertices));
    source = change(source,R"("byteLength":64)",R"("byteLength":)"+std::to_string(bytes));
    for (unsigned i=0;i<2;++i)
        source = change(source,R"("count":4)",R"("count":)"+std::to_string(vertices));
    source = change(source,R"("byteOffset":6,"count":3)",R"("byteOffset":6,"count":)"+std::to_string(3*count));
    source = change(source,R"("min":[-1,-1,0],"max":[1,1,0])",
                    R"("min":[0,0,-1],"max":[0.09375,0.09375,)"+std::to_string((count-1)*.125f)+"]");
    if (oversized) source=change(source,"0.09375,0.09375","6144,6144");
    if (denseFirst) {
        source = change(source,std::string(firstPart)+","+secondPart,std::string(secondPart)+","+firstPart);
        // Keep one complete multibyte character. The last label character
        // straddles the display byte limit and must be omitted in full.
        source = change(source,R"("name":"Panel")",std::string(R"("name":"PanelΩ'\n)")+
                        std::string(54,'x')+R"(Ωend")");
    }
    write(f.original,source);
    write(f.root/"Shape.bin",bin);
    if (!oversized) {
        auto library=f.create();
        const auto& atlas=*library->mesh(1)->charts;
        check(atlas.texels==count+1 && atlas.ranges.at(denseFirst ? 0 : 1).count==count,"Layer boundary changed");
        library->saveNew(f.pack);
        auto packed=cc::Library::open(f.pack);
        check(packed->mesh(1)->charts->words==atlas.words && packed->digest()==library->digest(),
              "Deep layers changed during library packing");
        return;
    }
    try {
        (void)f.create();
        throw std::runtime_error("Accepted an oversized surface projection");
    } catch (const std::length_error& error) {
        const std::string_view message = error.what();
        if (!message.contains("Panel") || !message.contains("Mesh 1") ||
            !message.contains(denseFirst ? "primitive 1 " : "primitive 2 ") ||
            !message.contains(denseFirst ? "material 1 'Gold'" : "material 2 'Gold'") ||
            !message.contains("Oversized surface projection"))
            throw std::runtime_error(std::string("Incomplete surface diagnostic. ")+error.what());
        if (denseFirst) {
            // Compare the exact UTF-8 bytes through the delimiter. This
            // also exercises the installed SDK without a private text helper.
            const auto prefix=std::string("Mesh 1 'PanelΩ??")+std::string(54,'x')+"...', primitive 1 ";
            check(message.starts_with(prefix) && !message.contains('\n') && !message.contains("end"),
                  "The import diagnostic contains a broken or unbounded name");
        }
        check(!fs::exists(f.directory),"Published a partially cooked model");
    }
}

void inclinedChartRates() {
    Fixture f;
    // Rotate x=z into XY before the parent transforms the normal.
    // The local axes each project onto Z, but no surface tangent does.
    auto data=shape();
    for (unsigned i=0;i<4;++i)
        std::memcpy(data.data()+16*i+8,data.data()+16*i,sizeof(float));
    write(f.root/"Shape.bin",data);
    auto panel=change(model(),R"("min":[-1,-1,0],"max":[1,1,0])",R"("min":[-1,-1,-1],"max":[1,1,1])");
    panel=change(panel,R"("translation":[0.125,0,0])",R"("scale":[1,1,4096])");
    panel=change(panel,R"("scale":[1,1,1])",R"("rotation":[0,0.38268343236509,0,0.923879532511287])");
    write(f.original,panel);
    const auto first=f.create();
    const auto* original=first->mesh(1);
    check(std::abs(original->chartDensity-8)<.001f && original->charts->texels,
          "A tilted surface acquired the parent scale along its normal");

    panel=change(panel,R"("scenes":[{"nodes":[0]}])",R"("scenes":[{"nodes":[0,2]}])");
    panel=change(panel,R"(0.923879532511287]}])",R"(0.923879532511287]},
           {"children":[3],"scale":[2,2,-8192]},
           {"mesh":0,"rotation":[0,0.38268343236509,0,0.923879532511287]}])");
    write(f.source/"Panel.gltf",panel);
    const auto both=cc::Library::open(f.recipe,first);
    const auto* repeated=both->mesh(1);
    check(std::abs(repeated->chartDensity-16)<.001f && repeated->charts->texels>original->charts->texels &&
          original->chartDensity<9 && repeated->data==original->data,
          "Shared tilted geometry missed a mirrored placement or changed the source stream");
}

void dormantChartRates() {
    Fixture f;
    const auto reference=f.create();
    auto data=shape();
    for (unsigned i=0;i<4;++i) {
        const float xy[]{i==1 || i==2 ? 4096.f : -4096.f,i>=2 ? 4096.f : -4096.f};
        std::memcpy(data.data()+16*i,xy,sizeof(xy));
    }
    write(f.source/"Shape.bin",data);
    auto panel=change(model(),R"("min":[-1,-1,0],"max":[1,1,0])",R"("min":[-4096,-4096,0],"max":[4096,4096,0])");
    write(f.source/"Panel.gltf",change(panel,R"("scale":[1,1,1])",R"("scale":[0,0,0])"));
    const auto hidden=cc::Library::open(f.recipe,reference);
    const auto* mesh=hidden->mesh(1);
    check(mesh->bounds.upper.x==4096 && mesh->chartDensity>0 && std::isfinite(1.f/mesh->chartDensity) &&
          mesh->charts->texels==6,"Collapsed static geometry acquired a fictitious full-size chart");
    // A long line still has no world-space area. It must not be
    // mistaken for a full-size sheet along the surviving axis.
    write(f.source/"Panel.gltf",change(panel,R"("scale":[1,1,1])",R"("scale":[0,-1,1])"));
    const auto line=cc::Library::open(f.recipe,hidden);
    check(line->mesh(1)->charts==mesh->charts,"A collapsed edge acquired surface area");
    auto lines=change(panel,R"("children":[1])",R"("children":[1,2])");
    lines=change(lines,R"("scale":[1,1,1]}])",R"("scale":[0,1,1]},{"mesh":0,"scale":[1,0,1]}])");
    write(f.source/"Panel.gltf",lines);
    const auto both=cc::Library::open(f.recipe,line);
    check(both->mesh(1)->charts==mesh->charts,"Two collapsed instances manufactured a sheet");
    hidden->saveNew(f.pack);
    check(cc::Library::open(f.pack)->mesh(1)->charts->words==mesh->charts->words,
          "The packed hidden mesh changed chart coverage");
    write(f.source/"Panel.gltf",change(panel,R"("scale":[1,1,1])",
                                      R"("scale":[-0.000244140625,0.000244140625,0.000244140625])"));
    const auto opened=cc::Library::open(f.recipe,hidden);
    check(opened->mesh(1)->charts->words==reference->mesh(1)->charts->words &&
          opened->mesh(1)->data==mesh->data && mesh->charts->texels==6,
          "Reactivating geometry did not restore the world reference chart");
}

void planarChartRates() {
    Fixture f;
    const auto base=f.create();
    write(f.source/"Panel.gltf",change(model(),R"("scale":[1,1,1])",R"("scale":[1,1,1000000])"));
    const auto flat=cc::Library::open(f.recipe,base);
    check(flat->mesh(1)->chartDensity==8 && flat->mesh(1)->charts==base->mesh(1)->charts &&
          !flat->stats().chartsBaked,"Scale normal to a plane changed its surface chart");
    // Each triangle crosses two integer cell boundaries. Clipping still
    // needs a sample in all three covered cells even at sub-micron scales.
    for (const auto* scale:{"[1e-7,1e-7,1e-7]","[1e-14,1e-14,1e-14]"}) {
        auto source=change(model(),"[0.125,0,0]","[0,0,0]");
        write(f.source/"Panel.gltf",change(source,"[1,1,1]",scale));
        const auto tiny=cc::Library::open(f.recipe,flat);
        const auto* mesh=tiny->mesh(1);
        check(mesh->chartDensity<1e-6f && mesh->chartTests==8 && mesh->charts->texels==6 &&
              mesh->charts->ranges[0].count==3 && mesh->charts->ranges[1].count==3,
              "Small world-space geometry lost indirect lighting at a texel boundary");
    }
    // A long thin triangle can have appreciable total area while its
    // extent across a single texel is below float spacing at 0.5.
    std::array<cosmic::Vertex,3> strip{{
        {{0,0,0},{0,0,1}}, {{1024,0,0},{0,0,1}}, {{0,0x1p-34f,0},{0,0,1}}
    }};
    const std::array<uint32_t,3> indices{0,1,2};
    const cosmic::SurfaceAtlas::Request request{{0,3},1};
    const auto covered=cosmic::SurfaceAtlas::bake(strip,indices,{&request,1});
    strip[2].position.y=0;
    const auto collapsed=cosmic::SurfaceAtlas::bake(strip,indices,{&request,1});
    check(covered.texels==1024 && collapsed.texels==0,"A narrow strip and a line had the same chart coverage");
}

void worldChartRates() {
    Fixture f;
    const auto nested = change(model(),R"("translation":[0.125,0,0])",
        R"("translation":[0.125,0,0],"scale":[0.25,0.25,0.25])");
    write(f.original,nested);
    auto first = f.create();
    const auto* original = first->mesh(1);
    check(first->chartDensity()==8 && original->chartDensity==2 && original->charts->texels &&
          original->charts->ranges[0].density==2 && original->charts->ranges[1].density==2 &&
          original->bounds.lower.x==-1 && original->bounds.upper.x==1,
          "Nested transforms changed geometry or missed world-space chart density");
    auto invalid = *original->charts;
    invalid.ranges[1].density = 8;
    reject([&] { invalid.validate(original->data->sections,original->chartDensity); });
    invalid.ranges[0].density = 8;
    reject([&] { invalid.validate(original->data->sections,original->chartDensity); });

    // A second source can reference the same stream at a larger, mirrored
    // scale. Both aliases must still meet the requested rate in world space.
    auto other = change(model(),R"("children":[1])",R"("children":[1,2])");
    other = change(other,R"("scale":[1,1,1]}])",R"("scale":[0.5,0.5,0.5]},{"mesh":0,"scale":[1,-2,1]}])");
    write(f.original,other);
    const auto target=f.directory/"pending"/"Large";
    fs::create_directory(target.parent_path());
    cc::Loader loader(2);
    auto next = loader.stageSource(f.recipe,first,f.original,target);
    const auto* a=next.library->mesh(1);
    const auto* b=next.library->mesh(2);
    check(a->chartDensity==16 && b->chartDensity==16 && a->charts==b->charts &&
          a->charts!=original->charts && a->charts->texels>original->charts->texels &&
          original->chartDensity==2 && original->charts->ranges[0].density==2 &&
          next.library->stats().chartsBaked==1,"Shared chart rate ignored a placement or mutated its prior revision");
    cosmic::platform::publishNewDirectory(target,f.directory/"Large");
    write(f.recipe,next.recipe);
    auto cold=cc::Loader(1).open(f.recipe);
    auto warm=loader.open(f.recipe,cold);
    check(cold->mesh(2)->chartDensity==16 && cold->mesh(1)->charts->words==a->charts->words &&
          warm->mesh(2)->charts==cold->mesh(2)->charts && !warm->stats().chartsBaked,
          "Chart rates changed on cold or warm reopen");
    cold->saveNew(f.pack);
    next.library->saveNew(f.root/"Live.cpack");
    auto packed=loader.open(f.pack);
    check(read(f.pack)==read(f.root/"Live.cpack") && packed->chartDensity()==8 &&
          packed->mesh(2)->chartDensity==16 && packed->mesh(1)->charts->words==a->charts->words &&
          packed->mesh(2)->charts==packed->mesh(1)->charts,"Lost physical chart scale or sharing during packing");
}

void unlitCharts() {
    Fixture f;
    auto input=change(model(),R"("scene":0)",R"("extensionsUsed":["KHR_materials_unlit"],"scene":0)");
    for (const auto* name : {"Tile","Gold"}) {
        const auto key=std::string(R"("name":")")+name+R"(")";
        input=change(input,key,key+R"(,"extensions":{"KHR_materials_unlit":{}})");
    }
    write(f.original,input);
    auto source=f.create();
    const auto* mesh=source->mesh(1);
    check(source->chartDensity()==8 && mesh->chartDensity==8 && !source->stats().chartsBaked &&
          !mesh->chartTests && mesh->charts && !mesh->charts->texels && mesh->charts->ranges.size()==2 &&
          mesh->data->indices.size()==6,"An unlit mesh lost geometry or allocated lighting samples");
    source->saveNew(f.pack);
    auto packed=cc::Library::open(f.pack);
    check(!packed->mesh(1)->chartTests && packed->mesh(1)->charts->words==mesh->charts->words,
          "Unlit lookup ranges did not survive packing");

    // A subsequent lit alias of the same stream needs real charts.
    write(f.original,model());
    const auto target=f.directory/"pending"/"Lit";
    fs::create_directory(target.parent_path());
    auto next=cc::Loader(2).stageSource(f.recipe,source,f.original,target);
    const auto* lit=next.library->mesh(2);
    check(lit->chartTests && lit->charts->texels && lit->charts==next.library->mesh(1)->charts &&
          next.library->stats().chartsBaked==1 && !mesh->charts->texels,
          "A lit alias inherited an unlit placeholder or modified the prior library");
}

void oversizedWorldTransform() {
    Fixture f;
    write(f.original,change(model(),R"("scale":[1,1,1])",R"("scale":[2000,2000,2000])"));
    auto source=f.create();
    auto& panel=*source->mesh(1);
    check(panel.chartDensity==16000 && source->chartDensity()==8 && !panel.chartTests &&
          !panel.charts->texels && !source->stats().chartsBaked && panel.bounds.upper.x==1 &&
          std::ranges::any_of(source->warnings(),[](const auto& text) {
              return text.contains("Panel") && text.contains("uncached direct lighting") &&
                     text.contains("Indirect lighting can differ");
          }),"Oversized world transform reduced chart density or silently omitted indirect samples");
    auto warm=cc::Library::open(f.recipe,source);
    check(std::ranges::equal(source->warnings(),warm->warnings()) && source->digest()==warm->digest(),
          "Uncached lighting diagnostics changed on reload");
    source->saveNew(f.pack);
    auto packed=cc::Library::open(f.pack);
    check(packed->mesh(1)->chartDensity==16000 && !packed->mesh(1)->chartTests &&
          packed->mesh(1)->charts->words==panel.charts->words,
          "Uncached surface lookup changed on pack round trip");
}

void charts() {
    oversizedWorldTransform();
    worldChartRates();
    planarChartRates();
    inclinedChartRates();
    dormantChartRates();
    unlitCharts();
    chartBudget();
    densePanel(255,false);
    densePanel(256,false);
    densePanel(256,true);
    densePanel(1024,false);
    densePanel(2,false,true);
    densePanel(2,true,true);
    Fixture f;
    const auto source = f.create();
    const auto recipe = read(f.recipe);
    const auto& original = *source->mesh(1);
    const auto& atlas = *original.charts;
    const auto& parts = original.data->sections;
    std::stop_source stop;
    stop.request_stop();
    reject([&] { atlas.validate(parts,8,stop.get_token()); });
    reject([&] { cosmic::SurfaceAtlas{}.appendCooked(atlas,0,stop.get_token()); });
    auto verify = [&](const cosmic::SurfaceAtlas& suspect) {
        reject([&] { suspect.validate(parts,8); });
        cosmic::SurfaceAtlas upload;
        reject([&] { upload.appendCooked(suspect,0); });
        check(upload.words.empty() && upload.ranges.empty(),"Invalid atlas partially installed");
    };
    auto bad = atlas;
    ++bad.pages;
    verify(bad);
    bad = atlas;
    ++bad.texels;
    verify(bad);
    bad = atlas;
    bad.words.push_back(1);
    verify(bad);
    bad = atlas;
    bad.words[4] = UINT32_MAX;
    verify(bad);
    bad = atlas;
    bad.words[bad.ranges[0].samples] = UINT32_MAX;
    verify(bad);
    bad = atlas;
    bad.words[15] = 3;
    verify(bad);
    bad = atlas;
    ++bad.ranges[1].projection;
    verify(bad);
    write(f.recipe,change(recipe,R"("chartDensity": 8.0)",R"("chartDensity": 16.0)"));
    const auto revised = cc::Library::open(f.recipe,source);
    check(revised->stats().chartsBaked == 1 && revised->mesh(1)->charts != original.charts &&
          revised->mesh(1)->data == original.data && revised->mesh(1)->charts->texels > atlas.texels &&
          !revised->stats().imagesDecoded,"Changing density did not rebake just the charts");
    write(f.recipe,change(recipe,R"("chartDensity": 8.0)",R"("chartDensity": 0)"));
    const auto omitted = cc::Library::open(f.recipe,revised);
    check(!omitted->mesh(1)->charts && !omitted->stats().chartBytes && !omitted->stats().chartsBaked,
          "Zero chart density kept stale charts");
    omitted->saveNew(f.pack);
    check(!cc::Library::open(f.pack)->mesh(1)->charts,"Packed charts at zero density");
}

void pack() {
    Fixture f;
    auto source = f.create();
    source->saveNew(f.pack);
    reject([&] { source->saveNew(f.pack); });
    const auto data = read(f.pack);
    fs::rename(f.directory,f.root/"Offline");
    auto frozen = cc::Library::open(f.pack);
    checkGeometry(*frozen);
    check(frozen->stats().packed && frozen->stats().imagesDecoded == 0 && frozen->stats().bytesRead == data.size() &&
          !frozen->stats().chartsBaked && frozen->stats().chartBytes == source->stats().chartBytes &&
          frozen->mesh(1)->charts->words == source->mesh(1)->charts->words &&
          frozen->digest() == source->digest() && frozen->sameLayout(*source),"Pack depends on source files");
    frozen->saveNew(f.root/"Copy.cpack");
    check(data == read(f.root/"Copy.cpack"),"Cooked output changed after reload");
    const auto reused = cc::Library::open(f.root/"Copy.cpack",frozen);
    check(&reused->catalog() == &frozen->catalog() && reused->stats().bytesRead == data.size()+32 &&
          reused->stats().meshesReused == frozen->meshes().size() &&
          reused->stats().materialsReused == frozen->materials().size() && !frozen->stats().meshesReused &&
          !frozen->stats().materialsReused,"An identical pack copied the revision or altered previous statistics");

    const auto damaged = f.root/"Bad.cpack";
    auto other = data;
    // Locate the working plane, independent of optional arrays following it.
    const auto& originalSurface=source->materials().back().data->surface;
    const auto start=other.rfind(image(originalSurface));
    check(start!=other.npos,"Packed surface bytes not found");
    other[start+originalSurface.size()-1] ^= 1; // Preserve the original footer.
    write(damaged,other);
    reject([&] { cc::Library::open(damaged,reused); });
    const auto checksum = cc::Digest::compute(std::string_view(other).substr(0,other.size()-32));
    std::memcpy(other.data()+other.size()-32,checksum.bytes.data(),32);
    write(damaged,other);
    const auto edited = cc::Library::open(damaged,reused);
    check(edited->digest() == reused->digest() && !edited->stats().materialsReused &&
          edited->materials().back().data->surface.back() != reused->materials().back().data->surface.back() &&
          &cc::Library::open(damaged,edited)->catalog() == &edited->catalog(),
          "Trusted source metadata instead of the full verified pack");
    // The modified pack passes its own checksum and reports the original
    // source digests. Returning to the recipe must rebuild the real pixels.
    const auto restored = cc::Library::open(f.root/"Offline"/"Game.library.json",edited);
    check(restored->digest() == edited->digest() && restored->stats().imagesDecoded == source->stats().imagesDecoded &&
          restored->stats().imagesDecoded > 0 && restored->stats().chartsBaked == 1 && !restored->stats().meshesReused &&
          !restored->stats().materialsReused &&
          restored->materials().back().data->surface == source->materials().back().data->surface,
          "Packed pixels leaked into an editable revision");
    const auto recovered = cc::Library::open(f.root/"Offline"/"Game.library.json",restored);
    check(recovered->stats().meshesReused == 1 && recovered->stats().materialsReused == 2 &&
          !recovered->stats().imagesDecoded && !recovered->stats().chartsBaked,
          "Rebuilt source did not become reusable");
    for (size_t i = 0; i < data.size(); i += 43) {
        auto wrong = data;
        wrong[i] ^= 0x40;
        write(damaged,wrong);
        reject([&] { cc::Library::open(damaged); });
        write(damaged,std::string_view(data).substr(0,i));
        reject([&] { cc::Library::open(damaged); });
    }
    write(damaged,data+"extra");
    reject([&] { cc::Library::open(damaged); });
    auto fail = [&](std::ostream& out) {
        out << "partial file";
        throw std::runtime_error("Simulated partial write");
    };
    const auto count = [&]() { return std::ranges::distance(fs::directory_iterator(f.root)); };
    const auto before = count();
    reject([&] { cosmic::platform::writeNew(f.root/"Incomplete.cpack",fail); });
    check(count() == before,"Writer failure leaked a staging file");

    auto writeOnce = [&] {
        try { source->saveNew(f.root/"Race.cpack"); return true; }
        catch (const std::runtime_error&) { return false; }
    };
    auto writer = std::async(std::launch::async,writeOnce);
    check(writeOnce() != writer.get() && data == read(f.root/"Race.cpack"),"Overwrote a concurrent cook");
}

void binary() {
    Fixture f;
    // A spread-out attribute with one sparse replacement. Its replacement
    // values are dense, independent of the interleaved base stride.
    auto json = change(model(),R"("uri":"Shape.bin","byteLength":76)",R"("byteLength":162)");
    json = change(json,R"({"uri":"Tex%20%C3%A9.png"})",R"({"bufferView":4,"mimeType":"image/png"})");
    json = change(json,R"("byteLength":12}])",R"("byteLength":12},{"buffer":0,"byteOffset":76,"byteLength":1},
        {"buffer":0,"byteOffset":80,"byteLength":12},{"buffer":0,"byteOffset":92,"byteLength":70}])");
    json = change(json,R"("min":[-1,-1,0])",R"("min":[-1,-1,0],"sparse":{"count":1,
        "indices":{"bufferView":2,"componentType":5121},"values":{"bufferView":3}})");
    std::string bin = shape();
    append(bin,1u); append(bin,.75f); append(bin,-1.f); append(bin,0.f);
    bin += image(blue);
    const auto path = f.root/"Panel.glb";
    write(path,glb(json,bin));
    auto lib = cc::createProject(path,f.directory,f.options);
    checkGeometry(*lib);
    check(lib->stats().bytesRead == fs::file_size(path) && read(path) == read(f.source/"Panel.glb"),
          "GLB project creation must use one input revision");
    check(lib->files().size() == 2 && lib->mesh(1)->data->vertices[1].position.x == .75f &&
          lib->material(1)->data->color[0] == 100,"Sparse or embedded GLB data not decoded correctly");
    // A GLB extension may append zero-sized and opaque chunks. A payload
    // starting with a fourcc is data and must not extend or replace BIN.
    auto extension=glb(json,bin);
    const auto baseSize=extension.size();
    append(extension,4u); append(extension,0x44415441u); append(extension,0x004e4942u);
    append(extension,0u); append(extension,0x53454c45u);
    const auto setWord=[](std::string& data,size_t at,uint32_t value) {
        std::memcpy(data.data()+at,&value,4);
    };
    setWord(extension,8,uint32_t(extension.size()));
    write(f.source/"Panel.glb",extension);
    const auto extra=cc::Library::open(f.recipe,lib);
    check(extra->material(1)->data->native==lib->material(1)->data->native &&
          extra->mesh(1)->data->vertices[1].position.x==.75f && extra->digest()!=lib->digest(),
          "Extension chunk affected decoded content or disappeared from source identity");
    for (auto type:{0x004e4942u,0x4e4f534au}) {
        auto wrong=extension;
        setWord(wrong,baseSize+4,type);
        write(f.source/"Panel.glb",wrong);
        reject([&]{ cc::Library::open(f.recipe); });
    }
    for (auto length:{3u,8u,0xfffffffcu}) {
        auto wrong=extension;
        setWord(wrong,baseSize,length);
        write(f.source/"Panel.glb",wrong);
        reject([&]{ cc::Library::open(f.recipe); });
    }
    // A view can include up to three zero alignment bytes after the
    // complete embedded image. Do not forgive arbitrary trailing data.
    const auto padded=change(change(json,R"("byteLength":162)",R"("byteLength":164)"),
                             R"("byteLength":70)",R"("byteLength":72)");
    write(f.source/"Panel.glb",glb(padded,bin+std::string(2,'\0')));
    const auto aligned=cc::Library::open(f.recipe);
    check(aligned->material(1)->data->color==lib->material(1)->data->color,
          "In-view alignment changed embedded PNG pixels");
    for (const auto& tail:{std::string(2,'x'),std::string(6,'\0')}) {
        auto invalid=tail.size()==2 ? padded :
            change(change(padded,R"("byteLength":164)",R"("byteLength":168)"),
                   R"("byteLength":72)",R"("byteLength":76)");
        write(f.source/"Panel.glb",glb(invalid,bin+tail));
        reject([&]{ cc::Library::open(f.recipe,lib); });
    }
    bin[76] = 4;
    write(f.source/"Panel.glb",glb(json,bin));
    reject([&] { cc::Library::open(f.recipe); });
    const auto original = read(path);
    for (size_t i = 0; i < original.size(); i += 113) {
        write(f.source/"Panel.glb",std::string_view(original).substr(0,i));
        reject([&] { cc::Library::open(f.recipe); });
    }
}

void scenes() {
    Fixture f;
    auto content = change(model(),R"("scene":0, "scenes":[{"nodes":[0]}])",
        R"("scene":1, "scenes":[{"nodes":[2]},{"nodes":[0]}])");
    content = change(content,R"("scale":[1,1,1]}])",R"("scale":[1,1,1]},{"name":"Second","mesh":1}])");
    content = change(content,std::string(secondPart)+"]}]",
        std::string(secondPart)+R"(]},{"name":"Other","primitives":[{"attributes":{"POSITION":4},"material":1}]}])");
    content = change(content,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Other.bin","byteLength":36}])");
    content = change(content,R"("byteLength":12}])",R"("byteLength":12},{"buffer":1,"byteLength":36}])");
    content = change(content,R"("byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}])",
        R"("byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
        {"bufferView":2,"count":3,"componentType":5126,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}])");
    write(f.original,content);
    auto original = f.create();
    checkGeometry(*original);
    check(original->files().size() == 4 && cosmic::scene::Document::load(f.scene).objects.size() == 3,
          "Inactive scene leaked into the project");
    check(cc::Library::open(f.recipe)->digest() == original->digest(),"Inactive dependency needed on reload");
    const auto second = f.root/"Second";
    f.options.selection.scene = 2;
    reject([&] { cc::createProject(f.original,second,f.options); });
    f.options.selection.scene = 0;
    reject([&] { cc::createProject(f.original,second,f.options); });
    std::string shape;
    for (float v : {0.f,0.f,0.f, 1.f,0.f,0.f, 0.f,1.f,0.f}) append(shape,v);
    write(f.root/"Other.bin",shape);
    auto another = cc::createProject(f.original,second,f.options);
    const auto doc = cosmic::scene::Document::load(second/"Game.scene.json");
    check(another->files().size() == 3 && another->materials().size() == 1 && !another->stats().imagesDecoded &&
          doc.objects.size() == 2 && doc.objects[0].name == "Second" && doc.objects[1].camera &&
          !fs::exists(second/"Source"/"Shape.bin"),"Wrong explicitly selected scene");
    f.options.selection.meshes = {"Panel"};
    const auto loose = f.root/"Extracted";
    checkGeometry(*cc::createProject(f.original,loose,f.options));
    const auto preview = cosmic::scene::Document::load(loose/"Game.scene.json");
    check(preview.objects.size() == 2 && preview.objects[0].name == "Panel" &&
          preview.objects[0].transform.local == glm::mat4(1),"Named orphan mesh did not use an identity pose");
}

void failures() {
    Fixture f;
    const auto doc = model();
    auto invalid = [&](std::string_view from, std::string_view to) {
        write(f.original,change(doc,from,to));
        reject([&] { f.create(); });
        check(!fs::exists(f.directory),"Failed project was published");
        check(std::ranges::none_of(fs::directory_iterator(f.root),[](const auto& entry) {
            return entry.is_directory();
        }),"Failed import left a project staging directory");
    };
    invalid("2.0","1.0");
    invalid("MASK","CUTOUT");
    invalid(R"("alphaMode":"MASK")",R"("doubleSided":"true")");
    invalid(R"("normalized":true)",R"("normalized":1)");
    invalid(R"("byteOffset":12)",R"("byteOffset":"12")");
    invalid(R"("buffer":0)",R"("buffer":false)");
    invalid(R"("index":0)",R"("index":"0")");
    invalid(R"("scale":[1,1,1])",R"("rotation":[0,0,0,0])");
    invalid("TEXCOORD_0","TEXCOORD");
    invalid("POSITION","POSITION_0");
    invalid(R"("version":)",R"("version":"2.0","version":)");
    invalid(R"("asset":)",R"("extensionsRequired":["FUTURE"],"asset":)");
    invalid(R"("mesh":0)",R"("mesh":0,"children":[0])");
    invalid(R"("byteStride":16)",R"("byteStride":8)");
    invalid(R"("byteLength":12)",R"("byteLength":234567890123456789)");
    invalid(R"("byteOffset":12)",R"("byteOffset":-2)");
    invalid(R"("byteOffset":12)",R"("byteOffset":1.5)");
    invalid(R"("byteOffset":12)",R"("byteOffset":64)");
    invalid(R"("componentType":5126)",R"("componentType":5125)");
    invalid("MASK","MULTIPLY");
    invalid(R"("roughnessFactor":0.5)",R"("roughnessFactor":-1)");
    invalid("image/png;base64","image/svg+xml;base64");
    invalid("Jggg==","Jggg=!");
    invalid(doc,doc+"{}");
    invalid(doc,doc+"\n\t false");
    invalid(doc,doc+std::string("\0",1));
    for (auto path : {"../Panel.gltf","%2e%2e/Shape.bin","..%2fShape.bin","https://example.test/asset",
                      "C:/file","%5c%5cserver","bad%00name","NUL","COM1.PNG","a/b.","Shape.bin:stream","%E0%A0"})
        invalid("Shape.bin",path);
    write(f.original,doc);
    auto badImage = image(blue);
    badImage[47] ^= 1;
    write(f.root/f.texture,badImage);
    reject([&] { f.create(); });
    write(f.root/f.texture,image(blue));
    auto bad = shape();
    bad[64] = 4;
    write(f.root/"Shape.bin",bad);
    reject([&] { f.create(); });
    write(f.root/"Shape.bin",shape(NAN));
    reject([&] { f.create(); });
    write(f.root/"Shape.bin",shape());
    auto valid = f.create();
    const auto recipe = read(f.recipe);
    for (std::string value : {change(recipe,"cosmicLibrary","unexpected"),
         change(recipe,R"("textureSize": 16)",R"("textureSize": 4294967295)"),
         change(recipe,R"("chartDensity": 8.0)",R"("chartDensity": 1e100)"),
         change(recipe,R"("select": "Panel")",R"("select": "Missing")"),
         change(recipe,"Source/Panel","../Panel"),change(recipe,R"("id": "2")",R"("id": "1")")}) {
        write(f.recipe,value);
        reject([&] { cc::Library::open(f.recipe,valid); });
    }
}
} // namespace

void contentWorkflows();

int main() {
    try {
        contentWorkflows();
        importModel();
        cutoutColors();
        largeImageReload();
        composition();
        liveAddition();
        aliasAddition();
        placedSources();
        importedLights();
        charts();
        pack();
        binary();
        scenes();
        failures();
        std::cout << "Source and pack round trips, filtering, dependency reuse, sparse GLB and rollback passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
