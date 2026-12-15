#include "ContentFixture.hpp"
#include <Content/Images.h>
#include <Core/Diagnostics.hpp>

#include <cstring>
#include <iostream>

extern "C" void client_digest(const void* data, size_t size, uint8_t* output);

namespace {
using namespace content_test;

void validateAliases() {
    Fixture fixture;
    const auto base = fixture.create();
    const auto& folder = fixture.directory;
    write(fixture.source/"Second.gltf",model());
    cc::Loader loader;
    const auto extended = loader.addSource(fixture.recipe,"Source/Second.gltf",folder/"Both.json",{},base);
    extended->saveNew(fixture.pack);
    const auto packed = read(fixture.pack);
    check(packed[7] == 3,"Expected a shared payload");
    const auto rejectChange = [&](size_t offset, uint32_t value, const char* message) {
        std::string changed = packed;
        const auto limit = changed.size()-32;
        check(offset < limit && sizeof(value) <= limit-offset,"Bad pack fixture");
        std::memcpy(changed.data()+offset,&value,sizeof(value));
        client_digest(changed.data(),limit,reinterpret_cast<uint8_t*>(changed.data()+limit));
        write(fixture.root/"Corrupt.cpack",changed);
        try { loader.open(fixture.root/"Corrupt.cpack"); }
        catch (const std::invalid_argument& error) {
            check(std::string_view(error.what()) == message,"Wrong cause for alias rejection");
            return;
        }
        throw std::runtime_error("Invalid alias accepted");
    };
    const auto record = [&](const cc::Digest& digest) {
        std::string_view key(reinterpret_cast<const char*>(digest.bytes.data()),32);
        const auto offset = packed.rfind(key);
        check(offset != packed.npos,"Missing packed digest");
        return offset+32;
    };
    const auto shape = record(extended->mesh(2)->origin.inputs);
    const auto paint = record(extended->material(4)->origin.inputs);
    // Two 64-bit material IDs follow the length after a mesh digest.
    // Three channel hashes precede a material owner.
    rejectChange(shape+4+16,2,"Invalid packed geometry owner");
    rejectChange(shape-4,17,"Inconsistent packed mesh alias");
    rejectChange(paint+3*32,4,"Invalid packed material owner");
    rejectChange(paint+3*32,2,"Inconsistent packed material alias");
    rejectChange(paint+3*32,0,"Inconsistent packed material alias");
}

void imageBudget() {
    // Fail every allocation in a real PNG decode and sRGB resize, then
    // decode again on this thread. No allocation may cross either call.
    struct Fault final : std::pmr::memory_resource {
        size_t requests{}, failAt{};
        void* do_allocate(size_t size, size_t alignment) override {
            if (++requests == failAt) throw std::bad_alloc();
            return std::pmr::new_delete_resource()->allocate(size,alignment);
        }
        void do_deallocate(void* ptr, size_t size, size_t alignment) override {
            std::pmr::new_delete_resource()->deallocate(ptr,size,alignment);
        }
        bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
            return &other == this;
        }
    } fault;
    cosmic::TrackingResource scratch(4*1024*1024,&fault);
    std::array<uint8_t,16*16*4> result{};
    const auto decode = [&] {
        fault.requests = 0;
        cc::detail::decodeTexture(blue,result,16,true,true,scratch,{});
    };
    decode();
    const auto reference = result;
    const auto count = fault.requests;
    check(count && !scratch.stats().bytes,"Unaccounted codec memory");
    for (size_t i = 1; i <= count; ++i) {
        fault.failAt = i;
        try { decode(); throw std::runtime_error("Missed a codec allocation failure"); }
        catch (const std::bad_alloc&) {}
        check(!scratch.stats().bytes && scratch.stats().failures == i,"Leaked failed codec allocation");
        fault.failAt = 0;
        result.fill(0);
        decode();
        check(!scratch.stats().bytes && result == reference,"Cannot recover from codec allocation failure");
    }
}

} // namespace

int main() {
    try {
        imageBudget();
        validateAliases();
        // Pull the complete importer into the same process as the client
        // codecs. Compare the client's hash of the input with our SIMD path.
        Fixture fixture;
        const auto library = fixture.create();
        const auto data = read(fixture.recipe);
        cc::Digest digest;
        client_digest(data.data(),data.size(),digest.bytes.data());
        check(digest == library->files()[0].digest,"Client and engine disagree on file contents");
        std::cout << "Codec allocation faults, independent client linkage and digest matched\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

