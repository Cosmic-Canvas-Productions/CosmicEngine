#pragma once

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace cosmic::scene {

using AssetId = uint64_t;

// Ordered IDs with value semantics. Copying an object, including a
// prefab or undo record, does not copy an unchanged list. Never hand a
// writer a mutable pointer. Append can fill unused space in a private
// allocation. It cannot change data observable through another copy.
class AssetIds {
public:
    using value_type = AssetId;
    using const_iterator = const AssetId*;

    AssetIds() noexcept = default;
    AssetIds(std::initializer_list<AssetId> ids) : AssetIds(std::span<const AssetId>(ids)) {}
    AssetIds(const std::vector<AssetId>& ids) : AssetIds(std::span<const AssetId>(ids)) {}
    explicit AssetIds(std::span<const AssetId> ids) {
        if (ids.empty()) return;
        reserve(ids.size());
        std::ranges::copy(ids,storage.get());
        count=allocated;
    }

    AssetIds(const AssetIds&) noexcept = default;
    AssetIds& operator=(const AssetIds&) noexcept = default;
    AssetIds(AssetIds&& other) noexcept { swap(other); }
    AssetIds& operator=(AssetIds&& other) noexcept {
        if (this!=&other) {
            AssetIds next(std::move(other));
            swap(next);
        }
        return *this;
    }
    void swap(AssetIds& other) noexcept {
        storage.swap(other.storage);
        std::swap(count,other.count);
        std::swap(allocated,other.allocated);
    }

    size_t size() const noexcept { return count; }
    size_t capacity() const noexcept { return allocated; }
    bool empty() const noexcept { return count==0; }
    const AssetId* data() const noexcept { return storage.get(); }
    const_iterator begin() const noexcept { return data(); }
    const_iterator end() const noexcept { return count ? data()+count : data(); }
    const AssetId& operator[](size_t i) const noexcept { return storage[i]; }
    const AssetId& front() const noexcept { return *data(); }
    const AssetId& back() const noexcept { return storage[count-1]; }

    void clear() noexcept { *this=AssetIds{}; }
    void reserve(size_t amount) {
        if (amount>allocated) grow(amount);
    }
    void push_back(AssetId value) {
        if (count==allocated) grow(size_t(count)+count/2+1);
        else if (storage.use_count()!=1) grow(allocated);
        storage[count++]=value;
    }
    void replace(size_t index,AssetId value) {
        if (index>=count) throw std::out_of_range("Invalid asset slot");
        if (storage[index]==value) return;
        if (storage.use_count()!=1) grow(allocated);
        storage[index]=value;
    }
    template<std::contiguous_iterator I>
    void assign(I first,I last) {
        *this=AssetIds(std::span<const AssetId>(first,last));
    }

    bool operator==(const AssetIds& other) const noexcept {
        return count==other.count && (data()==other.data() || std::ranges::equal(*this,other));
    }
    bool operator==(const std::vector<AssetId>& other) const noexcept {
        return std::ranges::equal(*this,other);
    }

private:
    std::shared_ptr<AssetId[]> storage;
    uint32_t count{}, allocated{};

    void grow(size_t amount) {
        if (amount>std::numeric_limits<uint32_t>::max()) throw std::length_error("Too many asset IDs");
        auto fresh=std::make_shared_for_overwrite<AssetId[]>(amount);
        if (count) std::copy_n(data(),count,fresh.get());
        storage=std::move(fresh);
        allocated=uint32_t(amount);
    }
};

} // namespace cosmic::scene
