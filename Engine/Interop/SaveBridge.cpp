#include "SaveBridge.h"
#include <Core/Paths.hpp>
#include <Core/Utf8.h>
#include <Storage/SaveSlot.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>

struct CosmicSaveJob { std::stop_source source; };
struct CosmicSaveImage { cosmic::storage::SlotImage image; };

namespace {
using namespace cosmic::storage;
static_assert(sizeof(CosmicSaveTarget)==32 && sizeof(CosmicSaveRecord)==32);
static_assert(sizeof(CosmicSaveRevision)==48 && sizeof(CosmicSaveSummary)==64 && sizeof(CosmicSaveReceipt)==56);
static_assert(sizeof(GameId)==sizeof(CosmicSaveTarget::game) && sizeof(Digest)==sizeof(CosmicSaveRevision::digest));

thread_local char failure[384]{};

int32_t issue(int32_t code,const char* message) noexcept {
    const auto length=std::min(sizeof(failure)-1,std::strlen(message));
    std::memcpy(failure,message,length);
    failure[length]=0;
    return code;
}

int32_t status(SlotFailure kind) noexcept {
    switch (kind) {
    case SlotFailure::busy: return COSMIC_SAVE_BUSY;
    case SlotFailure::stale: return COSMIC_SAVE_STALE;
    case SlotFailure::corrupt: return COSMIC_SAVE_CORRUPT;
    case SlotFailure::incompatible: return COSMIC_SAVE_INCOMPATIBLE;
    case SlotFailure::layout: return COSMIC_SAVE_LAYOUT;
    case SlotFailure::limit: return COSMIC_SAVE_LIMIT;
    case SlotFailure::cancelled: return COSMIC_SAVE_CANCELLED;
    }
    return COSMIC_SAVE_INTERNAL;
}

int32_t run(auto action) noexcept {
    try {
        action();
        return COSMIC_SAVE_OK;
    } catch (const SlotError& error) {
        return issue(status(error.reason()),error.what());
    } catch (const std::bad_alloc&) {
        return issue(COSMIC_SAVE_MEMORY,"Out of memory handling game save");
    } catch (const std::length_error& error) {
        return issue(COSMIC_SAVE_LIMIT,error.what());
    } catch (const std::logic_error& error) {
        return issue(COSMIC_SAVE_INVALID,error.what());
    } catch (const std::system_error& error) {
        // Do not leak absolute user paths through the public tool protocol.
        std::snprintf(failure,sizeof(failure),"Local save I/O failed (system error %d)",error.code().value());
        return COSMIC_SAVE_IO;
    } catch (const std::runtime_error& error) {
        return issue(COSMIC_SAVE_IO,error.what());
    } catch (...) {
        return issue(COSMIC_SAVE_INTERNAL,"Unexpected save error");
    }
}

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid save arguments");
}

uint32_t payloadStart(uint32_t count) {
    return uint32_t(saveBytes(count,0)-sizeof(Digest));
}

std::stop_token token(const CosmicSaveJob* job) {
    if (!job) return {};
    if (job->source.stop_requested()) throw SlotError(SlotFailure::cancelled,"Save operation cancelled");
    return job->source.get_token();
}

struct Target {
    GameId id;
    uint32_t index;
    SaveLimits limits;

    explicit Target(const CosmicSaveTarget* input) {
        require(input && !input->reserved);
        std::memcpy(id.data(),input->game,id.size());
        index=input->slot;
        limits={input->maxRecords,input->maxBytes};
    }
    SaveSlot open(const char* root) const {
        require(root && *root && cosmic::validUtf8(root));
        return SaveSlot(cosmic::pathFromUtf8(root),id,index,limits);
    }
};

CosmicSaveRevision exportStamp(const SlotRevision& stamp) noexcept {
    CosmicSaveRevision result{stamp.latest,stamp.selected,{}};
    std::memcpy(result.digest,stamp.digest.data(),stamp.digest.size());
    return result;
}

void describeRows(const SaveView& view,CosmicSaveRecord* rows) {
    uint32_t offset{};
    for (uint32_t i=0;i<view.size();++i) {
        const auto row=view.at(i);
        const auto length=uint32_t(row.payload.size());
        rows[i]={row.key.type,row.key.owner,row.version,offset,length,0};
        offset+=length;
    }
}

void pack(const Target& destination,uint64_t serial,uint64_t tick,const CosmicSaveRecord* rows,
          uint32_t count,Buffer bytes) {
    SaveWriter writer(bytes,{destination.id,serial,tick,destination.index},count,destination.limits);
    const auto payload=bytes.subspan(payloadStart(count),bytes.size()-saveBytes(count,0));
    size_t cursor{};
    for (uint32_t i=0;i<count;++i) {
        const auto& record=rows[i];
        require(!record.reserved && record.offset==cursor && record.length<=payload.size()-cursor);
        writer.append({{record.type,record.owner},record.version,payload.subspan(cursor,record.length)});
        cursor+=record.length;
    }
    writer.finish();
}

} // namespace

uint32_t cosmic_save_api() { return COSMIC_SAVE_API; }
const char* cosmic_save_error() { return failure; }

int32_t cosmic_save_job(CosmicSaveJob** job) {
    if (job) *job=nullptr;
    return run([&]{
        require(job);
        *job=new CosmicSaveJob;
    });
}
void cosmic_save_cancel(CosmicSaveJob* job) {
    if (job) job->source.request_stop();
}
void cosmic_save_end(CosmicSaveJob* job) { delete job; }

int32_t cosmic_save_read(const char* root,const CosmicSaveTarget* target,
                         const CosmicSaveJob* job,CosmicSaveSummary* summary,CosmicSaveImage** image) {
    if (summary) *summary={};
    if (image) *image=nullptr;
    return run([&]{
        require(summary && image);
        const auto stop=token(job);
        auto loaded=Target(target).open(root).read(stop);
        if (!loaded) return;
        const auto& view=loaded.view();
        CosmicSaveSummary out{exportStamp(loaded.revision()),view.info().tick,view.size(),
                              uint32_t(loaded.bytes().size()-saveBytes(view.size(),0))};
        *image=new CosmicSaveImage{std::move(loaded)};
        *summary=out;
    });
}

int32_t cosmic_save_copy(const CosmicSaveImage* image,CosmicSaveRecord* rows,uint32_t count,
                         uint8_t* data,uint32_t payload) {
    return run([&]{
        require(image && (!count || rows) && (!payload || data));
        const auto& loaded=image->image;
        const auto& view=loaded.view();
        require(view.size()==count && loaded.bytes().size()==saveBytes(count,payload));
        describeRows(view,rows);
        if (payload) std::memcpy(data,loaded.bytes().data()+payloadStart(count),payload);
    });
}

void cosmic_save_close(CosmicSaveImage* image) { delete image; }

int32_t cosmic_save_layout(uint32_t count,uint32_t payload,uint32_t* start,uint32_t* total) {
    if (start) *start=0;
    if (total) *total=0;
    return run([&]{
        require(start && total && start!=total);
        const auto length=saveBytes(count,payload);
        *start=payloadStart(count);
        *total=uint32_t(length);
    });
}

int32_t cosmic_save_pack(const CosmicSaveTarget* target,uint64_t tick,const CosmicSaveRecord* rows,
                         uint32_t count,uint8_t* buffer,uint32_t total) {
    return run([&]{
        require(buffer && (!count || rows));
        pack(Target(target),1,tick,rows,count,{reinterpret_cast<std::byte*>(buffer),total});
    });
}

int32_t cosmic_save_unpack(const CosmicSaveTarget* target,const uint8_t* data,uint32_t total,
                           CosmicSaveRecord* rows,uint32_t capacity,CosmicSaveSummary* summary) {
    if (summary) *summary={};
    return run([&]{
        require(data && summary && (!capacity || rows));
        const Target destination(target);
        try {
            const SaveView view(Bytes(reinterpret_cast<const std::byte*>(data),total),destination.limits);
            if (view.info().game!=destination.id)
                throw SlotError(SlotFailure::incompatible,"Archive belongs to another game");
            if (view.size()>capacity) throw std::length_error("Archive directory exceeds the supplied capacity");
            describeRows(view,rows);
            *summary={{},view.info().tick,view.size(),uint32_t(total-saveBytes(view.size(),0))};
        } catch (const std::invalid_argument& error) {
            throw SlotError(SlotFailure::corrupt,error.what());
        }
    });
}

int32_t cosmic_save_commit(const char* root,const CosmicSaveTarget* target,const CosmicSaveJob* job,
                           const CosmicSaveRevision* expected,uint64_t tick,const CosmicSaveRecord* rows,
                           uint32_t count,uint8_t* buffer,uint32_t total,CosmicSaveReceipt* receipt) {
    if (receipt) *receipt={};
    return run([&]{
        require(receipt && expected && buffer && (!count || rows));
        const auto stop=token(job);
        const Target destination(target);
        auto slot=destination.open(root);
        SlotRevision stamp{expected->latest,expected->selected,{}};
        std::memcpy(stamp.digest.data(),expected->digest,stamp.digest.size());
        Buffer bytes(reinterpret_cast<std::byte*>(buffer),total);
        pack(destination,stamp.next(),tick,rows,count,bytes);
        const auto result=slot.commit(stamp,bytes,stop);
        *receipt={exportStamp(result.revision),result.syncPending,result.cleanupPending};
    });
}
