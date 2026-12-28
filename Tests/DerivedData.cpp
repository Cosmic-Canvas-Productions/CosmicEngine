#include "ContentFixture.hpp"

#include <algorithm>
#include <future>
#include <iostream>

namespace {
using namespace content_test;
using enum cc::CacheState;

struct Case : Fixture {
    const fs::path cache = root/"Library", file = cache/"Content.cosmiccache";
    unsigned serial{};

    cc::LibraryPtr open() const { return cc::Loader(3).openCached(recipe,cache); }
    cc::LibraryPtr player() const { return cc::Loader(3).openCachedReadOnly(recipe,cache); }
    void identical(const fs::path& input, const cc::Library& value) {
        const auto cold = cc::Loader(1).open(input);
        const auto& stats = value.stats();
        check(stats.bytesRead >= cold->stats().bytesRead && stats.hashOnlyBytes <= stats.bytesRead &&
              (stats.cache.state == Changed || stats.bytesRead == cold->stats().bytesRead),
              "Missing or duplicate source reads");
        check(!stats.packed &&
              value.approximate() == cold->approximate() && value.digest() == cold->digest() &&
              std::ranges::equal(value.models(),cold->models()) &&
              std::ranges::equal(value.warnings(),cold->warnings()),"Fresh metadata or source reads changed");
        const auto a = root/("Actual"+std::to_string(++serial)+".cpack");
        const auto b = root/("Expected"+std::to_string(serial)+".cpack");
        value.saveNew(a);
        cold->saveNew(b);
        check(read(a) == read(b),"Cached and fresh deployment bytes differ");
    }
};

void initial() {
    Case f;
    const auto generated = f.create();
    const auto empty=f.player();
    check(empty->stats().cache.state==Empty && !empty->stats().cache.writtenBytes && !fs::exists(f.cache),
          "Player populated a missing editor cache");
    f.identical(f.recipe,*empty);
    const auto bytes = generated->saveCacheNew(f.recipe,f.cache);
    check(bytes && bytes == fs::file_size(f.file),"Missing primed cache file");
    auto hit = f.open();
    check(hit->stats().cache.state == Hit && hit->stats().cache.acceptedBytes == bytes &&
          !hit->stats().cache.writtenBytes && !hit->stats().imagesDecoded && !hit->stats().chartsBaked,
          "The first open did not reuse project creation");
    f.identical(f.recipe,*hit);
    const auto stamp=fs::last_write_time(f.file)-std::chrono::hours(2);
    fs::last_write_time(f.file,stamp);
    const auto player=f.player();
    const auto& stats=player->stats();
    check(stats.cache.state==Hit && stats.cache.acceptedBytes==bytes && !stats.cache.writtenBytes &&
          !stats.imagesDecoded && !stats.chartsBaked && fs::last_write_time(f.file)==stamp,
          "Player did not reuse the exact verified conversion");
    f.identical(f.recipe,*player);
    reject([&] { generated->saveCacheNew(f.recipe,f.cache); });
    generated->saveNew(f.pack);
    auto packed = cc::Library::open(f.pack);
    reject([&] { packed->saveCacheNew(f.recipe,f.root/"Other"); });
    reject([&] { hit->saveCacheNew(f.directory/"Another.json",f.root/"Other"); });
    check(!fs::exists(f.root/"Other"),"Invalid cache seed created files");
}

void edits() {
    Case f;
    const cosmic::scene::PrefabInfo info{{std::byte{1}}, {std::byte{2}}, "Panel Ω"};
    f.options.selection.model = info;
    f.options.approximate = true;
    const auto original = f.create();
    check(original->stats().cache.state == Disabled && !fs::exists(f.cache),"Implicit cache activity");
    const auto first = f.open();
    const auto& miss = first->stats().cache;
    check(miss.state == Empty && !miss.acceptedBytes && !miss.writeFailed && miss.writtenBytes &&
          miss.writtenBytes == fs::file_size(f.file) && first->stats().imagesDecoded == 3,
          "Missing initial cache entry");
    f.identical(f.recipe,*first);
    const auto stamp = fs::last_write_time(f.file)-std::chrono::hours(3);
    fs::last_write_time(f.file,stamp);
    const auto prior = read(f.file);
    const auto cached = f.open();
    const auto& all = cached->stats();
    check(all.cache.state == Hit && all.cache.acceptedBytes == prior.size() && !all.cache.writtenBytes &&
          !all.cache.writeFailed && !all.chartsBaked && !all.imagesDecoded && all.meshesReused == 1 &&
          all.materialsReused == 2 && fs::last_write_time(f.file) == stamp && read(f.file) == prior &&
          cached->models().size() == 1 && cached->models()[0].info == info && cached->approximate() &&
          cc::Loader(1).readModel(f.recipe,*cached,0).objects().size() == cached->models()[0].objects,
          "Unchanged revision was rebuilt or lost its placement");
    f.identical(f.recipe,*cached);

    auto changed = [&](const fs::path& file, std::string bytes) {
        const auto before = fs::last_write_time(file);
        check(bytes.size() == fs::file_size(file),"Expected an edit of equal length");
        write(file,bytes);
        fs::last_write_time(file,before);
        const auto saved=read(f.file);
        const auto player=f.player();
        check(player->stats().cache.state==Changed && !player->stats().cache.writtenBytes &&
              !player->stats().meshesReused && !player->stats().materialsReused && read(f.file)==saved,
              "Player reused or replaced an editor conversion after a matching-timestamp change");
        f.identical(f.recipe,*player);
        auto revision = f.open();
        const auto& cache = revision->stats().cache;
        check(cache.state == Changed && cache.acceptedBytes && !cache.writeFailed && cache.writtenBytes &&
              cache.writtenBytes == fs::file_size(f.file),"Cache did not recognize matching-timestamp edit");
        f.identical(f.recipe,*revision);
        return revision;
    };
    const auto color = changed(f.source/f.texture,image(red));
    check(color->stats().imagesDecoded == 1 && !color->stats().chartsBaked &&
          color->material(1)->data->color[0] == 212 && first->material(1)->data->color[0] == 100,
          "Incorrect cached color dependency");
    const auto moved = changed(f.source/"Shape.bin",shape(-.9f));
    check(!moved->stats().imagesDecoded && moved->stats().chartsBaked == 1 &&
          !moved->stats().meshesReused,"Incorrect cached geometry dependency");
    const auto resized = changed(f.recipe,change(read(f.recipe),R"("textureSize": 16)",R"("textureSize": 32)"));
    check(resized->stats().imagesDecoded == 3 && !resized->stats().chartsBaked &&
          resized->textureSize() == 32,"Incorrect cached texture settings");
    const auto dense = changed(f.recipe,change(read(f.recipe),R"("chartDensity": 8.0)",R"("chartDensity": 4.0)"));
    check(!dense->stats().imagesDecoded && dense->stats().chartsBaked == 1 &&
          dense->chartDensity() == 4,"Incorrect cached chart settings");
    const auto renamed = changed(f.recipe,change(read(f.recipe),"Panel Ω","Glass Ω"));
    check(renamed->models()[0].info.name == "Glass Ω" && !renamed->stats().imagesDecoded &&
          !renamed->stats().chartsBaked,"Stale model placement metadata");
    check(f.open()->stats().cache.state == Hit,"Updated cache never settled");
}

void aliases() {
    Case f;
    f.create();
    cc::Loader loader(2);
    const auto initial = f.open();
    check(initial->models().empty(),"Unexpected v1 model");
    const auto name = "Source/Copy.gltf";
    write(f.directory/name,model());
    const auto recipe = f.directory/"Composition.json";
    const auto composed = loader.addSource(f.recipe,name,recipe);
    check(composed->stats().geometryStreams == 1 && composed->stats().pixelStreams == 2,
          "Fixture produced no aliases");
    for (auto state : {Changed,Hit}) {
        const auto next = loader.openCached(recipe,f.cache);
        check(next->stats().cache.state == state && next->stats().geometryStreams == 1 &&
              next->stats().pixelStreams == 2,"Cache discarded stream sharing");
        f.identical(recipe,*next);
    }
    const auto single = f.open();
    f.identical(f.recipe,*single);
    // A public pack can never become an accepted source conversion.
    single->saveNew(f.pack);
    auto packed = loader.open(f.pack);
    auto unseeded = loader.open(f.recipe,packed);
    check(packed->stats().packed && !unseeded->stats().meshesReused &&
          !unseeded->stats().materialsReused && unseeded->stats().cache.state == Disabled,
          "Deployment data supplied source conversions");
    reject([&] { loader.openCached(f.pack,f.cache); });
    reject([&] { loader.openCachedReadOnly(f.pack,f.cache); });
    const auto impostor = f.root/"Bad.cpack";
    write(impostor,read(f.file));
    reject([&] { loader.open(impostor,packed); });
    write(f.file,read(f.pack));
    check(f.open()->stats().cache.state == Unavailable && read(f.file) == read(f.pack),
          "Borrowed or overwritten public pack");
}

void compatibility() {
    Case f;
    f.options.selection.model = cosmic::scene::PrefabInfo{{std::byte{1}}, {std::byte{2}}, "Panel Ω"};
    f.create();
    f.open();
    const auto valid = read(f.file);
    // Construct a correctly checksummed envelope with an incompatible
    // compiler identity. Footer verification alone would accept it.
    auto rewrite = [&](size_t offset) {
        auto stale = valid;
        stale[offset] ^= 1;
        const auto start = stale.size()-32;
        const auto digest = cc::Digest::compute(std::string_view(stale).substr(0,start));
        stale.replace(start,32,reinterpret_cast<const char*>(digest.bytes.data()),32);
        write(f.file,stale);
        auto current = f.open();
        const auto& outcome = current->stats().cache;
        check(outcome.state == Rejected && outcome.writtenBytes == valid.size() && !outcome.writeFailed &&
              read(f.file) == valid && current->models().size() == 1,"Stale cache was not replaced");
        return current;
    };
    check(rewrite(8)->stats().imagesDecoded == 3,"Compiler mismatch reused cached data");
    // The first file index follows the marker, compiler hash and count.
    // A cached group may never point to a different source.
    check(rewrite(44)->models()[0].file == 1,"Invalid cached source link");
}

void corruption() {
    Case f;
    f.create();
    const auto first = f.open();
    const auto original = read(f.file);
    for (auto offset : {size_t(8),size_t(40),original.size()/2,original.size()-1,original.size()}) {
        auto damaged = original;
        if (offset == damaged.size()) damaged.resize(80);
        else damaged[offset] ^= 1;
        write(f.file,damaged);
        const auto player=f.player();
        check(player->stats().cache.state==Rejected && !player->stats().cache.writtenBytes &&
              player->digest()==first->digest() && read(f.file)==damaged,
              "Player accepted or rewrote a corrupt editor cache");
        auto recovered = f.open();
        const auto& outcome = recovered->stats().cache;
        check(outcome.state == Rejected && !outcome.acceptedBytes && outcome.writtenBytes == original.size() &&
              !outcome.writeFailed && read(f.file) == original && recovered->digest() == first->digest() &&
              recovered->stats().imagesDecoded == 3,"Damaged cache used or not regenerated");
        f.identical(f.recipe,*recovered);
    }
    const auto before = read(f.recipe);
    write(f.recipe,"{}");
    reject([&] { f.player(); });
    reject([&] { f.open(); });
    write(f.recipe,before);
    const auto buffer = f.source/"Shape.bin";
    write(buffer,shape(std::numeric_limits<float>::quiet_NaN()));
    reject([&] { f.open(); });
    fs::remove(buffer);
    reject([&] { f.player(); });
    reject([&] { f.open(); });
    check(read(f.file) == original,"Failed import replaced the last good revision");
    write(buffer,shape());
    std::stop_source cancelled;
    cancelled.request_stop();
    reject([&] { cc::Loader(2).openCachedReadOnly(f.recipe,f.cache,cancelled.get_token()); });
    reject([&] { cc::Loader(2).openCached(f.recipe,f.cache,cancelled.get_token()); });
    check(read(f.file) == original && f.open()->stats().cache.state == Hit,"Cancelled import changed cache");
}

void isolation() {
    Case f;
    const auto source = f.create();
    for (const auto& path : {f.directory,f.source,f.source/"Library",f.root/"Missing"/"Cache",f.original}) {
        const auto fallback = cc::Loader(2).openCached(f.recipe,path);
        check(fallback->stats().cache.state == Unavailable && fallback->digest() == source->digest() &&
              !fs::exists(path/"Content.cosmiccache"),"Invalid cache path touched");
    }
    fs::create_directory(f.cache);
    fs::create_directory(f.file);
    check(f.open()->stats().cache.state == Unavailable && fs::is_directory(f.file),"Replaced occupied directory");
    fs::remove(f.file);
    write(f.file,"Keep these bytes");
    check(f.open()->stats().cache.state == Unavailable && read(f.file) == "Keep these bytes",
          "Overwritten unrelated file");
    fs::remove(f.file);
    f.open();
    const auto link = f.root/"Unrelated";
    std::error_code error;
    fs::create_hard_link(f.file,link,error);
    if (!error) {
        check(f.player()->stats().cache.state == Unavailable,"Player used a hard-linked cache");
        check(f.open()->stats().cache.state == Unavailable && fs::equivalent(f.file,link),
              "An aliased cache file was used");
        std::cout << "Hard-link isolation verified\n";
    } else {
        // App containers and filesystems without links still run all
        // regular file, foreign directory and concurrent writer cases.
        if (error != std::errc::permission_denied && error != std::errc::operation_not_permitted &&
            error != std::errc::function_not_supported && error != std::errc::operation_not_supported)
            throw std::system_error(error);
        std::cout << "Hard-link fixture unavailable: " << error.message() << '\n';
        write(link,read(f.file));
    }
    fs::remove(f.file);
    fs::create_symlink(link,f.file,error);
    if (!error) {
        check(f.open()->stats().cache.state == Unavailable && fs::is_symlink(f.file),"Accepted cache link");
        fs::remove(f.file);
        std::cout << "Symlink isolation verified\n";
    }
    fs::create_directory_symlink(f.cache,f.root/"Alias",error);
    if (!error)
        check(cc::Loader(2).openCached(f.recipe,f.root/"Alias")->stats().cache.state == Unavailable,
              "Accepted cache directory link");
}

void concurrentWriters() {
    Case f;
    const auto source = f.create();
    std::vector<std::future<cc::LibraryPtr>> loads;
    for (int i = 0; i < 8; ++i)
        loads.push_back(std::async(std::launch::async,[&] { return f.open(); }));
    for (auto& task : loads)
        check(task.get()->digest() == source->digest(),"Contending cache changed source result");
    const auto result = f.open();
    check(result->stats().cache.state == Hit && std::distance(fs::directory_iterator(f.cache),{}) == 1,
          "Racing publishers left a partial file");
    f.identical(f.recipe,*result);
}
} // namespace

int main() {
    try {
        initial();
        edits();
        aliases();
        compatibility();
        corruption();
        isolation();
        concurrentWriters();
        std::cout << "Derived conversions match fresh imports across edits, damage, path conflicts and concurrent loads\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
