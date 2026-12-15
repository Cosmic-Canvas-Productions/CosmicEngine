#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

namespace cosmic::scene {

// The same layout describes a deletion in the expanded document and
// its exact undo. Validate once before changing storage. Consecutive
// slots need no backing vector, even with MSVC checked iterators.
class SlotSet final {
public:
    const uint32_t first,count;

    template<class Records>
    SlotSet(const Records& rows, uint32_t expanded)
        : first(rows.front().slot), count(uint32_t(rows.size())) {
        if (count > expanded || first > expanded-count || rows.back().slot >= expanded)
            throw std::logic_error("Invalid history range");
        if (rows.back().slot != first+count-1) positions.emplace().reserve(count);
        for (uint32_t i=0; i<count; ++i) {
            if (i && rows[i].slot <= rows[i-1].slot) throw std::logic_error("Invalid history record order");
            if (positions) positions->push_back(rows[i].slot);
        }
    }

    bool adjacent() const noexcept { return !positions; }
    uint32_t operator[](uint32_t i) const noexcept { return positions ? (*positions)[i] : first+i; }
    bool contains(uint32_t slot) const noexcept {
        if (slot < first) return false;
        return positions ? std::ranges::binary_search(*positions,slot) : slot < first+count;
    }

    // Retained runs are identical for object arrays, transform storage
    // and packed component indices. Keep each move clear of unread rows.
    template<class Move>
    void moveRuns(uint32_t expanded, bool inserting, Move move) const noexcept {
        if (!positions) {
            const auto length=expanded-first-count;
            if (length) move(inserting ? first : first+count,inserting ? first+count : first,length);
            return;
        }
        if (inserting) {
            auto write=expanded;
            auto read=write-count;
            for (auto it=positions->rbegin(); it!=positions->rend(); ++it) {
                const auto length=write-*it-1;
                read-=length;
                if (length) move(read,*it+1,length);
                write=*it;
            }
        } else {
            auto write=first;
            auto read=write+1;
            for (uint32_t i=1;i<=count;++i) {
                const auto gap=i==count ? expanded : (*positions)[i];
                const auto length=gap-read;
                if (length) move(read,write,length);
                write+=length;
                read=gap+1;
            }
        }
    }

    // The caller has already grown the array to its expanded size.
    template<class Array>
    void open(Array& rows) const noexcept {
        moveRuns(uint32_t(rows.size()),true,[&](uint32_t from,uint32_t to,uint32_t size) {
            std::move_backward(rows.begin()+from,rows.begin()+from+size,rows.begin()+to+size);
        });
    }

    template<class Array>
    void close(Array& rows) const noexcept {
        moveRuns(uint32_t(rows.size()),false,[&](uint32_t from,uint32_t to,uint32_t size) {
            std::move(rows.begin()+from,rows.begin()+from+size,rows.begin()+to);
        });
        rows.resize(rows.size()-count);
    }

private:
    std::optional<std::vector<uint32_t>> positions;
};

} // namespace cosmic::scene
