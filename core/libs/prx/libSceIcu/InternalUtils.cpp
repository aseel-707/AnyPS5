#include "prx/libSceIcu/CleanupInternal.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/HostThreadLocal.hpp"
#include "cmemory.h"
#include "putilimp.h"
#include "uarrsort.h"
#include "uprops.h"
#include "uset_imp.h"
#include "ustrfmt.h"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr std::size_t MaximumGuestStringLength = 0x10000;

using GuestComparator = std::int32_t (APS5_VABI*)(const void*, const void*, const void*);
using GuestSetAdd = void (APS5_VABI*)(USet*, std::int32_t);
using GuestSetAddRange = void (APS5_VABI*)(USet*, std::int32_t, std::int32_t);
using GuestSetAddString = void (APS5_VABI*)(USet*, const char16_t*, std::int32_t);
using GuestSetRemove = void (APS5_VABI*)(USet*, std::int32_t);
using GuestSetRemoveRange = void (APS5_VABI*)(USet*, std::int32_t, std::int32_t);

struct GuestUSetAdder {
    USet* set;
    GuestSetAdd add;
    GuestSetAddRange addRange;
    GuestSetAddString addString;
    GuestSetRemove remove;
    GuestSetRemoveRange removeRange;
};

static_assert(sizeof(GuestUSetAdder) == sizeof(USetAdder));

thread_local GuestComparator CurrentGuestComparator = nullptr;
thread_local const GuestUSetAdder* CurrentGuestAdder = nullptr;

std::int32_t U_CALLCONV HostComparatorTrampoline(const void* context, const void* left, const void* right) {
    return CurrentGuestComparator(context, left, right);
}

struct ComparatorScope {
    explicit ComparatorScope(GuestComparator cmp) : previous(CurrentGuestComparator) {
        CurrentGuestComparator = cmp;
    }
    ~ComparatorScope() {
        CurrentGuestComparator = previous;
    }
    ComparatorScope(const ComparatorScope&) = delete;
    ComparatorScope& operator=(const ComparatorScope&) = delete;
    GuestComparator previous;
};

void U_CALLCONV HostSetAdd(USet* set, UChar32 c) {
    CurrentGuestAdder->add(set, c);
}

void U_CALLCONV HostSetAddRange(USet* set, UChar32 start, UChar32 end) {
    CurrentGuestAdder->addRange(set, start, end);
}

void U_CALLCONV HostSetAddString(USet* set, const UChar* str, std::int32_t length) {
    CurrentGuestAdder->addString(set, reinterpret_cast<const char16_t*>(str), length);
}

void U_CALLCONV HostSetRemove(USet* set, UChar32 c) {
    CurrentGuestAdder->remove(set, c);
}

void U_CALLCONV HostSetRemoveRange(USet* set, UChar32 start, UChar32 end) {
    CurrentGuestAdder->removeRange(set, start, end);
}

struct AdderScope {
    explicit AdderScope(const GuestUSetAdder& adder) : previous(CurrentGuestAdder) {
        host.set = adder.set;
        host.add = adder.add ? HostSetAdd : nullptr;
        host.addRange = adder.addRange ? HostSetAddRange : nullptr;
        host.addString = adder.addString ? HostSetAddString : nullptr;
        host.remove = adder.remove ? HostSetRemove : nullptr;
        host.removeRange = adder.removeRange ? HostSetRemoveRange : nullptr;
        CurrentGuestAdder = &adder;
    }
    ~AdderScope() {
        CurrentGuestAdder = previous;
    }
    AdderScope(const AdderScope&) = delete;
    AdderScope& operator=(const AdderScope&) = delete;
    const GuestUSetAdder* previous;
    USetAdder host{};
};

void ReadGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool readable = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!readable) throw std::invalid_argument(std::string(caller) + ": unreadable guest memory");
}

void WriteGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool writable = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable guest memory");
}

void RequireWritable(void* address, std::size_t bytes, const char* caller) {
    if (!address || bytes == 0) return;
    const int savedErrno = errno;
    const bool writable = GuestWritable_nid_no_patch(address, bytes);
    errno = savedErrno;
    if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable guest memory");
}

void RequireReadable(const void* address, std::size_t bytes, const char* caller) {
    if (!address || bytes == 0) return;
    const int savedErrno = errno;
    const bool readable = GuestReadable_nid_no_patch(address, bytes);
    errno = savedErrno;
    if (!readable) throw std::invalid_argument(std::string(caller) + ": unreadable guest memory");
}

bool ExceedsIcuSignedIndexLimit(std::int32_t length, std::int32_t itemSize) {
    constexpr auto maxInt32 = static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max());
    const auto uLength = static_cast<std::size_t>(length);
    const auto uItemSize = static_cast<std::size_t>(itemSize);
    return length > std::numeric_limits<std::int32_t>::max() / 2 || uLength > maxInt32 / uItemSize;
}

std::string ReadGuestString(const char* source, const char* caller) {
    if (!source) throw std::invalid_argument(std::string(caller) + ": null string");
    std::string copy;
    const int savedErrno = errno;
    const int error = CopyGuestString_nid_no_patch(source, MaximumGuestStringLength, copy);
    errno = savedErrno;
    if (error != 0) throw std::invalid_argument(std::string(caller) + ": unreadable guest string");
    return copy;
}

std::size_t BuiltinIcuComparatorMinItemSize(std::uintptr_t address) {
    static const std::uintptr_t int32Raw = reinterpret_cast<std::uintptr_t>(&uprv_int32Comparator_nid_postfix);
    static const std::uintptr_t uint32Raw = reinterpret_cast<std::uintptr_t>(&uprv_uint32Comparator_nid_postfix);
    static const std::uintptr_t uint16Raw = reinterpret_cast<std::uintptr_t>(&uprv_uint16Comparator_nid_postfix);
    static const std::uintptr_t int32Resolved = Icu::ResolveGuestCodeTarget(int32Raw);
    static const std::uintptr_t uint32Resolved = Icu::ResolveGuestCodeTarget(uint32Raw);
    static const std::uintptr_t uint16Resolved = Icu::ResolveGuestCodeTarget(uint16Raw);
    const auto matchSize = [&](std::uintptr_t addr) -> std::size_t {
        if (addr == int32Raw || addr == int32Resolved || addr == uint32Raw || addr == uint32Resolved) {
            return sizeof(std::uint32_t);
        }
        if (addr == uint16Raw || addr == uint16Resolved) {
            return sizeof(std::uint16_t);
        }
        return 0;
    };
    if (const std::size_t direct = matchSize(address); direct != 0) return direct;
    return matchSize(Icu::ResolveGuestCodeTarget(address));
}

std::size_t RequireComparatorCallback(GuestComparator cmp, const char* caller) {
    if (!cmp) return 0;
    const auto address = reinterpret_cast<std::uintptr_t>(cmp);
    if (const std::size_t builtinSize = BuiltinIcuComparatorMinItemSize(address); builtinSize != 0) {
        return builtinSize;
    }
    Icu::RequireGuestCodeCallback(address, caller);
    return 0;
}

void RequireUSetAdderCallbacks(const GuestUSetAdder& adder, const char* caller) {
    if (adder.add) Icu::RequireGuestCodeCallback(reinterpret_cast<std::uintptr_t>(adder.add), caller);
    if (adder.addRange) Icu::RequireGuestCodeCallback(reinterpret_cast<std::uintptr_t>(adder.addRange), caller);
    if (adder.addString) Icu::RequireGuestCodeCallback(reinterpret_cast<std::uintptr_t>(adder.addString), caller);
    if (adder.remove) Icu::RequireGuestCodeCallback(reinterpret_cast<std::uintptr_t>(adder.remove), caller);
    if (adder.removeRange) Icu::RequireGuestCodeCallback(reinterpret_cast<std::uintptr_t>(adder.removeRange), caller);
}

}

extern "C" {

std::int32_t APS5_VABI uprv_getMaxCharNameLength_nid_postfix() {
    return uprv_getMaxCharNameLength();
}

void APS5_VABI uprv_getCharNameCharacters_nid_postfix(const USetAdder* sa) {
    if (!sa) throw std::invalid_argument(std::string(__func__) + ": null USetAdder");
    GuestUSetAdder guestAdder{};
    ReadGuest(&guestAdder, sa, sizeof(guestAdder), __func__);
    if (!guestAdder.add) throw std::invalid_argument(std::string(__func__) + ": null USetAdder::add");
    RequireUSetAdderCallbacks(guestAdder, __func__);
    const AdderScope scope(guestAdder);
    uprv_getCharNameCharacters(&scope.host);
}

std::int32_t APS5_VABI uprv_itou_nid_postfix(
    char16_t* buffer, std::int32_t capacity, std::uint32_t i, std::uint32_t radix, std::int32_t minwidth) {
    if (!buffer || capacity <= 0 || radix < 2 || radix > 36 || minwidth < 0 || minwidth > capacity) {
        throw std::invalid_argument(std::string(__func__) + ": invalid formatting arguments");
    }
    std::int32_t expectedLength = 0;
    std::uint32_t value = i;
    do {
        ++expectedLength;
        value /= radix;
    } while (value != 0 && expectedLength < capacity);
    if (expectedLength < minwidth) expectedLength = minwidth;
    const std::size_t expectedWriteUnits =
        static_cast<std::size_t>(expectedLength < capacity ? expectedLength + 1 : expectedLength);
    RequireWritable(buffer, expectedWriteUnits * sizeof(char16_t), __func__);
    std::vector<char16_t> hostBuffer(expectedWriteUnits);
    const std::int32_t boundedCapacity = static_cast<std::int32_t>(expectedWriteUnits);
    const std::int32_t length = uprv_itou(hostBuffer.data(), boundedCapacity, i, radix, minwidth);
    const std::size_t writeUnits =
        static_cast<std::size_t>(length < boundedCapacity ? length + 1 : length);
    WriteGuest(buffer, hostBuffer.data(), writeUnits * sizeof(char16_t), __func__);
    return length;
}

std::int8_t APS5_VABI uprv_pathIsAbsolute_nid_postfix(const char* path) {
    if (!path) return 0;
    const std::string hostPath = ReadGuestString(path, __func__);
    return uprv_pathIsAbsolute(hostPath.c_str()) ? 1 : 0;
}

void APS5_VABI uprv_sortArray_nid_postfix(
    void* array, std::int32_t length, std::int32_t itemSize,
    std::int32_t (APS5_VABI* cmp)(const void*, const void*, const void*),
    const void* context, std::int8_t sortStable, std::int32_t* pErrorCode) {
    if (!pErrorCode) return;
    std::int32_t incoming = 0;
    ReadGuest(&incoming, pErrorCode, sizeof(incoming), __func__);
    if (incoming > 0) return;
    if ((length > 0 && !array) || length < 0 || itemSize <= 0 || !cmp) {
        const std::int32_t illegalArg = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        WriteGuest(pErrorCode, &illegalArg, sizeof(illegalArg), __func__);
        return;
    }
    const std::size_t minBuiltinSize = RequireComparatorCallback(cmp, __func__);
    if (minBuiltinSize != 0 && static_cast<std::size_t>(itemSize) < minBuiltinSize) {
        const std::int32_t illegalArg = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        WriteGuest(pErrorCode, &illegalArg, sizeof(illegalArg), __func__);
        return;
    }
    if (length <= 1) return;
    const auto uLength = static_cast<std::size_t>(length);
    const auto uItemSize = static_cast<std::size_t>(itemSize);
    if (ExceedsIcuSignedIndexLimit(length, itemSize)) {
        const std::int32_t illegalArg = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        WriteGuest(pErrorCode, &illegalArg, sizeof(illegalArg), __func__);
        return;
    }
    const std::size_t totalBytes = uLength * uItemSize;
    RequireReadable(array, totalBytes, __func__);
    RequireWritable(array, totalBytes, __func__);
    (void)sortStable;
    std::vector<std::uint32_t> order;
    std::vector<std::uint32_t> scratch;
    std::vector<std::uint8_t> temp;
    std::vector<std::uint8_t> moveBuf;
    try {
        order.resize(uLength);
        scratch.resize(uLength);
        temp.resize(uItemSize);
        moveBuf.resize(uItemSize);
    } catch (const std::bad_alloc&) {
        const std::int32_t memErr = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
        WriteGuest(pErrorCode, &memErr, sizeof(memErr), __func__);
        return;
    }
    for (std::uint32_t idx = 0; idx < static_cast<std::uint32_t>(uLength); ++idx) {
        order[idx] = idx;
    }
    const auto* base = static_cast<const std::uint8_t*>(array);
    for (std::size_t width = 1; width < uLength; width *= 2) {
        for (std::size_t left = 0; left < uLength; left += 2 * width) {
            const std::size_t mid = std::min(left + width, uLength);
            const std::size_t right = std::min(left + 2 * width, uLength);
            std::size_t i = left;
            std::size_t j = mid;
            std::size_t k = left;
            while (i < mid && j < right) {
                const void* lhs = base + static_cast<std::size_t>(order[i]) * uItemSize;
                const void* rhs = base + static_cast<std::size_t>(order[j]) * uItemSize;
                if (cmp(context, lhs, rhs) <= 0) {
                    scratch[k++] = order[i++];
                } else {
                    scratch[k++] = order[j++];
                }
            }
            while (i < mid) scratch[k++] = order[i++];
            while (j < right) scratch[k++] = order[j++];
        }
        order.swap(scratch);
    }
    auto* mutableBase = static_cast<std::uint8_t*>(array);
    for (std::uint32_t start = 0; start < static_cast<std::uint32_t>(uLength); ++start) {
        if (order[start] == start) continue;
        ReadGuest(temp.data(), base + static_cast<std::size_t>(start) * uItemSize, uItemSize, __func__);
        std::uint32_t dst = start;
        while (order[dst] != start) {
            const std::uint32_t src = order[dst];
            ReadGuest(moveBuf.data(), base + static_cast<std::size_t>(src) * uItemSize, uItemSize, __func__);
            WriteGuest(mutableBase + static_cast<std::size_t>(dst) * uItemSize, moveBuf.data(), uItemSize, __func__);
            order[dst] = dst;
            dst = src;
        }
        WriteGuest(mutableBase + static_cast<std::size_t>(dst) * uItemSize, temp.data(), uItemSize, __func__);
        order[dst] = dst;
    }
}

std::int32_t APS5_VABI uprv_stableBinarySearch_nid_postfix(
    char* array, std::int32_t length, void* item, std::int32_t itemSize,
    std::int32_t (APS5_VABI* cmp)(const void*, const void*, const void*),
    const void* context) {
    if (length < 0 || itemSize <= 0 || !cmp) {
        throw std::invalid_argument(std::string(__func__) + ": invalid search arguments");
    }
    const std::size_t minBuiltinSize = RequireComparatorCallback(cmp, __func__);
    if (minBuiltinSize != 0 && static_cast<std::size_t>(itemSize) < minBuiltinSize) {
        throw std::invalid_argument(std::string(__func__) + ": item size smaller than comparator operand");
    }
    if (length > 0) {
        if (!array || !item) throw std::invalid_argument(std::string(__func__) + ": null search buffer");
        const auto uLength = static_cast<std::size_t>(length);
        const auto uItemSize = static_cast<std::size_t>(itemSize);
        if (ExceedsIcuSignedIndexLimit(length, itemSize)) {
            throw std::invalid_argument(std::string(__func__) + ": overflowing search size");
        }
        RequireReadable(array, uLength * uItemSize, __func__);
        RequireReadable(item, uItemSize, __func__);
    }
    const ComparatorScope scope(cmp);
    return uprv_stableBinarySearch(array, length, item, itemSize, HostComparatorTrampoline, context);
}

void APS5_VABI uprv_tzset_nid_postfix() {
    tzset_nid_postfix();
    uprv_tzset();
}

std::int32_t APS5_VABI uprv_timezone_nid_postfix() {
    return uprv_timezone();
}

const char* APS5_VABI uprv_tzname_nid_postfix(std::int32_t n) {
    if (n < 0 || n > 1) throw std::invalid_argument(std::string(__func__) + ": invalid timezone index");
    // HostThreadLocal, not thread_local: on Windows a module's thread_local destructor runs after emulated TLS freed the object.
    struct TzNames {
        std::string names[2];
    };
    struct TzNamesTag {};
    auto& names = HostThreadLocal<TzNames, TzNamesTag>().names;
    const char* name = uprv_tzname(n);
    if (!name) return nullptr;
#if U_PLATFORM_USES_ONLY_WIN32_API
    struct WinTzGuard {
        char* ptr;
        ~WinTzGuard() {
            if (ptr) uprv_free(ptr);
        }
    } guard{const_cast<char*>(name)};
#endif
    names[n] = name;
    return names[n].c_str();
}

}
