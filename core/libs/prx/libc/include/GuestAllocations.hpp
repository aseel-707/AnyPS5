#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_GUESTALLOCATIONS_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_GUESTALLOCATIONS_HPP

#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

namespace GuestAllocations {

struct Range {
    std::uint64_t address;
    std::size_t bytes;
    bool readable;
    bool writable;
    std::uint64_t allocationAddress;
    std::size_t allocationBytes;
    bool releasable = true;
    bool gpu = false;
    std::uint64_t backingSerial = 0;
    bool gpuWritable = false;
    std::uint64_t mappingSerial = backingSerial;

    bool HostReadable() const noexcept { return readable || gpu; }
    bool HostWritable() const noexcept { return writable || gpuWritable; }
};

class RangeList {
public:
    using Element = std::shared_ptr<const Range>;
    using Block = std::vector<Element>;

    class const_iterator {
    public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type = Element;
        using difference_type = std::ptrdiff_t;
        using pointer = const Element*;
        using reference = const Element&;

        const_iterator() = default;
        explicit const_iterator(const Element* const* slot) : slot(slot) {}

        reference operator*() const { return **slot; }
        pointer operator->() const { return *slot; }
        reference operator[](difference_type offset) const { return *slot[offset]; }
        const_iterator& operator++() {
            ++slot;
            return *this;
        }
        const_iterator operator++(int) { return const_iterator(slot++); }
        const_iterator& operator--() {
            --slot;
            return *this;
        }
        const_iterator operator--(int) { return const_iterator(slot--); }
        const_iterator& operator+=(difference_type offset) {
            slot += offset;
            return *this;
        }
        const_iterator& operator-=(difference_type offset) {
            slot -= offset;
            return *this;
        }
        friend const_iterator operator+(const_iterator from, difference_type offset) { return from += offset; }
        friend const_iterator operator+(difference_type offset, const_iterator from) { return from += offset; }
        friend const_iterator operator-(const_iterator from, difference_type offset) { return from -= offset; }
        friend difference_type operator-(const const_iterator& left, const const_iterator& right) { return left.slot - right.slot; }
        friend bool operator==(const const_iterator& left, const const_iterator& right) = default;
        friend std::strong_ordering operator<=>(const const_iterator& left, const const_iterator& right) = default;

    private:
        const Element* const* slot = nullptr;
    };

    RangeList() = default;
    explicit RangeList(Block ranges) : RangeList(std::vector<std::shared_ptr<const Block>>{std::make_shared<const Block>(std::move(ranges))}) {}
    explicit RangeList(std::vector<std::shared_ptr<const Block>> parts) : blocks(std::move(parts)) {
        std::size_t count = 0;
        for (const auto& block : blocks) count += block->size();
        slots.reserve(count);
        for (const auto& block : blocks) {
            for (const auto& range : *block) slots.push_back(&range);
        }
    }

    const_iterator begin() const { return const_iterator(slots.data()); }
    const_iterator end() const { return const_iterator(slots.data() + slots.size()); }
    std::size_t size() const { return slots.size(); }
    bool empty() const { return slots.empty(); }
    const Element& operator[](std::size_t index) const { return *slots[index]; }
    const Element& front() const { return *slots.front(); }
    const Element& back() const { return *slots.back(); }

private:
    std::vector<std::shared_ptr<const Block>> blocks;
    std::vector<const Element*> slots;
};

class Lease {
public:
    using Ranges = std::vector<std::shared_ptr<const Range>>;
    using value_type = Ranges::value_type;
    using const_iterator = RangeList::const_iterator;
    using iterator = const_iterator;

    Lease() = default;
    explicit Lease(std::shared_ptr<const RangeList> ranges) : ranges(std::move(ranges)) {}

    const_iterator begin() const { return held().begin(); }
    const_iterator end() const { return held().end(); }
    std::size_t size() const { return held().size(); }
    bool empty() const { return held().empty(); }
    const value_type& operator[](std::size_t index) const { return held()[index]; }
    const value_type& front() const { return held().front(); }
    const value_type& back() const { return held().back(); }
    void clear() { ranges.reset(); }
    const std::shared_ptr<const RangeList>& Snapshot() const { return ranges; }

private:
    const RangeList& held() const {
        static const RangeList none;
        return ranges != nullptr ? *ranges : none;
    }

    std::shared_ptr<const RangeList> ranges;
};
using Mapped = std::vector<std::weak_ptr<const Range>>;
using Spans = std::vector<std::pair<std::uintptr_t, std::size_t>>;

extern "C" {
void* GuestAllocationsBegin_nid_postfix();
void GuestAllocationsRegisterMainImage_nid_postfix(void* mutation);
void GuestAllocationsRegisterImage_nid_postfix(void* mutation, const void* image);
void GuestAllocationsUnregisterImage_nid_postfix(void* mutation, const void* image);
void GuestAllocationsEnd_nid_postfix(void* mutation) noexcept;
void GuestAllocationsAdd_nid_postfix(void* mutation, void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu);
void GuestAllocationsAddGpu_nid_no_patch(void* mutation, void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, bool gpuWritable);
void GuestAllocationsRequireUnpinned_nid_postfix(void* mutation, const void* pointer, std::size_t bytes);
std::chrono::steady_clock::time_point GuestAllocationsPinDeadline_nid_postfix();
bool GuestAllocationsWaitedForPins_nid_postfix(void* mutation, const std::pair<std::uintptr_t, std::size_t>* spans, std::size_t count, std::chrono::steady_clock::time_point deadline);
void GuestAllocationsCarryPin_nid_no_patch(const std::shared_ptr<const Range>& part);
void GuestAllocationsRequireAvailable_nid_postfix(void* mutation, const void* pointer, std::size_t bytes);
bool GuestAllocationsCovers_nid_postfix(void* mutation, const void* pointer, std::size_t bytes);
void GuestAllocationsTrimToRegistered_nid_postfix(void* mutation, std::size_t page, const void** pointer, std::size_t* bytes);
void GuestAllocationsGuestPages_nid_postfix(std::uintptr_t address, std::size_t bytes, std::size_t page, std::uintptr_t* first, std::uintptr_t* end);
bool GuestAllocationsOverlaps_nid_postfix(void* mutation, const void* pointer, std::size_t bytes);
bool GuestAllocationsForRegistered_nid_postfix(void* mutation, const void* pointer, std::size_t bytes, const std::function<void(const void*, std::size_t)>& visit);
Range GuestAllocationsFind_nid_postfix(void* mutation, const void* pointer);
std::shared_ptr<const Range> GuestAllocationsMutationLookup_nid_no_patch(void* mutation, std::uintptr_t address);
std::size_t GuestAllocationsUsableSize_nid_no_patch(const void* pointer);
void GuestAllocationsRemove_nid_postfix(void* mutation, const void* pointer);
void GuestAllocationsRollbackRemove_nid_no_patch(void* mutation, const void* pointer) noexcept;
bool GuestAllocationsTryRemove_nid_no_patch(void* mutation, const void* pointer);
void GuestAllocationsResize_nid_no_patch(void* mutation, void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu);
void GuestAllocationsProtect_nid_postfix(void* mutation, const void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, const std::function<void()>& apply);
bool GuestAllocationsKeepsRights_nid_no_patch(void* mutation, const void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, bool gpuWritable);
void GuestAllocationsProtectGpu_nid_no_patch(void* mutation, const void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, bool gpuWritable, const std::function<void()>& apply);
void GuestAllocationsUnmap_nid_postfix(void* mutation, const void* pointer, std::size_t bytes, const std::function<void(const void*, std::size_t, const void*, bool)>& apply);
bool GuestAllocationsUnmapIfSerial_nid_no_patch(void* mutation, const void* pointer, std::size_t bytes, std::uint64_t mappingSerial, const std::function<void(const void*, std::size_t, const void*, bool)>& apply);
void* GuestAllocationsPrepareUnmapIfSerial_nid_no_patch(void* mutation, const void* pointer, std::size_t bytes, std::uint64_t mappingSerial);
std::size_t GuestAllocationsSerialUnmapCount_nid_no_patch(const void* prepared) noexcept;
void GuestAllocationsSerialUnmapPiece_nid_no_patch(const void* prepared, std::size_t index, void** address, std::size_t* bytes, void** allocation, bool* last) noexcept;
void GuestAllocationsCommitSerialUnmapPiece_nid_no_patch(void* mutation, void* prepared, std::size_t index) noexcept;
void GuestAllocationsNotifySerialUnmap_nid_no_patch(void* prepared);
void GuestAllocationsDestroySerialUnmap_nid_no_patch(void* prepared) noexcept;
void* GuestAllocationsPrepareReplace_nid_no_patch(void* mutation, void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, bool gpuWritable);
void GuestAllocationsCommitReplace_nid_no_patch(void* mutation, void* prepared, bool insertNew, void (*onUnmapPiece)(std::uintptr_t, std::size_t) noexcept) noexcept;
void GuestAllocationsNotifyReplaceUnmap_nid_no_patch(void* prepared);
void GuestAllocationsDestroyReplace_nid_no_patch(void* prepared) noexcept;
Lease GuestAllocationsAcquire_nid_postfix();
Lease GuestAllocationsAcquireMapped_nid_no_patch(const Mapped& mapped);
Lease GuestAllocationsAcquireAll_nid_postfix();
Lease GuestAllocationsAcquireRegistered_nid_postfix();
std::uint64_t GuestAllocationsRegisteredReadableEnd_nid_postfix(std::uint64_t address, std::uint64_t bytes, std::vector<Range>* pieces);
std::shared_ptr<const Range> GuestAllocationsLookup_nid_postfix(std::uintptr_t address, bool next);
std::shared_ptr<const Range> GuestAllocationsPinReadable_nid_no_patch(std::uintptr_t address, std::size_t bytes);
std::shared_ptr<const Range> GuestAllocationsReadablePart_nid_no_patch(std::uintptr_t address, std::size_t bytes);
bool GuestAllocationsRetiring_nid_no_patch();
std::uint64_t GuestAllocationsRetiringLapsesForTest_nid_no_patch();
void GuestAllocationsLookupEach_nid_postfix(const std::uintptr_t* addresses, std::size_t count, std::shared_ptr<const Range>* ranges);
std::uint64_t GuestAllocationsRegisteredReadableRunEnd_nid_postfix(std::uint64_t address, std::uint64_t bytes);
// Changes whenever a mutation ends, so callers can cache facts about guest mappings between changes.
std::uint64_t GuestAllocationsGeneration_nid_postfix();
std::uint64_t GuestAllocationsMapGeneration_nid_postfix();
// Precise invalidation for such caches: the callback runs, after the generation changed, for every
// range whose mapping or protection changed (registry mutations and guest heap decommits).
void GuestAllocationsSetInvalidator_nid_postfix(void (*callback)(std::uintptr_t address, std::size_t bytes));
void GuestAllocationsInvalidate_nid_postfix(std::uintptr_t address, std::size_t bytes);
bool GuestAllocationsChangesSince_nid_no_patch(std::uint64_t since, std::vector<std::pair<std::uint64_t, std::uint64_t>>& spans, std::uint64_t& current, std::vector<std::pair<std::uint64_t, std::uint64_t>>* retiring = nullptr);
// A mutation of a range that GPU work still leases waits for the lease (RequireUnpinned). The
// waiter, set by the GPU driver, is called on the mutating thread with the registry lock released
// and finishes the GPU work that holds leases; it returns whether it finished any (a round that found
// nothing to wait for counts against the same bound as a plain spin). Without one the mutation spins
// until the lease is dropped by another thread.
void GuestAllocationsSetPinWaiter_nid_postfix(bool (*callback)(std::uintptr_t address, std::size_t bytes));
void GuestAllocationsSetLeaseCacheDropper_nid_no_patch(void (*callback)(std::uintptr_t address, std::size_t bytes)) noexcept;
void GuestAllocationsSetGpuMapObserver_nid_postfix(void (*callback)(const Mapped& ranges, std::uint64_t generation));
void GuestAllocationsSetUnmapObserver_nid_postfix(void (*callback)(std::uintptr_t address, std::size_t bytes));
bool GuestAllocationsUnmapObservedForTest_nid_postfix();
void GuestAllocationsNoteGpuMapping_nid_postfix(void* mutation, const void* pointer, std::size_t bytes);
}

class Mutation {
public:
    class PreparedReplace {
    public:
        PreparedReplace() = default;
        PreparedReplace(void* mutationHandle, void* state) noexcept : mutationHandle(mutationHandle), state(state) {}
        ~PreparedReplace() noexcept {
            if (state != nullptr) GuestAllocationsDestroyReplace_nid_no_patch(state);
        }
        PreparedReplace(const PreparedReplace&) = delete;
        PreparedReplace& operator=(const PreparedReplace&) = delete;
        PreparedReplace(PreparedReplace&& other) noexcept
            : mutationHandle(std::exchange(other.mutationHandle, nullptr)), state(std::exchange(other.state, nullptr)) {}
        PreparedReplace& operator=(PreparedReplace&& other) noexcept {
            if (this != &other) {
                if (state != nullptr) GuestAllocationsDestroyReplace_nid_no_patch(state);
                mutationHandle = std::exchange(other.mutationHandle, nullptr);
                state = std::exchange(other.state, nullptr);
            }
            return *this;
        }
        void Commit(void (*onUnmapPiece)(std::uintptr_t, std::size_t) noexcept = nullptr) noexcept {
            GuestAllocationsCommitReplace_nid_no_patch(mutationHandle, state, true, onUnmapPiece);
        }
        void CommitUnmapOnly(void (*onUnmapPiece)(std::uintptr_t, std::size_t) noexcept = nullptr) noexcept {
            GuestAllocationsCommitReplace_nid_no_patch(mutationHandle, state, false, onUnmapPiece);
        }
        void NotifyUnmap() { GuestAllocationsNotifyReplaceUnmap_nid_no_patch(state); }

    private:
        void* mutationHandle = nullptr;
        void* state = nullptr;
    };

    class PreparedSerialUnmap {
    public:
        PreparedSerialUnmap() = default;
        PreparedSerialUnmap(void* mutationHandle, void* state) noexcept : mutationHandle(mutationHandle), state(state) {}
        ~PreparedSerialUnmap() noexcept {
            if (state != nullptr) GuestAllocationsDestroySerialUnmap_nid_no_patch(state);
        }
        PreparedSerialUnmap(const PreparedSerialUnmap&) = delete;
        PreparedSerialUnmap& operator=(const PreparedSerialUnmap&) = delete;
        PreparedSerialUnmap(PreparedSerialUnmap&& other) noexcept
            : mutationHandle(std::exchange(other.mutationHandle, nullptr)), state(std::exchange(other.state, nullptr)) {}
        PreparedSerialUnmap& operator=(PreparedSerialUnmap&& other) noexcept {
            if (this != &other) {
                if (state != nullptr) GuestAllocationsDestroySerialUnmap_nid_no_patch(state);
                mutationHandle = std::exchange(other.mutationHandle, nullptr);
                state = std::exchange(other.state, nullptr);
            }
            return *this;
        }
        std::size_t Count() const noexcept { return state != nullptr ? GuestAllocationsSerialUnmapCount_nid_no_patch(state) : 0; }
        void Piece(std::size_t index, void** address, std::size_t* bytes, void** allocation, bool* last) const noexcept {
            GuestAllocationsSerialUnmapPiece_nid_no_patch(state, index, address, bytes, allocation, last);
        }
        void CommitPiece(std::size_t index) noexcept {
            GuestAllocationsCommitSerialUnmapPiece_nid_no_patch(mutationHandle, state, index);
        }
        void NotifyUnmap() {
            if (state != nullptr) GuestAllocationsNotifySerialUnmap_nid_no_patch(state);
        }

    private:
        void* mutationHandle = nullptr;
        void* state = nullptr;
    };

    Mutation() : handle(GuestAllocationsBegin_nid_postfix()) {}
    ~Mutation() { GuestAllocationsEnd_nid_postfix(handle); }
    Mutation(const Mutation&) = delete;
    Mutation& operator=(const Mutation&) = delete;
    void RegisterMainImage() { GuestAllocationsRegisterMainImage_nid_postfix(handle); }
    void RegisterImage(const void* image) { GuestAllocationsRegisterImage_nid_postfix(handle, image); }
    void UnregisterImage(const void* image) { GuestAllocationsUnregisterImage_nid_postfix(handle, image); }
    void Add(void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu) { GuestAllocationsAdd_nid_postfix(handle, pointer, bytes, readable, writable, gpu); }
    void Add(void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, bool gpuWritable) { GuestAllocationsAddGpu_nid_no_patch(handle, pointer, bytes, readable, writable, gpu, gpuWritable); }
    PreparedReplace PrepareReplace(void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, bool gpuWritable) {
        return PreparedReplace(handle, GuestAllocationsPrepareReplace_nid_no_patch(handle, pointer, bytes, readable, writable, gpu, gpuWritable));
    }
    PreparedSerialUnmap PrepareUnmapIfSerial(const void* pointer, std::size_t bytes, std::uint64_t mappingSerial) {
        return PreparedSerialUnmap(handle, GuestAllocationsPrepareUnmapIfSerial_nid_no_patch(handle, pointer, bytes, mappingSerial));
    }
    void RequireUnpinned(const void* pointer, std::size_t bytes) const { GuestAllocationsRequireUnpinned_nid_postfix(handle, pointer, bytes); }
    [[nodiscard]] bool WaitedForPins(const Spans& spans, std::chrono::steady_clock::time_point deadline) const { return GuestAllocationsWaitedForPins_nid_postfix(handle, spans.data(), spans.size(), deadline); }
    void RequireAvailable(const void* pointer, std::size_t bytes) const { GuestAllocationsRequireAvailable_nid_postfix(handle, pointer, bytes); }
    bool Covers(const void* pointer, std::size_t bytes) const { return GuestAllocationsCovers_nid_postfix(handle, pointer, bytes); }
    void TrimToRegistered(std::size_t page, const void*& pointer, std::size_t& bytes) const { GuestAllocationsTrimToRegistered_nid_postfix(handle, page, &pointer, &bytes); }
    bool Overlaps(const void* pointer, std::size_t bytes) const { return GuestAllocationsOverlaps_nid_postfix(handle, pointer, bytes); }
    bool ForRegistered(const void* pointer, std::size_t bytes, const std::function<void(const void*, std::size_t)>& visit) const { return GuestAllocationsForRegistered_nid_postfix(handle, pointer, bytes, visit); }
    Range Find(const void* pointer) const { return GuestAllocationsFind_nid_postfix(handle, pointer); }
    std::shared_ptr<const Range> Lookup(std::uintptr_t address) const { return GuestAllocationsMutationLookup_nid_no_patch(handle, address); }
    void Remove(const void* pointer) { GuestAllocationsRemove_nid_postfix(handle, pointer); }
    void RollbackRemove(const void* pointer) noexcept { GuestAllocationsRollbackRemove_nid_no_patch(handle, pointer); }
    bool TryRemove(const void* pointer) { return GuestAllocationsTryRemove_nid_no_patch(handle, pointer); }
    void Resize(void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu) { GuestAllocationsResize_nid_no_patch(handle, pointer, bytes, readable, writable, gpu); }
    void Unmap(const void* pointer, std::size_t bytes, const std::function<void(const void*, std::size_t, const void*, bool)>& apply) { GuestAllocationsUnmap_nid_postfix(handle, pointer, bytes, apply); }
    bool UnmapIfSerial(const void* pointer, std::size_t bytes, std::uint64_t mappingSerial, const std::function<void(const void*, std::size_t, const void*, bool)>& apply) { return GuestAllocationsUnmapIfSerial_nid_no_patch(handle, pointer, bytes, mappingSerial, apply); }

    bool KeepsRights(const void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, bool gpuWritable) const { return GuestAllocationsKeepsRights_nid_no_patch(handle, pointer, bytes, readable, writable, gpu, gpuWritable); }
    void Protect(const void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, const std::function<void()>& apply) { GuestAllocationsProtect_nid_postfix(handle, pointer, bytes, readable, writable, gpu, apply); }
    void Protect(const void* pointer, std::size_t bytes, bool readable, bool writable, bool gpu, bool gpuWritable, const std::function<void()>& apply) { GuestAllocationsProtectGpu_nid_no_patch(handle, pointer, bytes, readable, writable, gpu, gpuWritable, apply); }
    void NoteGpuMapping(const void* pointer, std::size_t bytes) { GuestAllocationsNoteGpuMapping_nid_postfix(handle, pointer, bytes); }

private:
    void* handle;
};

}

#endif
