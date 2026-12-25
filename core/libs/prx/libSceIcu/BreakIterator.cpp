#include "prx/libSceIcu/BreakIteratorBackend.hpp"
#include "prx/libSceIcu/BreakIteratorInternal.hpp"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libSceIcu/include/InventoryExports.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/HostThreadLocal.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

bool CopyIn(void* destination, const void* source, std::size_t bytes) {
    const ErrnoGuard guard;
    return GuestCopyIn_nid_no_patch(destination, source, bytes);
}

bool CopyOut(void* destination, const void* source, std::size_t bytes) {
    const ErrnoGuard guard;
    return GuestCopyOut_nid_no_patch(destination, source, bytes);
}

std::int32_t ReadStatus(const std::int32_t* status, const char* caller) {
    if (!status) GuestFault_nid_no_patch(caller);
    std::int32_t value = 0;
    if (!CopyIn(&value, status, sizeof(value))) GuestFault_nid_no_patch(caller);
    return value;
}

void WriteStatus(std::int32_t* status, std::int32_t incoming, std::int32_t outgoing, const char* caller) {
    if (outgoing == incoming) return;
    if (!CopyOut(status, &outgoing, sizeof(outgoing))) GuestFault_nid_no_patch(caller);
}

std::string ReadGuestCString(const char* source, const char* caller) {
    std::string text;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    for (;;) {
        if (text.size() > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        char chunk[0x1000];
        const auto address = base + text.size();
        const std::size_t count = sizeof(chunk) - (address % sizeof(chunk));
        if (!CopyIn(chunk, reinterpret_cast<const void*>(address), count)) GuestFault_nid_no_patch(caller);
        const auto* end = static_cast<const char*>(std::memchr(chunk, 0, count));
        text.append(chunk, end ? static_cast<std::size_t>(end - chunk) : count);
        if (end) return text;
    }
}

std::u16string ReadGuestU16String(const char16_t* source, std::int32_t length, const char* caller) {
    std::u16string text;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    if (length >= 0) {
        std::size_t remaining = static_cast<std::size_t>(length);
        std::size_t byteOffset = 0;
        char16_t chunk[2048];
        while (remaining > 0) {
            if (byteOffset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
            const std::size_t units = std::min<std::size_t>(remaining, sizeof(chunk) / sizeof(char16_t));
            const std::size_t bytes = units * sizeof(char16_t);
            if (!CopyIn(chunk, reinterpret_cast<const void*>(base + byteOffset), bytes)) GuestFault_nid_no_patch(caller);
            text.append(chunk, units);
            byteOffset += bytes;
            remaining -= units;
        }
        return text;
    }
    std::size_t byteOffset = 0;
    for (;;) {
        if (byteOffset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        const auto address = base + byteOffset;
        const std::size_t pageRemaining = 4096 - (address % 4096);
        if (pageRemaining < sizeof(char16_t)) {
            char16_t unit = 0;
            if (!CopyIn(&unit, reinterpret_cast<const void*>(address), sizeof(unit))) GuestFault_nid_no_patch(caller);
            if (unit == 0) return text;
            text.push_back(unit);
            byteOffset += sizeof(char16_t);
            continue;
        }
        const std::size_t units = std::min<std::size_t>(pageRemaining / sizeof(char16_t), 256);
        char16_t chunk[256];
        if (!CopyIn(chunk, reinterpret_cast<const void*>(address), units * sizeof(char16_t))) {
            GuestFault_nid_no_patch(caller);
        }
        for (std::size_t i = 0; i < units; ++i) {
            if (chunk[i] == 0) {
                text.append(chunk, i);
                return text;
            }
        }
        text.append(chunk, units);
        byteOffset += units * sizeof(char16_t);
    }
}

struct BreakIteratorDeleter {
    void operator()(void* bi) const noexcept {
        if (bi) Icu::BreakIteratorBackend::Close(bi);
    }
};

using OwnedBreakIterator = std::unique_ptr<void, BreakIteratorDeleter>;

struct RBBIDataHeaderLayout {
    std::uint32_t magic;
    std::uint8_t formatVersion[4];
    std::uint32_t length;
    std::uint32_t catCount;
    std::uint32_t fTable;
    std::uint32_t fTableLen;
    std::uint32_t rTable;
    std::uint32_t rTableLen;
    std::uint32_t trie;
    std::uint32_t trieLen;
    std::uint32_t ruleSource;
    std::uint32_t ruleSourceLen;
    std::uint32_t statusTable;
    std::uint32_t statusTableLen;
    std::uint32_t reserved[6];
};

static_assert(sizeof(RBBIDataHeaderLayout) == 80);

struct RBBIStateTableHeaderLayout {
    std::uint32_t numStates;
    std::uint32_t rowLen;
    std::uint32_t dictCategoriesStart;
    std::uint32_t lookAheadResultsSize;
    std::uint32_t flags;
};

static_assert(sizeof(RBBIStateTableHeaderLayout) == 20);

constexpr std::uint32_t RbbiBofRequiredFlag = 2u;
constexpr std::uint32_t Rbbi8BitsRowsFlag = 4u;
constexpr std::uint32_t MaxLookAheadResults = 65536u;
constexpr std::int32_t BufferOverflowError = 15;
constexpr std::uint32_t UcpTrieSig = 0x54726933u;
constexpr std::uint32_t UcpTrieTypeFast = 0u;
constexpr std::uint32_t UcpTrieTypeSmall = 1u;
constexpr std::uint32_t UcpTrieValueBits16 = 0u;
constexpr std::uint32_t UcpTrieValueBits32 = 1u;
constexpr std::uint32_t UcpTrieValueBits8 = 2u;
constexpr std::uint32_t UcpTrieBmpIndexLength = 0x400u;
constexpr std::uint32_t UcpTrieSmallIndexLength = 0x40u;
constexpr std::uint32_t UcpTrieOmittedBmpIndex1Length = 4u;
constexpr std::uint32_t UcpTrieSmallLimit = 0x1000u;
constexpr std::uint32_t UcpTrieBmpLimit = 0x10000u;
constexpr std::uint32_t UcpTrieMaxCodePointLimit = 0x110000u;
constexpr std::uint32_t UcpTrieMinDataLength = 0x80u;

struct UCPTrieHeaderLayout {
    std::uint32_t signature;
    std::uint16_t options;
    std::uint16_t indexLength;
    std::uint16_t dataLength;
    std::uint16_t index3NullOffset;
    std::uint16_t dataNullOffset;
    std::uint16_t shiftedHighStart;
};

static_assert(sizeof(UCPTrieHeaderLayout) == 16);

bool UcpTrieValid(const std::uint8_t* trieData, std::uint32_t trieLen, std::uint32_t catCount, bool requireFastRbbi) {
    if (!trieData || trieLen < sizeof(UCPTrieHeaderLayout)) return false;
    UCPTrieHeaderLayout header{};
    std::memcpy(&header, trieData, sizeof(header));
    if (header.signature != UcpTrieSig) return false;
    const std::uint32_t options = header.options;
    const std::uint32_t typeInt = (options >> 6u) & 3u;
    const std::uint32_t valueWidthInt = options & 7u;
    if (typeInt > UcpTrieTypeSmall || valueWidthInt > UcpTrieValueBits8 || (options & 0x38u) != 0u) return false;
    if (requireFastRbbi
        && (typeInt != UcpTrieTypeFast
            || (valueWidthInt != UcpTrieValueBits8 && valueWidthInt != UcpTrieValueBits16))) {
        return false;
    }
    const std::uint32_t indexLength = header.indexLength;
    const std::uint32_t dataLength = ((options & 0xf000u) << 4u) | header.dataLength;
    const std::uint32_t highStart = static_cast<std::uint32_t>(header.shiftedHighStart) << 9u;
    if (highStart > UcpTrieMaxCodePointLimit || dataLength < UcpTrieMinDataLength) return false;
    const std::uint64_t elemSize =
        valueWidthInt == UcpTrieValueBits16 ? 2u : (valueWidthInt == UcpTrieValueBits32 ? 4u : 1u);
    if (valueWidthInt == UcpTrieValueBits32 && (indexLength % 2u) != 0u) return false;
    const std::uint64_t indexBytes = static_cast<std::uint64_t>(indexLength) * sizeof(std::uint16_t);
    const std::uint64_t dataBytes = static_cast<std::uint64_t>(dataLength) * elemSize;
    const std::uint64_t actualLength = sizeof(UCPTrieHeaderLayout) + indexBytes + dataBytes;
    if (actualLength > trieLen) return false;
    const std::uint8_t* indexBase = trieData + sizeof(UCPTrieHeaderLayout);
    const std::uint8_t* dataBase = indexBase + indexBytes;
    auto readIndex16 = [&](std::uint32_t idx, std::uint16_t& out) -> bool {
        if (idx >= indexLength) return false;
        std::memcpy(&out, indexBase + static_cast<std::size_t>(idx) * sizeof(std::uint16_t), sizeof(out));
        return true;
    };
    const bool isFast = typeInt == UcpTrieTypeFast;
    const std::uint32_t fastIndexLen = isFast ? UcpTrieBmpIndexLength : UcpTrieSmallIndexLength;
    if (indexLength < fastIndexLen) return false;
    for (std::uint32_t i = 0; i < fastIndexLen; ++i) {
        std::uint16_t dataBlock = 0;
        if (!readIndex16(i, dataBlock)) return false;
        if (static_cast<std::uint64_t>(dataBlock) + 63u >= dataLength) return false;
    }
    const std::uint32_t fastLimit = isFast ? UcpTrieBmpLimit : UcpTrieSmallLimit;
    if (highStart > fastLimit) {
        for (std::uint32_t c = fastLimit; c < highStart; c += 16u) {
            std::uint32_t i1 = c >> 14u;
            i1 += isFast ? (UcpTrieBmpIndexLength - UcpTrieOmittedBmpIndex1Length) : UcpTrieSmallIndexLength;
            std::uint16_t i2Block = 0;
            if (!readIndex16(i1, i2Block)) return false;
            const std::uint32_t i2Idx = static_cast<std::uint32_t>(i2Block) + ((c >> 9u) & 0x1fu);
            std::uint16_t i3Block = 0;
            if (!readIndex16(i2Idx, i3Block)) return false;
            const std::uint32_t i3 = (c >> 4u) & 0x1fu;
            std::uint32_t dataBlock = 0;
            if ((i3Block & 0x8000u) == 0u) {
                std::uint16_t db16 = 0;
                if (!readIndex16(static_cast<std::uint32_t>(i3Block) + i3, db16)) return false;
                dataBlock = db16;
            } else {
                const std::uint32_t base =
                    (static_cast<std::uint32_t>(i3Block) & 0x7fffu) + (i3 & ~7u) + (i3 >> 3u);
                const std::uint32_t sub = i3 & 7u;
                std::uint16_t hiWord = 0;
                std::uint16_t loWord = 0;
                if (!readIndex16(base, hiWord) || !readIndex16(base + 1u + sub, loWord)) return false;
                dataBlock = ((static_cast<std::uint32_t>(hiWord) << (2u + 2u * sub)) & 0x30000u) | loWord;
            }
            if (static_cast<std::uint64_t>(dataBlock) + 15u >= dataLength) return false;
        }
    }
    if (requireFastRbbi) {
        for (std::uint32_t i = 0; i < dataLength; ++i) {
            std::uint32_t value = 0;
            if (valueWidthInt == UcpTrieValueBits8) {
                value = dataBase[i];
            } else {
                std::uint16_t v16 = 0;
                std::memcpy(&v16, dataBase + static_cast<std::size_t>(i) * sizeof(std::uint16_t), sizeof(v16));
                value = v16;
            }
            if (value >= catCount) return false;
        }
    }
    return true;
}

bool SectionInBounds(std::uint32_t offset, std::uint32_t len, std::uint64_t bound, bool required) {
    if (len == 0) return !required && static_cast<std::uint64_t>(offset) <= bound;
    if (offset < sizeof(RBBIDataHeaderLayout)) return false;
    return static_cast<std::uint64_t>(offset) + static_cast<std::uint64_t>(len) <= bound;
}

bool StatusRecordValid(const std::uint8_t* statusBase, std::uint32_t statusCount, std::uint32_t index) {
    if (index >= statusCount) return false;
    std::int32_t count = 0;
    std::memcpy(&count, statusBase + static_cast<std::size_t>(index) * sizeof(std::int32_t), sizeof(count));
    if (count < 0) return false;
    return static_cast<std::uint64_t>(index) + static_cast<std::uint64_t>(count) < statusCount;
}

std::uint16_t ReadRowEntry(const std::uint8_t* row, std::size_t index, bool use8Bits) {
    if (use8Bits) return row[index];
    std::uint16_t value = 0;
    std::memcpy(&value, row + index * sizeof(std::uint16_t), sizeof(value));
    return value;
}

bool LookAheadOrderingValid(const std::uint8_t* tableBase, std::uint32_t numStates, std::uint32_t rowLen,
                            std::uint32_t catCount, std::uint32_t lookAheadResultsSize, bool use8Bits,
                            bool bofRequired) {
    std::vector<std::uint16_t> acceptingSlots;
    std::vector<std::uint8_t> seenSlot(lookAheadResultsSize, 0u);
    for (std::uint32_t state = 0; state < numStates; ++state) {
        const std::uint8_t* row = tableBase + static_cast<std::size_t>(state) * rowLen;
        const std::uint16_t accepting = ReadRowEntry(row, 0, use8Bits);
        if (accepting > 1u && !seenSlot[accepting]) {
            seenSlot[accepting] = 1u;
            acceptingSlots.push_back(accepting);
        }
    }
    if (acceptingSlots.empty()) return true;
    std::vector<std::int8_t> slotBit(lookAheadResultsSize, -1);
    std::vector<std::int8_t> acceptingBit(numStates, -1);
    std::vector<std::uint64_t> lookAheadMask(numStates, 0u);
    std::vector<std::uint64_t> uninitOut(numStates, 0u);
    std::vector<std::uint8_t> inQueue(numStates, 0u);
    std::vector<std::uint32_t> queue(numStates, 0u);
    for (std::size_t base = 0; base < acceptingSlots.size(); base += 64u) {
        const std::size_t batchCount = std::min<std::size_t>(64u, acceptingSlots.size() - base);
        const std::uint64_t allMask =
            batchCount == 64u ? ~std::uint64_t{0} : ((std::uint64_t{1} << batchCount) - 1u);
        for (std::size_t i = 0; i < batchCount; ++i) {
            slotBit[acceptingSlots[base + i]] = static_cast<std::int8_t>(i);
        }
        for (std::uint32_t state = 0; state < numStates; ++state) {
            const std::uint8_t* row = tableBase + static_cast<std::size_t>(state) * rowLen;
            const std::uint16_t accepting = ReadRowEntry(row, 0, use8Bits);
            const std::uint16_t lookAhead = ReadRowEntry(row, 1, use8Bits);
            acceptingBit[state] = accepting > 1u ? slotBit[accepting] : static_cast<std::int8_t>(-1);
            lookAheadMask[state] = (lookAhead > 1u && slotBit[lookAhead] >= 0)
                                       ? (std::uint64_t{1} << static_cast<unsigned>(slotBit[lookAhead]))
                                       : std::uint64_t{0};
        }
        std::fill(uninitOut.begin(), uninitOut.end(), std::uint64_t{0});
        std::fill(inQueue.begin(), inQueue.end(), std::uint8_t{0});
        std::size_t qHead = 0;
        std::size_t qTail = 0;
        std::size_t qCount = 0;
        auto pushState = [&](std::uint32_t s) {
            queue[qTail] = s;
            qTail = (qTail + 1u) % numStates;
            ++qCount;
            inQueue[s] = 1u;
        };
        bool valid = true;
        if (bofRequired) {
            const std::uint8_t* startRow = tableBase + static_cast<std::size_t>(1u) * rowLen;
            const std::uint16_t bofState = ReadRowEntry(startRow, 3u + 2u, use8Bits);
            if (acceptingBit[bofState] >= 0) {
                valid = false;
            } else if (bofState != 0u) {
                const std::uint64_t outMask = allMask & ~lookAheadMask[bofState];
                if (outMask != 0u) {
                    uninitOut[bofState] = outMask;
                    pushState(bofState);
                }
            }
        } else {
            uninitOut[1u] = allMask;
            pushState(1u);
        }
        while (valid && qCount > 0) {
            const std::uint32_t state = queue[qHead];
            qHead = (qHead + 1u) % numStates;
            --qCount;
            inQueue[state] = 0u;
            const std::uint64_t mask = uninitOut[state];
            const std::uint8_t* row = tableBase + static_cast<std::size_t>(state) * rowLen;
            for (std::uint32_t cat = 0; cat < catCount; ++cat) {
                const std::uint16_t nextState = ReadRowEntry(row, 3u + cat, use8Bits);
                if (acceptingBit[nextState] >= 0
                    && (mask & (std::uint64_t{1} << static_cast<unsigned>(acceptingBit[nextState]))) != 0u) {
                    valid = false;
                    break;
                }
                if (nextState == 0u) continue;
                const std::uint64_t nextMask = mask & ~lookAheadMask[nextState];
                const std::uint64_t added = nextMask & ~uninitOut[nextState];
                if (added != 0u) {
                    uninitOut[nextState] |= added;
                    if (!inQueue[nextState]) {
                        pushState(nextState);
                    }
                }
            }
        }
        for (std::size_t i = 0; i < batchCount; ++i) {
            slotBit[acceptingSlots[base + i]] = -1;
        }
        if (!valid) return false;
    }
    return true;
}

bool StateTableValid(const std::uint8_t* data, std::uint32_t offset, std::uint32_t len, std::uint64_t bound,
                     std::uint32_t catCount, const std::uint8_t* statusBase, std::uint32_t statusCount,
                     bool isForward) {
    if (!SectionInBounds(offset, len, bound, true)) return false;
    if ((offset % 4u) != 0 || len < sizeof(RBBIStateTableHeaderLayout)) return false;
    RBBIStateTableHeaderLayout table{};
    std::memcpy(&table, data + offset, sizeof(table));
    if (catCount < 3u || table.numStates < 2u) return false;
    const bool use8Bits = (table.flags & Rbbi8BitsRowsFlag) != 0u;
    const std::uint64_t elemSize = use8Bits ? 1u : 2u;
    if (!use8Bits && (table.rowLen % 2u) != 0u) return false;
    const std::uint64_t minRowBytes = (3u + static_cast<std::uint64_t>(catCount)) * elemSize;
    if (table.rowLen < minRowBytes) return false;
    const std::uint64_t rowsBytes =
        static_cast<std::uint64_t>(table.numStates) * static_cast<std::uint64_t>(table.rowLen);
    if (rowsBytes > static_cast<std::uint64_t>(len) - sizeof(RBBIStateTableHeaderLayout)) return false;
    if (table.lookAheadResultsSize > MaxLookAheadResults
        || static_cast<std::uint64_t>(table.lookAheadResultsSize) * sizeof(std::int32_t) > bound) {
        return false;
    }
    const std::uint8_t* tableBase = data + offset + sizeof(RBBIStateTableHeaderLayout);
    for (std::uint32_t state = 0; state < table.numStates; ++state) {
        const std::uint8_t* row = tableBase + static_cast<std::size_t>(state) * table.rowLen;
        if (isForward) {
            const std::uint16_t accepting = ReadRowEntry(row, 0, use8Bits);
            const std::uint16_t lookAhead = ReadRowEntry(row, 1, use8Bits);
            const std::uint16_t tagsIdx = ReadRowEntry(row, 2, use8Bits);
            if (accepting > 1u && accepting >= table.lookAheadResultsSize) return false;
            if (lookAhead == 1u || (lookAhead > 1u && lookAhead >= table.lookAheadResultsSize)) return false;
            if (!StatusRecordValid(statusBase, statusCount, tagsIdx)) return false;
        }
        for (std::uint32_t cat = 0; cat < catCount; ++cat) {
            const std::uint16_t nextState = ReadRowEntry(row, 3u + cat, use8Bits);
            if (nextState >= table.numStates) return false;
        }
    }
    if (isForward && table.lookAheadResultsSize > 0u) {
        const bool bofRequired = (table.flags & RbbiBofRequiredFlag) != 0u;
        if (!LookAheadOrderingValid(tableBase, table.numStates, table.rowLen, catCount, table.lookAheadResultsSize,
                                    use8Bits, bofRequired)) {
            return false;
        }
    }
    return true;
}

bool ValidateBinaryRules(const std::uint8_t* data, std::size_t length) {
    if (!data || length < sizeof(RBBIDataHeaderLayout)) return false;
    RBBIDataHeaderLayout header{};
    std::memcpy(&header, data, sizeof(header));
    if (header.magic != 0xb1a0u || header.formatVersion[0] != 6u) return false;
    if (header.length < sizeof(RBBIDataHeaderLayout) || header.length > length) return false;
    const std::uint64_t bound = header.length;
    if (!SectionInBounds(header.statusTable, header.statusTableLen, bound, true)) return false;
    if ((header.statusTable % 4u) != 0u || (header.statusTableLen % sizeof(std::int32_t)) != 0u
        || header.statusTableLen < 2u * sizeof(std::int32_t)) {
        return false;
    }
    const std::uint8_t* statusBase = data + header.statusTable;
    const std::uint32_t statusCount = header.statusTableLen / static_cast<std::uint32_t>(sizeof(std::int32_t));
    if (!StatusRecordValid(statusBase, statusCount, 0u)) return false;
    if (!StateTableValid(data, header.fTable, header.fTableLen, bound, header.catCount, statusBase, statusCount, true)) {
        return false;
    }
    if (!StateTableValid(data, header.rTable, header.rTableLen, bound, header.catCount, statusBase, statusCount,
                         false)) {
        return false;
    }
    if (!SectionInBounds(header.trie, header.trieLen, bound, true)) return false;
    if ((header.trie % 4u) != 0u || !UcpTrieValid(data + header.trie, header.trieLen, header.catCount, true)) {
        return false;
    }
    if (!SectionInBounds(header.ruleSource, header.ruleSourceLen, bound, true)) return false;
    return true;
}

struct BreakIteratorSlot {
    void* handle = nullptr;
    std::mutex mutex;
    std::shared_ptr<std::u16string> textStorage;
    std::vector<std::shared_ptr<std::u16string>> retainedTextStorage;
    std::shared_ptr<std::vector<std::uint8_t>> binaryRulesStorage;

    explicit BreakIteratorSlot(void* bi) : handle(bi) {}
    ~BreakIteratorSlot() {
        if (handle) Icu::BreakIteratorBackend::Close(handle);
    }
};

using ActiveBreakIteratorList = std::vector<const BreakIteratorSlot*>;

struct ActiveBreakIteratorsTag {};

ActiveBreakIteratorList& ActiveBreakIterators() {
    return HostThreadLocal<ActiveBreakIteratorList, ActiveBreakIteratorsTag>();
}

bool IsActiveBreakIterator(const BreakIteratorSlot* slot) {
    const auto& active = ActiveBreakIterators();
    return std::find(active.begin(), active.end(), slot) != active.end();
}

void LockBreakIteratorMutex(BreakIteratorSlot& slot, const char* caller) {
    if (Icu::BreakIteratorBackend::IsInGuestCallback()) {
        if (!slot.mutex.try_lock()) GuestFault_nid_no_patch(caller);
        return;
    }
    slot.mutex.lock();
}

void RejectContendedInGuestCallback(BreakIteratorSlot& slot, const char* caller) {
    if (!Icu::BreakIteratorBackend::IsInGuestCallback()) return;
    std::unique_lock<std::mutex> probe(slot.mutex, std::try_to_lock);
    if (!probe.owns_lock()) GuestFault_nid_no_patch(caller);
}

class ActiveBreakIteratorGuard {
public:
    ActiveBreakIteratorGuard(const BreakIteratorSlot* slot, const char* caller) {
        if (!slot) return;
        if (IsActiveBreakIterator(slot)) GuestFault_nid_no_patch(caller);
        ActiveBreakIterators().push_back(slot);
        slot_ = slot;
    }

    ActiveBreakIteratorGuard(const ActiveBreakIteratorGuard&) = delete;
    ActiveBreakIteratorGuard& operator=(const ActiveBreakIteratorGuard&) = delete;

    ~ActiveBreakIteratorGuard() noexcept {
        if (!slot_) return;
        auto& active = ActiveBreakIterators();
        const auto it = std::find(active.rbegin(), active.rend(), slot_);
        if (it != active.rend()) active.erase(std::next(it).base());
    }

private:
    const BreakIteratorSlot* slot_ = nullptr;
};

class SlotMutexLock {
public:
    SlotMutexLock(BreakIteratorSlot& slot, const char* caller) {
        LockBreakIteratorMutex(slot, caller);
        slot_ = &slot;
    }

    SlotMutexLock(const SlotMutexLock&) = delete;
    SlotMutexLock& operator=(const SlotMutexLock&) = delete;

    ~SlotMutexLock() noexcept {
        if (slot_) slot_->mutex.unlock();
    }

private:
    BreakIteratorSlot* slot_ = nullptr;
};

std::mutex g_breakIteratorsMutex;
std::unordered_map<const void*, std::shared_ptr<BreakIteratorSlot>> g_openBreakIterators;

void RegisterSlot(void* handle, std::shared_ptr<BreakIteratorSlot> slot) {
    if (!handle || !slot) return;
    std::lock_guard lock(g_breakIteratorsMutex);
    g_openBreakIterators.emplace(handle, std::move(slot));
}

std::shared_ptr<BreakIteratorSlot> AcquireSlot(const void* bi) {
    if (!bi) return nullptr;
    std::lock_guard lock(g_breakIteratorsMutex);
    const auto it = g_openBreakIterators.find(bi);
    return it == g_openBreakIterators.end() ? nullptr : it->second;
}

std::shared_ptr<BreakIteratorSlot> UnregisterSlot(const void* bi) {
    if (!bi) return nullptr;
    std::lock_guard lock(g_breakIteratorsMutex);
    const auto it = g_openBreakIterators.find(bi);
    if (it == g_openBreakIterators.end()) return nullptr;
    auto slot = std::move(it->second);
    g_openBreakIterators.erase(it);
    return slot;
}

std::shared_ptr<BreakIteratorSlot> RequireSlot(const void* bi, const char* caller) {
    auto slot = AcquireSlot(bi);
    if (!slot) GuestFault_nid_no_patch(caller);
    return slot;
}

}

namespace Icu::BreakIteratorInternal {

ScopedLock::ScopedLock(const void* slot, const char* caller) {
    if (!slot) return;
    auto* biSlot = const_cast<BreakIteratorSlot*>(static_cast<const BreakIteratorSlot*>(slot));
    if (IsActiveBreakIterator(biSlot)) GuestFault_nid_no_patch(caller);
    LockBreakIteratorMutex(*biSlot, caller);
    try {
        ActiveBreakIterators().push_back(biSlot);
    } catch (...) {
        biSlot->mutex.unlock();
        throw;
    }
    slot_ = biSlot;
}

ScopedLock::ScopedLock(ScopedLock&& other) noexcept : slot_(other.slot_) {
    other.slot_ = nullptr;
}

ScopedLock& ScopedLock::operator=(ScopedLock&& other) noexcept {
    if (this != &other) {
        if (slot_) {
            auto* biSlot = const_cast<BreakIteratorSlot*>(static_cast<const BreakIteratorSlot*>(slot_));
            auto& active = ActiveBreakIterators();
            const auto it = std::find(active.rbegin(), active.rend(), biSlot);
            if (it != active.rend()) active.erase(std::next(it).base());
            biSlot->mutex.unlock();
        }
        slot_ = other.slot_;
        other.slot_ = nullptr;
    }
    return *this;
}

ScopedLock::~ScopedLock() noexcept {
    if (!slot_) return;
    auto* biSlot = const_cast<BreakIteratorSlot*>(static_cast<const BreakIteratorSlot*>(slot_));
    auto& active = ActiveBreakIterators();
    const auto it = std::find(active.rbegin(), active.rend(), biSlot);
    if (it != active.rend()) active.erase(std::next(it).base());
    biSlot->mutex.unlock();
}

ScopedLock ResolvedBreakIterator::Lock(const char* caller) const {
    return ScopedLock(keepAlive.get(), caller);
}

bool ResolvedBreakIterator::IsActive() const {
    const auto* slot = static_cast<const BreakIteratorSlot*>(keepAlive.get());
    return slot != nullptr && IsActiveBreakIterator(slot);
}

void ResolvedBreakIterator::SetTextStorage(std::shared_ptr<std::u16string> textStorage) const {
    auto* slot = static_cast<BreakIteratorSlot*>(keepAlive.get());
    if (!slot) return;
    slot->textStorage = std::move(textStorage);
    slot->retainedTextStorage.clear();
}

void ResolvedBreakIterator::RetainTextStorage(std::shared_ptr<std::u16string> textStorage) const {
    auto* slot = static_cast<BreakIteratorSlot*>(keepAlive.get());
    if (!slot || !textStorage) return;
    slot->retainedTextStorage.push_back(std::move(textStorage));
}

ResolvedBreakIterator Resolve(const UBreakIterator* bi) {
    auto slot = AcquireSlot(bi);
    if (!slot) return {};
    return {slot->handle, std::move(slot)};
}

}

extern "C" {

UBreakIterator* APS5_VABI ubrk_open(std::int32_t type, const char* locale, const char16_t* text,
                                    std::int32_t textLength, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::string hostLocale;
    const char* localePtr = locale ? (hostLocale = ReadGuestCString(locale, __func__), hostLocale.c_str())
                                   : Icu::DefaultLocaleName();
    std::shared_ptr<std::u16string> textStorage;
    const char16_t* textPtr = nullptr;
    std::int32_t hostTextLength = textLength;
    if (text != nullptr) {
        if (textLength < -1) {
            textStorage = std::make_shared<std::u16string>();
            textPtr = textStorage->c_str();
        } else {
            textStorage = std::make_shared<std::u16string>(ReadGuestU16String(text, textLength, __func__));
            textPtr = textStorage->c_str();
            hostTextLength = static_cast<std::int32_t>(textStorage->size());
        }
    }
    auto local = incoming;
    OwnedBreakIterator owned(Icu::BreakIteratorBackend::Open(type, localePtr, textPtr, hostTextLength, &local));
    std::shared_ptr<BreakIteratorSlot> slot;
    if (local > 0) {
        owned.reset();
    } else if (owned) {
        slot = std::make_shared<BreakIteratorSlot>(owned.get());
        owned.release();
        slot->textStorage = std::move(textStorage);
    }
    WriteStatus(status, incoming, local, __func__);
    if (!slot) return nullptr;
    void* handle = slot->handle;
    RegisterSlot(handle, std::move(slot));
    return static_cast<UBreakIterator*>(handle);
}

UBreakIterator* APS5_VABI ubrk_openRules_nid_postfix(const char16_t* rules, std::int32_t rulesLength,
                                                     const char16_t* text, std::int32_t textLength,
                                                     UParseError* parseErr, std::int32_t* status) {
    if (!status) return nullptr;
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::u16string hostRules;
    const char16_t* rulesPtr = nullptr;
    std::int32_t hostRulesLength = rulesLength;
    if (rules != nullptr) {
        if (rulesLength >= -1) {
            hostRules = ReadGuestU16String(rules, rulesLength, __func__);
            rulesPtr = hostRules.c_str();
            hostRulesLength = static_cast<std::int32_t>(hostRules.size());
        } else {
            rulesPtr = hostRules.c_str();
        }
    }
    std::shared_ptr<std::u16string> textStorage;
    const char16_t* textPtr = nullptr;
    std::int32_t hostTextLength = textLength;
    if (text != nullptr) {
        if (textLength < -1) {
            textStorage = std::make_shared<std::u16string>();
            textPtr = textStorage->c_str();
        } else {
            textStorage = std::make_shared<std::u16string>(ReadGuestU16String(text, textLength, __func__));
            textPtr = textStorage->c_str();
            hostTextLength = static_cast<std::int32_t>(textStorage->size());
        }
    }
    Icu::BreakIteratorBackend::ParseErrorData hostParseError{};
    Icu::BreakIteratorBackend::ParseErrorData* parseErrorPtr = nullptr;
    if (parseErr != nullptr) {
        if (!CopyIn(&hostParseError, parseErr, sizeof(hostParseError))) GuestFault_nid_no_patch(__func__);
        parseErrorPtr = &hostParseError;
    }
    auto local = incoming;
    OwnedBreakIterator owned(Icu::BreakIteratorBackend::OpenRules(rulesPtr, hostRulesLength, textPtr, hostTextLength,
                                                                  parseErrorPtr, &local));
    std::shared_ptr<BreakIteratorSlot> slot;
    if (local > 0) {
        owned.reset();
    } else if (owned) {
        slot = std::make_shared<BreakIteratorSlot>(owned.get());
        owned.release();
        slot->textStorage = std::move(textStorage);
    }
    if (parseErr != nullptr) {
        if (!CopyOut(parseErr, &hostParseError, sizeof(hostParseError))) {
            GuestFault_nid_no_patch(__func__);
        }
    }
    WriteStatus(status, incoming, local, __func__);
    if (!slot) return nullptr;
    void* handle = slot->handle;
    RegisterSlot(handle, std::move(slot));
    return static_cast<UBreakIterator*>(handle);
}

UBreakIterator* APS5_VABI ubrk_openBinaryRules_nid_postfix(const std::uint8_t* binaryRules, std::int32_t rulesLength,
                                                           const char16_t* text, std::int32_t textLength,
                                                           std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (rulesLength < 0 || binaryRules == nullptr) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    if (static_cast<std::size_t>(rulesLength) < sizeof(RBBIDataHeaderLayout)) {
        if (rulesLength > 0) {
            std::uint8_t probe[sizeof(RBBIDataHeaderLayout)]{};
            if (!CopyIn(probe, binaryRules, static_cast<std::size_t>(rulesLength))) {
                GuestFault_nid_no_patch(__func__);
            }
        }
        WriteStatus(status, incoming, Icu::InvalidFormat, __func__);
        return nullptr;
    }
    RBBIDataHeaderLayout header{};
    if (!CopyIn(&header, binaryRules, sizeof(header))) {
        GuestFault_nid_no_patch(__func__);
    }
    if (header.magic != 0xb1a0u || header.formatVersion[0] != 6u
        || header.length < sizeof(RBBIDataHeaderLayout)
        || header.length > static_cast<std::uint32_t>(rulesLength)) {
        WriteStatus(status, incoming, Icu::InvalidFormat, __func__);
        return nullptr;
    }
    auto rulesStorage = std::make_shared<std::vector<std::uint8_t>>();
    const auto* headerBytes = reinterpret_cast<const std::uint8_t*>(&header);
    rulesStorage->insert(rulesStorage->end(), headerBytes, headerBytes + sizeof(header));
    const auto base = reinterpret_cast<std::uintptr_t>(binaryRules);
    std::size_t offset = sizeof(header);
    std::size_t remaining = static_cast<std::size_t>(header.length) - sizeof(header);
    std::uint8_t chunk[4096];
    while (remaining > 0) {
        if (offset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(__func__);
        const std::size_t count = std::min<std::size_t>(remaining, sizeof(chunk));
        if (!CopyIn(chunk, reinterpret_cast<const void*>(base + offset), count)) {
            GuestFault_nid_no_patch(__func__);
        }
        rulesStorage->insert(rulesStorage->end(), chunk, chunk + count);
        offset += count;
        remaining -= count;
    }
    if (!ValidateBinaryRules(rulesStorage->data(), rulesStorage->size())) {
        WriteStatus(status, incoming, Icu::InvalidFormat, __func__);
        return nullptr;
    }
    std::shared_ptr<std::u16string> textStorage;
    const char16_t* textPtr = nullptr;
    std::int32_t hostTextLength = textLength;
    if (text != nullptr) {
        if (textLength < -1) {
            textStorage = std::make_shared<std::u16string>();
            textPtr = textStorage->c_str();
        } else {
            textStorage = std::make_shared<std::u16string>(ReadGuestU16String(text, textLength, __func__));
            textPtr = textStorage->c_str();
            hostTextLength = static_cast<std::int32_t>(textStorage->size());
        }
    }
    auto local = incoming;
    OwnedBreakIterator owned(Icu::BreakIteratorBackend::OpenBinaryRules(
        rulesStorage->data(), static_cast<std::int32_t>(rulesStorage->size()), textPtr, hostTextLength, &local));
    std::shared_ptr<BreakIteratorSlot> slot;
    if (local > 0) {
        owned.reset();
    } else if (owned) {
        slot = std::make_shared<BreakIteratorSlot>(owned.get());
        owned.release();
        slot->textStorage = std::move(textStorage);
        slot->binaryRulesStorage = std::move(rulesStorage);
    }
    WriteStatus(status, incoming, local, __func__);
    if (!slot) return nullptr;
    void* handle = slot->handle;
    RegisterSlot(handle, std::move(slot));
    return static_cast<UBreakIterator*>(handle);
}

UBreakIterator* APS5_VABI ubrk_safeClone_nid_postfix(const UBreakIterator* bi, void*, std::int32_t* pBufferSize,
                                                     std::int32_t* status) {
    if (!status) return nullptr;
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (!bi) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    auto slot = RequireSlot(bi, __func__);
    if (IsActiveBreakIterator(slot.get())) GuestFault_nid_no_patch(__func__);
    RejectContendedInGuestCallback(*slot, __func__);
    std::int32_t hostBufferSize = 0;
    std::int32_t* bufferSizePtr = nullptr;
    if (pBufferSize != nullptr) {
        if (!CopyIn(&hostBufferSize, pBufferSize, sizeof(hostBufferSize))) GuestFault_nid_no_patch(__func__);
        bufferSizePtr = &hostBufferSize;
    }
    auto local = incoming;
    OwnedBreakIterator owned;
    std::shared_ptr<std::u16string> textStorage;
    std::vector<std::shared_ptr<std::u16string>> retainedTextStorage;
    std::shared_ptr<std::vector<std::uint8_t>> binaryRulesStorage;
    {
        Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
        owned.reset(Icu::BreakIteratorBackend::SafeClone(slot->handle, bufferSizePtr, &local));
        textStorage = slot->textStorage;
        retainedTextStorage = slot->retainedTextStorage;
        binaryRulesStorage = slot->binaryRulesStorage;
    }
    std::shared_ptr<BreakIteratorSlot> clonedSlot;
    if (local > 0) {
        owned.reset();
    } else if (owned) {
        clonedSlot = std::make_shared<BreakIteratorSlot>(owned.get());
        owned.release();
        clonedSlot->textStorage = std::move(textStorage);
        clonedSlot->retainedTextStorage = std::move(retainedTextStorage);
        clonedSlot->binaryRulesStorage = std::move(binaryRulesStorage);
    }
    if (pBufferSize != nullptr) {
        if (!CopyOut(pBufferSize, &hostBufferSize, sizeof(hostBufferSize))) {
            GuestFault_nid_no_patch(__func__);
        }
    }
    WriteStatus(status, incoming, local, __func__);
    if (!clonedSlot) return nullptr;
    void* handle = clonedSlot->handle;
    RegisterSlot(handle, std::move(clonedSlot));
    return static_cast<UBreakIterator*>(handle);
}

void APS5_VABI ubrk_close(UBreakIterator* bi) {
    if (!bi) return;
    auto activeSlot = AcquireSlot(bi);
    if (!activeSlot || IsActiveBreakIterator(activeSlot.get())) GuestFault_nid_no_patch(__func__);
    auto slot = UnregisterSlot(bi);
    if (!slot) GuestFault_nid_no_patch(__func__);
}

void APS5_VABI ubrk_setText(UBreakIterator* bi, const char16_t* text, std::int32_t textLength, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    auto slot = RequireSlot(bi, __func__);
    if (IsActiveBreakIterator(slot.get())) GuestFault_nid_no_patch(__func__);
    RejectContendedInGuestCallback(*slot, __func__);
    std::shared_ptr<std::u16string> textStorage;
    const char16_t* textPtr = nullptr;
    std::int32_t hostTextLength = textLength;
    if (text != nullptr) {
        if (textLength < -1) {
            textStorage = std::make_shared<std::u16string>();
            textPtr = textStorage->c_str();
        } else {
            textStorage = std::make_shared<std::u16string>(ReadGuestU16String(text, textLength, __func__));
            textPtr = textStorage->c_str();
            hostTextLength = static_cast<std::int32_t>(textStorage->size());
        }
    }
    auto local = incoming;
    {
        Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
        Icu::BreakIteratorBackend::SetText(slot->handle, textPtr, hostTextLength, &local);
        if (local <= 0) {
            slot->textStorage = std::move(textStorage);
            slot->retainedTextStorage.clear();
        }
    }
    WriteStatus(status, incoming, local, __func__);
}

void APS5_VABI ubrk_setUText(UBreakIterator* bi, UText* text, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    auto slot = RequireSlot(bi, __func__);
    ActiveBreakIteratorGuard activeGuard(slot.get(), __func__);
    RejectContendedInGuestCallback(*slot, __func__);
    if (!text) GuestFault_nid_no_patch(__func__);
    auto local = incoming;
    auto prepared = Icu::BreakIteratorBackend::PrepareUText(text, &local, __func__);
    if (prepared) {
        SlotMutexLock lock(*slot, __func__);
        Icu::BreakIteratorBackend::SetPreparedUText(slot->handle, prepared.get(), &local);
        if (local <= 0) {
            slot->textStorage.reset();
            slot->retainedTextStorage.clear();
        }
    }
    prepared.reset();
    WriteStatus(status, incoming, local, __func__);
}

void APS5_VABI ubrk_refreshUText_nid_postfix(UBreakIterator* bi, UText* text, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    auto slot = RequireSlot(bi, __func__);
    ActiveBreakIteratorGuard activeGuard(slot.get(), __func__);
    RejectContendedInGuestCallback(*slot, __func__);
    auto local = incoming;
    Icu::BreakIteratorBackend::PreparedUText prepared;
    if (text != nullptr) {
        prepared = Icu::BreakIteratorBackend::PrepareUText(text, &local, __func__);
        if (local > 0 || !prepared) {
            WriteStatus(status, incoming, local, __func__);
            return;
        }
    }
    {
        SlotMutexLock lock(*slot, __func__);
        Icu::BreakIteratorBackend::RefreshPreparedUText(slot->handle, prepared.get(), &local);
    }
    prepared.reset();
    WriteStatus(status, incoming, local, __func__);
}

std::int32_t APS5_VABI ubrk_current(const UBreakIterator* bi) {
    auto slot = RequireSlot(bi, __func__);
    Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
    return Icu::BreakIteratorBackend::Current(slot->handle);
}

std::int32_t APS5_VABI ubrk_next(UBreakIterator* bi) {
    auto slot = RequireSlot(bi, __func__);
    Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
    return Icu::BreakIteratorBackend::Next(slot->handle);
}

std::int32_t APS5_VABI ubrk_previous(UBreakIterator* bi) {
    auto slot = RequireSlot(bi, __func__);
    Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
    return Icu::BreakIteratorBackend::Previous(slot->handle);
}

std::int32_t APS5_VABI ubrk_first(UBreakIterator* bi) {
    auto slot = RequireSlot(bi, __func__);
    Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
    return Icu::BreakIteratorBackend::First(slot->handle);
}

std::int32_t APS5_VABI ubrk_last(UBreakIterator* bi) {
    auto slot = RequireSlot(bi, __func__);
    Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
    return Icu::BreakIteratorBackend::Last(slot->handle);
}

std::int32_t APS5_VABI ubrk_preceding(UBreakIterator* bi, std::int32_t offset) {
    auto slot = RequireSlot(bi, __func__);
    Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
    return Icu::BreakIteratorBackend::Preceding(slot->handle, offset);
}

std::int32_t APS5_VABI ubrk_following(UBreakIterator* bi, std::int32_t offset) {
    auto slot = RequireSlot(bi, __func__);
    Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
    return Icu::BreakIteratorBackend::Following(slot->handle, offset);
}

std::int8_t APS5_VABI ubrk_isBoundary(UBreakIterator* bi, std::int32_t offset) {
    auto slot = RequireSlot(bi, __func__);
    Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
    return Icu::BreakIteratorBackend::IsBoundary(slot->handle, offset);
}

std::int32_t APS5_VABI ubrk_getRuleStatus(UBreakIterator* bi) {
    auto slot = RequireSlot(bi, __func__);
    Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
    return Icu::BreakIteratorBackend::GetRuleStatus(slot->handle);
}

std::int32_t APS5_VABI ubrk_getRuleStatusVec_nid_postfix(UBreakIterator* bi, std::int32_t* fillInVec,
                                                         std::int32_t capacity, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    auto slot = RequireSlot(bi, __func__);
    if (capacity < 0 || (capacity > 0 && fillInVec == nullptr)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    std::vector<std::int32_t> hostVec;
    auto local = incoming;
    std::int32_t count = 0;
    {
        Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
        if (capacity == 0) {
            count = Icu::BreakIteratorBackend::GetRuleStatusVec(slot->handle, nullptr, 0, &local);
        } else {
            auto preflightStatus = incoming;
            const std::int32_t preflightCount =
                Icu::BreakIteratorBackend::GetRuleStatusVec(slot->handle, nullptr, 0, &preflightStatus);
            if (preflightStatus > 0 && preflightStatus != BufferOverflowError) {
                local = preflightStatus;
                count = preflightCount;
            } else {
                const std::int32_t stageCount = preflightCount > 0 ? std::min(preflightCount, capacity) : 0;
                if (stageCount > 0) hostVec.resize(static_cast<std::size_t>(stageCount));
                count = Icu::BreakIteratorBackend::GetRuleStatusVec(
                    slot->handle, stageCount > 0 ? hostVec.data() : nullptr, stageCount, &local);
            }
        }
    }
    if (capacity > 0 && count > 0 && !hostVec.empty()) {
        const auto copyCount = static_cast<std::size_t>(
            std::min<std::int32_t>(count, static_cast<std::int32_t>(hostVec.size())));
        if (!CopyOut(fillInVec, hostVec.data(), copyCount * sizeof(std::int32_t))) {
            GuestFault_nid_no_patch(__func__);
        }
    }
    WriteStatus(status, incoming, local, __func__);
    return count;
}

const char* APS5_VABI ubrk_getLocaleByType_nid_postfix(const UBreakIterator* bi, std::int32_t type,
                                                       std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (!bi) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    auto slot = RequireSlot(bi, __func__);
    auto local = incoming;
    const char* locale = nullptr;
    {
        Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
        locale = Icu::BreakIteratorBackend::GetLocaleByType(slot->handle, type, &local);
    }
    WriteStatus(status, incoming, local, __func__);
    return locale;
}

std::int32_t APS5_VABI ubrk_getBinaryRules_nid_postfix(UBreakIterator* bi, std::uint8_t* binaryRules,
                                                       std::int32_t rulesCapacity, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    if ((binaryRules == nullptr && rulesCapacity > 0) || rulesCapacity < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    if (!bi) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    auto slot = RequireSlot(bi, __func__);
    std::vector<std::uint8_t> hostRules;
    auto local = incoming;
    std::int32_t length = 0;
    {
        Icu::BreakIteratorInternal::ScopedLock lock(slot.get(), __func__);
        length = Icu::BreakIteratorBackend::GetBinaryRules(slot->handle, nullptr, 0, &local);
        if (local <= 0 && binaryRules != nullptr) {
            if (length > rulesCapacity) {
                std::uint8_t dummy = 0;
                length = Icu::BreakIteratorBackend::GetBinaryRules(slot->handle, &dummy, 0, &local);
            } else if (length > 0) {
                hostRules.resize(static_cast<std::size_t>(length));
                length = Icu::BreakIteratorBackend::GetBinaryRules(slot->handle, hostRules.data(), length, &local);
            } else {
                std::uint8_t dummy = 0;
                length = Icu::BreakIteratorBackend::GetBinaryRules(slot->handle, &dummy, 0, &local);
            }
        }
    }
    if (binaryRules != nullptr && local <= 0 && length > 0 && length <= rulesCapacity) {
        if (!CopyOut(binaryRules, hostRules.data(), static_cast<std::size_t>(length))) {
            GuestFault_nid_no_patch(__func__);
        }
    }
    WriteStatus(status, incoming, local, __func__);
    return length;
}

std::int32_t APS5_VABI ubrk_countAvailable() {
    return Icu::BreakIteratorBackend::CountAvailable();
}

const char* APS5_VABI ubrk_getAvailable(std::int32_t index) {
    const auto count = Icu::BreakIteratorBackend::CountAvailable();
    if (index < 0 || index == count) {
        if (count > 0) GuestFault_nid_no_patch(__func__);
        return nullptr;
    }
    return Icu::BreakIteratorBackend::GetAvailable(index);
}

}
