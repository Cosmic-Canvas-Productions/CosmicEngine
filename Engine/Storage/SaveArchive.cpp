#include "SaveArchive.hpp"
#include "ArchiveCheck.h"
#include <Core/Utf8.h>
#include <blake3.h>

#include <algorithm>
#include <string_view>

namespace cosmic::storage {
namespace {
// Fixed byte offsets, independent of host alignment or packing. The
// BLAKE3 trailer covers the header, directory and complete payload.
constexpr std::string_view magic="COSMSAVE";
constexpr uint32_t format=1;
constexpr size_t headerBytes=64,entryBytes=32,trailerBytes=32;
static_assert(BLAKE3_OUT_LEN==trailerBytes && sizeof(Digest)==trailerBytes);
static_assert(sizeof(GameId)==16 && magic.size()==8);

Digest checksum(Bytes source) noexcept {
    Digest digest;
    blake3_hasher hash;
    blake3_hasher_init(&hash);
    blake3_hasher_update(&hash,source.data(),source.size());
    blake3_hasher_finalize(&hash,reinterpret_cast<uint8_t*>(digest.data()),digest.size());
    return digest;
}

void validate(const SaveInfo& info) {
    if (info.game==GameId{} || !info.serial)
        throw std::invalid_argument("A save needs a game identity and nonzero serial");
}

void requireRecord(SaveKey previous,SaveKey key,uint32_t version) {
    if (!key.type || key<=previous || !version)
        throw std::invalid_argument("Expected unique ordered save keys with nonzero types and versions");
}

size_t directoryEnd(uint32_t count) noexcept {
    return headerBytes+size_t(count)*entryBytes;
}

SaveKey keyAt(const std::byte* p) noexcept {
    return {detail::load<uint64_t>(p),detail::load<uint64_t>(p+8)};
}
} // namespace

bool detail::damagedImage(Bytes file) noexcept {
    if (file.size()>=12 && std::memcmp(file.data(),magic.data(),magic.size())==0 &&
        detail::load<uint32_t>(file.data()+8)!=format)
        return false;
    if (file.size()<trailerBytes) return true;
    const auto body=file.first(file.size()-trailerBytes);
    return std::memcmp(file.data()+body.size(),checksum(body).data(),trailerBytes)!=0;
}

std::string_view BinaryInput::text(uint32_t maxBytes) {
    auto copy=*this;
    const auto length=copy.get<uint32_t>();
    if (length>maxBytes) throw std::length_error("Saved text exceeds the byte limit");
    const auto data=copy.take(length);
    const std::string_view value(reinterpret_cast<const char*>(data.data()),data.size());
    if (!validUtf8(value)) throw std::invalid_argument("Invalid UTF-8 in saved text");
    *this=copy;
    return value;
}

void BinaryOutput::text(std::string_view value,uint32_t maxBytes) {
    if (value.size()>maxBytes || rest.size()<4 || value.size()>rest.size()-4)
        throw std::length_error("Saved text exceeds the byte limit or output size");
    if (!validUtf8(value)) throw std::invalid_argument("Invalid UTF-8 in saved text");
    if (!value.empty()) std::memmove(rest.data()+4,value.data(),value.size());
    detail::store(rest.data(),uint32_t(value.size()));
    rest=rest.subspan(4+value.size());
}

size_t saveBytes(uint32_t records,size_t payloadBytes,SaveLimits limits) {
    if (records>std::min(limits.records,SaveLimits::maxRecords))
        throw std::length_error("Too many save records");
    const auto fixed=directoryEnd(records)+trailerBytes;
    const auto maximum=std::min(limits.bytes,SaveLimits::maxBytes);
    if (fixed>maximum || payloadBytes>maximum-fixed)
        throw std::length_error("Save exceeds the byte limit");
    return fixed+payloadBytes;
}

SaveWriter::SaveWriter(Buffer output,SaveInfo info,uint32_t records,SaveLimits limits)
    : data(output),count(records) {
    validate(info);
    const auto fixed=saveBytes(count,0,limits);
    if (data.size()<fixed || data.size()>std::min(limits.bytes,SaveLimits::maxBytes))
        throw std::length_error("Save buffer size is outside the limits");

    auto* p=data.data();
    // Invalidate a reused buffer until every record has been written.
    std::memset(p,0,magic.size());
    detail::store(p+8,format);
    detail::store(p+12,count);
    std::memcpy(p+16,info.game.data(),info.game.size());
    detail::store(p+32,info.serial);
    detail::store(p+40,info.tick);
    detail::store(p+48,info.slot);
    detail::store(p+52,uint32_t{0});
    detail::store(p+56,uint64_t(data.size()));
    cursor=directoryEnd(count);
}

Buffer SaveWriter::begin(SaveKey key,uint32_t version,size_t size) {
    if (sealed || filling || written==count) throw std::logic_error("No save record can begin");
    requireRecord(previous,key,version);
    if (size>data.size()-trailerBytes-cursor) throw std::length_error("Save record does not fit");
    filling=true;
    return data.subspan(cursor,size);
}

void SaveWriter::commit(SaveKey key,uint32_t version,size_t size) noexcept {
    auto* p=data.data()+directoryEnd(written);
    detail::store(p,key.type);
    detail::store(p+8,key.owner);
    detail::store(p+16,version);
    detail::store(p+20,uint32_t(size));
    detail::store(p+24,uint64_t(cursor));
    previous=key;
    cursor+=size;
    ++written;
    filling=false;
}

Digest SaveWriter::finish() {
    if (sealed || filling || written!=count || cursor!=data.size()-trailerBytes)
        throw std::logic_error("Incomplete or previously sealed save");
    std::memcpy(data.data(),magic.data(),magic.size());
    const auto result=checksum(data.first(cursor));
    std::memcpy(data.data()+cursor,result.data(),result.size());
    sealed=true;
    return result;
}

SaveView::SaveView(Bytes file,SaveLimits limits) : data(file) {
    if (file.size()<headerBytes+trailerBytes || file.size()>std::min(limits.bytes,SaveLimits::maxBytes))
        throw std::length_error("Save length is outside the limits");
    const auto* p=file.data();
    if (std::memcmp(p,magic.data(),magic.size()) || detail::load<uint32_t>(p+8)!=format)
        throw std::invalid_argument("Unknown save format");
    count=detail::load<uint32_t>(p+12);
    if (file.size()<saveBytes(count,0,limits) || detail::load<uint64_t>(p+56)!=file.size() ||
        detail::load<uint32_t>(p+52)!=0)
        throw std::invalid_argument("Invalid save header");
    std::memcpy(metadata.game.data(),p+16,metadata.game.size());
    metadata.serial=detail::load<uint64_t>(p+32);
    metadata.tick=detail::load<uint64_t>(p+40);
    metadata.slot=detail::load<uint32_t>(p+48);
    validate(metadata);

    const auto end=file.size()-trailerBytes;
    sum=checksum(file.first(end));
    if (std::memcmp(p+end,sum.data(),sum.size())) throw std::invalid_argument("Save checksum mismatch");
    size_t cursor=directoryEnd(count);
    SaveKey previous{};
    for (uint32_t i=0;i<count;++i) {
        const auto* entry=p+directoryEnd(i);
        const auto key=keyAt(entry);
        requireRecord(previous,key,detail::load<uint32_t>(entry+16));
        const auto length=detail::load<uint32_t>(entry+20);
        if (detail::load<uint64_t>(entry+24)!=cursor || length>end-cursor)
            throw std::invalid_argument("Invalid save record range");
        cursor+=length;
        previous=key;
    }
    if (cursor!=end) throw std::invalid_argument("Unclaimed save bytes");
}

SaveRecord SaveView::record(uint32_t index) const noexcept {
    const auto* p=data.data()+directoryEnd(index);
    return {keyAt(p),detail::load<uint32_t>(p+16),
            data.subspan(size_t(detail::load<uint64_t>(p+24)),detail::load<uint32_t>(p+20))};
}

SaveRecord SaveView::at(uint32_t index) const {
    if (index>=count) throw std::out_of_range("Unknown save record");
    return record(index);
}

std::optional<SaveRecord> SaveView::find(SaveKey key) const noexcept {
    uint32_t low{},high=count;
    while (low<high) {
        const auto middle=low+(high-low)/2;
        const auto candidate=keyAt(data.data()+directoryEnd(middle));
        if (candidate<key) low=middle+1;
        else if (candidate>key) high=middle;
        else return record(middle);
    }
    return {};
}

} // namespace cosmic::storage
