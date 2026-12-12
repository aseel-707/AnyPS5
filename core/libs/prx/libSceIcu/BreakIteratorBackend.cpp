#include "prx/libSceIcu/BreakIteratorBackend.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/ubrk.h"
#include "unicode/utext.h"
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace Icu::BreakIteratorBackend {

static_assert(sizeof(ParseErrorData) == sizeof(UParseError));

namespace {

constexpr std::int32_t MaxChunkLength = 16 * 1024 * 1024;

using GuestUTextClone = void* (APS5_VABI*)(void* dest, const void* src, std::int8_t deep, std::int32_t* status);
using GuestUTextNativeLength = std::int64_t (APS5_VABI*)(void* ut);
using GuestUTextAccess = std::int8_t (APS5_VABI*)(void* ut, std::int64_t nativeIndex, std::int8_t forward);
using GuestUTextExtract = std::int32_t (APS5_VABI*)(void* ut, std::int64_t nativeStart, std::int64_t nativeLimit,
                                                    char16_t* dest, std::int32_t destCapacity, std::int32_t* status);
using GuestUTextReplace = std::int32_t (APS5_VABI*)(void* ut, std::int64_t nativeStart, std::int64_t nativeLimit,
                                                    const char16_t* replacementText, std::int32_t replacementLength,
                                                    std::int32_t* status);
using GuestUTextCopy = void (APS5_VABI*)(void* ut, std::int64_t nativeStart, std::int64_t nativeLimit,
                                         std::int64_t destIndex, std::int8_t move, std::int32_t* status);
using GuestUTextMapOffsetToNative = std::int64_t (APS5_VABI*)(const void* ut);
using GuestUTextMapNativeIndexToUTF16 = std::int32_t (APS5_VABI*)(const void* ut, std::int64_t nativeIndex);
using GuestUTextClose = void (APS5_VABI*)(void* ut);

struct GuestUTextFuncs {
    std::int32_t tableSize;
    std::int32_t reserved1;
    std::int32_t reserved2;
    std::int32_t reserved3;
    GuestUTextClone clone;
    GuestUTextNativeLength nativeLength;
    GuestUTextAccess access;
    GuestUTextExtract extract;
    GuestUTextReplace replace;
    GuestUTextCopy copy;
    GuestUTextMapOffsetToNative mapOffsetToNative;
    GuestUTextMapNativeIndexToUTF16 mapNativeIndexToUTF16;
    GuestUTextClose close;
    GuestUTextClose spare1;
    GuestUTextClose spare2;
    GuestUTextClose spare3;
};

static_assert(sizeof(GuestUTextFuncs) == sizeof(UTextFuncs));

bool CopyIn(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
}

bool CopyOut(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
}

template <typename Fn>
void RequireExecutable(Fn fn, const char* caller) {
    if (!fn || !GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(fn))) {
        GuestFault_nid_no_patch(caller);
    }
}

template <typename Fn>
void RequireOptionalExecutable(Fn fn, const char* caller) {
    if (fn && !GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(fn))) {
        GuestFault_nid_no_patch(caller);
    }
}

struct SharedGuestUText {
    void* guestText = nullptr;
    UText ownedCopy{};
    bool usesOwnedCopy = false;
    bool ownedClone = false;
    GuestUTextFuncs funcs{};
    std::mutex mutex;
    std::atomic<std::int32_t> refCount{1};
};

struct HostChunkBuffer {
    std::vector<char16_t> chars;
};

void ReleaseShared(SharedGuestUText* shared) {
    if (!shared) return;
    if (shared->refCount.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        if (shared->ownedClone && shared->guestText && shared->funcs.close
            && GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(shared->funcs.close))) {
            shared->funcs.close(shared->guestText);
        }
        delete shared;
    }
}

struct UTextDeleter {
    void operator()(UText* ut) const noexcept {
        if (ut) utext_close(ut);
    }
};

using OwnedUText = std::unique_ptr<UText, UTextDeleter>;

struct SharedDeleter {
    void operator()(SharedGuestUText* shared) const noexcept { ReleaseShared(shared); }
};

using OwnedShared = std::unique_ptr<SharedGuestUText, SharedDeleter>;

void InvalidateBridge(UText* ut) {
    if (!ut) return;
    auto* buffer = const_cast<HostChunkBuffer*>(static_cast<const HostChunkBuffer*>(ut->q));
    if (buffer) buffer->chars.clear();
    ut->chunkContents = nullptr;
    ut->chunkLength = 0;
    ut->chunkOffset = 0;
    ut->nativeIndexingLimit = 0;
    ut->chunkNativeStart = 0;
    ut->chunkNativeLimit = 0;
}

void LoadGuestUTextFuncs(const UText& snapshot, GuestUTextFuncs& outFuncs, const char* caller) {
    if (snapshot.magic != UTEXT_MAGIC || snapshot.pFuncs == nullptr) {
        GuestFault_nid_no_patch(caller);
    }
    if (!CopyIn(&outFuncs, snapshot.pFuncs, sizeof(outFuncs))) {
        GuestFault_nid_no_patch(caller);
    }
    RequireExecutable(outFuncs.nativeLength, caller);
    RequireExecutable(outFuncs.access, caller);
    RequireOptionalExecutable(outFuncs.clone, caller);
    RequireOptionalExecutable(outFuncs.extract, caller);
    RequireOptionalExecutable(outFuncs.mapOffsetToNative, caller);
    RequireOptionalExecutable(outFuncs.mapNativeIndexToUTF16, caller);
    RequireOptionalExecutable(outFuncs.close, caller);
}

OwnedShared CreateSharedFromGuest(void* guestUText, bool deep, UErrorCode* status, const char* caller) {
    UText guestSnapshot{};
    if (!CopyIn(&guestSnapshot, guestUText, sizeof(guestSnapshot))) {
        GuestFault_nid_no_patch(caller);
    }
    GuestUTextFuncs guestFuncs{};
    LoadGuestUTextFuncs(guestSnapshot, guestFuncs, caller);
    if (guestFuncs.clone != nullptr) {
        std::int32_t cloneStatus = 0;
        void* clonedGuest = guestFuncs.clone(nullptr, guestUText, deep ? 1 : 0, &cloneStatus);
        if (cloneStatus > 0) {
            *status = static_cast<UErrorCode>(cloneStatus);
            return nullptr;
        }
        if (!clonedGuest) {
            *status = U_MEMORY_ALLOCATION_ERROR;
            return nullptr;
        }
        UText clonedSnapshot{};
        if (!CopyIn(&clonedSnapshot, clonedGuest, sizeof(clonedSnapshot))) {
            if (guestFuncs.close) guestFuncs.close(clonedGuest);
            GuestFault_nid_no_patch(caller);
        }
        GuestUTextFuncs clonedFuncs{};
        LoadGuestUTextFuncs(clonedSnapshot, clonedFuncs, caller);
        OwnedShared shared(new SharedGuestUText());
        shared->guestText = clonedGuest;
        shared->ownedClone = true;
        shared->funcs = clonedFuncs;
        return shared;
    }
    OwnedShared shared(new SharedGuestUText());
    shared->funcs = guestFuncs;
    if (guestSnapshot.extraSize == 0) {
        shared->ownedCopy = guestSnapshot;
        shared->usesOwnedCopy = true;
        shared->guestText = &shared->ownedCopy;
    } else {
        shared->guestText = guestUText;
    }
    return shared;
}

void SyncChunkFromGuest(UText* ut, SharedGuestUText* shared, const char* caller) {
    UText snapshot{};
    if (!CopyIn(&snapshot, shared->guestText, sizeof(snapshot))) {
        InvalidateBridge(ut);
        GuestFault_nid_no_patch(caller);
    }
    const bool validMeta = snapshot.chunkLength >= 0 && snapshot.chunkLength <= MaxChunkLength
                           && snapshot.chunkOffset >= 0 && snapshot.chunkOffset <= snapshot.chunkLength
                           && snapshot.nativeIndexingLimit >= 0 && snapshot.nativeIndexingLimit <= snapshot.chunkLength
                           && snapshot.chunkNativeStart >= 0 && snapshot.chunkNativeStart <= snapshot.chunkNativeLimit
                           && (snapshot.chunkLength == 0 || snapshot.chunkContents != nullptr);
    if (!validMeta) {
        InvalidateBridge(ut);
        GuestFault_nid_no_patch(caller);
    }
    std::vector<char16_t> staged;
    if (snapshot.chunkLength > 0) {
        const auto count = static_cast<std::size_t>(snapshot.chunkLength);
        if (count > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)) {
            InvalidateBridge(ut);
            GuestFault_nid_no_patch(caller);
        }
        staged.resize(count);
        if (!CopyIn(staged.data(), snapshot.chunkContents, count * sizeof(char16_t))) {
            InvalidateBridge(ut);
            GuestFault_nid_no_patch(caller);
        }
    }
    auto* buffer = const_cast<HostChunkBuffer*>(static_cast<const HostChunkBuffer*>(ut->q));
    buffer->chars.swap(staged);
    ut->chunkNativeStart = snapshot.chunkNativeStart;
    ut->chunkNativeLimit = snapshot.chunkNativeLimit;
    ut->nativeIndexingLimit = snapshot.nativeIndexingLimit;
    ut->chunkOffset = snapshot.chunkOffset;
    ut->chunkLength = snapshot.chunkLength;
    ut->providerProperties = snapshot.providerProperties;
    ut->chunkContents = buffer->chars.empty() ? nullptr : buffer->chars.data();
}

extern const UTextFuncs g_bridgeFuncs;

UText* U_CALLCONV BridgeClone(UText* dest, const UText* src, UBool deep, UErrorCode* status) {
    if (U_FAILURE(*status)) return dest;
    auto* srcShared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(src->p));
    if (!srcShared) {
        *status = U_ILLEGAL_ARGUMENT_ERROR;
        return dest;
    }
    OwnedShared newShared;
    {
        std::lock_guard lock(srcShared->mutex);
        if (srcShared->funcs.clone != nullptr || srcShared->usesOwnedCopy) {
            newShared = CreateSharedFromGuest(srcShared->guestText, deep != 0, status, "ubrk_safeClone");
            if (U_FAILURE(*status) || !newShared) return dest;
        } else {
            srcShared->refCount.fetch_add(1, std::memory_order_relaxed);
            newShared.reset(srcShared);
        }
    }
    auto newBuffer = std::make_unique<HostChunkBuffer>();
    if (src->q) {
        newBuffer->chars = static_cast<const HostChunkBuffer*>(src->q)->chars;
    }
    UText* result = utext_setup(dest, 0, status);
    if (U_FAILURE(*status) || !result) return result;
    result->pFuncs = &g_bridgeFuncs;
    result->p = newShared.release();
    result->q = newBuffer.release();
    result->providerProperties = src->providerProperties;
    result->chunkNativeStart = src->chunkNativeStart;
    result->chunkNativeLimit = src->chunkNativeLimit;
    result->nativeIndexingLimit = src->nativeIndexingLimit;
    result->chunkOffset = src->chunkOffset;
    result->chunkLength = src->chunkLength;
    auto* buffer = static_cast<const HostChunkBuffer*>(result->q);
    result->chunkContents = buffer->chars.empty() ? nullptr : buffer->chars.data();
    return result;
}

int64_t U_CALLCONV BridgeNativeLength(UText* ut) {
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
    if (!shared || !shared->funcs.nativeLength) return 0;
    RequireExecutable(shared->funcs.nativeLength, "ubrk_setUText");
    std::lock_guard lock(shared->mutex);
    const std::int64_t length = shared->funcs.nativeLength(shared->guestText);
    if (length < 0) GuestFault_nid_no_patch("ubrk_setUText");
    return length;
}

UBool U_CALLCONV BridgeAccess(UText* ut, int64_t nativeIndex, UBool forward) {
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
    if (!shared || !shared->funcs.access) return false;
    RequireExecutable(shared->funcs.access, "ubrk_setUText");
    std::lock_guard lock(shared->mutex);
    const std::int8_t ok = shared->funcs.access(shared->guestText, nativeIndex, forward ? 1 : 0);
    SyncChunkFromGuest(ut, shared, "ubrk_setUText");
    return ok != 0;
}

int32_t U_CALLCONV BridgeMapNativeIndexToUTF16(const UText* ut, int64_t nativeIndex) {
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
    if (!shared || !shared->funcs.mapNativeIndexToUTF16) {
        const std::int64_t delta = nativeIndex - ut->chunkNativeStart;
        if (delta < 0 || delta > ut->chunkLength) GuestFault_nid_no_patch("ubrk_setUText");
        return static_cast<std::int32_t>(delta);
    }
    RequireExecutable(shared->funcs.mapNativeIndexToUTF16, "ubrk_setUText");
    std::lock_guard lock(shared->mutex);
    const std::int32_t offset = shared->funcs.mapNativeIndexToUTF16(shared->guestText, nativeIndex);
    if (offset < 0 || offset > ut->chunkLength) GuestFault_nid_no_patch("ubrk_setUText");
    return offset;
}

int32_t U_CALLCONV BridgeExtract(UText* ut, int64_t nativeStart, int64_t nativeLimit, char16_t* dest,
                                 int32_t destCapacity, UErrorCode* status) {
    if (U_FAILURE(*status)) return 0;
    if (destCapacity < 0 || (dest == nullptr && destCapacity > 0)) {
        *status = U_ILLEGAL_ARGUMENT_ERROR;
        return 0;
    }
    const std::int64_t length = BridgeNativeLength(ut);
    if (nativeStart < 0) nativeStart = 0;
    if (nativeLimit < 0 || nativeLimit > length) nativeLimit = length;
    if (nativeStart >= nativeLimit) {
        if (destCapacity > 0) dest[0] = 0;
        return 0;
    }
    std::int32_t total = 0;
    std::int64_t pos = nativeStart;
    while (pos < nativeLimit) {
        if (pos < ut->chunkNativeStart || pos >= ut->chunkNativeLimit) {
            if (!BridgeAccess(ut, pos, true)) break;
        }
        if (ut->chunkLength <= 0 || ut->chunkContents == nullptr) break;
        std::int32_t startOff = 0;
        if (pos > ut->chunkNativeStart) {
            if (pos - ut->chunkNativeStart <= ut->nativeIndexingLimit) {
                startOff = static_cast<std::int32_t>(pos - ut->chunkNativeStart);
            } else {
                startOff = BridgeMapNativeIndexToUTF16(ut, pos);
            }
        }
        std::int32_t endOff = ut->chunkLength;
        if (nativeLimit < ut->chunkNativeLimit) {
            if (nativeLimit - ut->chunkNativeStart <= ut->nativeIndexingLimit) {
                endOff = static_cast<std::int32_t>(nativeLimit - ut->chunkNativeStart);
            } else {
                endOff = BridgeMapNativeIndexToUTF16(ut, nativeLimit);
            }
        }
        if (endOff <= startOff) break;
        const std::int32_t avail = endOff - startOff;
        if (dest != nullptr && total < destCapacity) {
            const std::int32_t remaining = destCapacity - total;
            const std::int32_t toCopy = remaining < avail ? remaining : avail;
            std::memcpy(dest + total, ut->chunkContents + startOff,
                        static_cast<std::size_t>(toCopy) * sizeof(char16_t));
        }
        if (avail > std::numeric_limits<std::int32_t>::max() - total) {
            *status = U_BUFFER_OVERFLOW_ERROR;
            return std::numeric_limits<std::int32_t>::max();
        }
        total += avail;
        if (nativeLimit <= ut->chunkNativeLimit) break;
        pos = ut->chunkNativeLimit;
    }
    if (total < destCapacity) {
        dest[total] = 0;
    } else if (total == destCapacity) {
        *status = U_STRING_NOT_TERMINATED_WARNING;
    } else {
        *status = U_BUFFER_OVERFLOW_ERROR;
    }
    return total;
}

int64_t U_CALLCONV BridgeMapOffsetToNative(const UText* ut) {
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
    if (!shared || !shared->funcs.mapOffsetToNative) {
        return ut->chunkNativeStart + ut->chunkOffset;
    }
    RequireExecutable(shared->funcs.mapOffsetToNative, "ubrk_setUText");
    std::lock_guard lock(shared->mutex);
    const std::int32_t offset = ut->chunkOffset;
    if (!CopyOut(static_cast<std::uint8_t*>(shared->guestText) + offsetof(UText, chunkOffset), &offset,
                 sizeof(offset))) {
        GuestFault_nid_no_patch("ubrk_setUText");
    }
    const std::int64_t nativeIndex = shared->funcs.mapOffsetToNative(shared->guestText);
    if (nativeIndex < ut->chunkNativeStart || nativeIndex > ut->chunkNativeLimit) {
        GuestFault_nid_no_patch("ubrk_setUText");
    }
    return nativeIndex;
}

void U_CALLCONV BridgeClose(UText* ut) {
    if (!ut) return;
    delete const_cast<HostChunkBuffer*>(static_cast<const HostChunkBuffer*>(ut->q));
    ut->q = nullptr;
    ReleaseShared(const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p)));
    ut->p = nullptr;
}

const UTextFuncs g_bridgeFuncs = {
    static_cast<std::int32_t>(sizeof(UTextFuncs)),
    0,
    0,
    0,
    BridgeClone,
    BridgeNativeLength,
    BridgeAccess,
    BridgeExtract,
    nullptr,
    nullptr,
    BridgeMapOffsetToNative,
    BridgeMapNativeIndexToUTF16,
    BridgeClose,
    nullptr,
    nullptr,
    nullptr,
};

OwnedUText BuildBridgeUText(void* guestUText, UErrorCode* status, const char* caller) {
    OwnedShared shared = CreateSharedFromGuest(guestUText, false, status, caller);
    if (U_FAILURE(*status) || !shared) return nullptr;
    auto buffer = std::make_unique<HostChunkBuffer>();
    OwnedUText hostText(utext_setup(nullptr, 0, status));
    if (U_FAILURE(*status) || !hostText) return nullptr;
    SharedGuestUText* sharedRaw = shared.get();
    hostText->pFuncs = &g_bridgeFuncs;
    hostText->p = shared.release();
    hostText->q = buffer.release();
    SyncChunkFromGuest(hostText.get(), sharedRaw, caller);
    return hostText;
}

}

void* Open(std::int32_t type, const char* locale, const char16_t* text, std::int32_t textLength, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UBreakIterator* bi = ubrk_open(static_cast<UBreakIteratorType>(type), locale, text, textLength, &local);
    *status = static_cast<std::int32_t>(local);
    return bi;
}

void* OpenRules(const char16_t* rules, std::int32_t rulesLength, const char16_t* text, std::int32_t textLength,
                ParseErrorData* parseError, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UParseError hostParseError{};
    UParseError* parseErrorPtr = nullptr;
    if (parseError) {
        std::memcpy(&hostParseError, parseError, sizeof(hostParseError));
        parseErrorPtr = &hostParseError;
    }
    UBreakIterator* bi = ubrk_openRules(rules, rulesLength, text, textLength, parseErrorPtr, &local);
    if (parseError) {
        std::memcpy(parseError, &hostParseError, sizeof(hostParseError));
    }
    *status = static_cast<std::int32_t>(local);
    return bi;
}

void* OpenBinaryRules(const std::uint8_t* binaryRules, std::int32_t rulesLength, const char16_t* text,
                      std::int32_t textLength, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UBreakIterator* bi = ubrk_openBinaryRules(binaryRules, rulesLength, text, textLength, &local);
    *status = static_cast<std::int32_t>(local);
    return bi;
}

void* SafeClone(const void* bi, std::int32_t* bufferSize, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UBreakIterator* cloned = ubrk_safeClone(static_cast<const UBreakIterator*>(bi), nullptr, bufferSize, &local);
    *status = static_cast<std::int32_t>(local);
    return cloned;
}

void Close(void* bi) {
    ubrk_close(static_cast<UBreakIterator*>(bi));
}

void SetText(void* bi, const char16_t* text, std::int32_t textLength, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    ubrk_setText(static_cast<UBreakIterator*>(bi), text, textLength, &local);
    *status = static_cast<std::int32_t>(local);
}

void SetUText(void* bi, void* guestUText, std::int32_t* status, const char* caller) {
    auto local = static_cast<UErrorCode>(*status);
    OwnedUText bridged = BuildBridgeUText(guestUText, &local, caller);
    if (bridged) {
        ubrk_setUText(static_cast<UBreakIterator*>(bi), bridged.get(), &local);
    }
    *status = static_cast<std::int32_t>(local);
}

void RefreshUText(void* bi, void* guestUText, std::int32_t* status, const char* caller) {
    auto local = static_cast<UErrorCode>(*status);
    if (!guestUText) {
        ubrk_refreshUText(static_cast<UBreakIterator*>(bi), nullptr, &local);
        *status = static_cast<std::int32_t>(local);
        return;
    }
    OwnedUText bridged = BuildBridgeUText(guestUText, &local, caller);
    if (bridged) {
        ubrk_refreshUText(static_cast<UBreakIterator*>(bi), bridged.get(), &local);
    }
    *status = static_cast<std::int32_t>(local);
}

std::int32_t Current(const void* bi) {
    return ubrk_current(static_cast<const UBreakIterator*>(bi));
}

std::int32_t Next(void* bi) {
    return ubrk_next(static_cast<UBreakIterator*>(bi));
}

std::int32_t Previous(void* bi) {
    return ubrk_previous(static_cast<UBreakIterator*>(bi));
}

std::int32_t First(void* bi) {
    return ubrk_first(static_cast<UBreakIterator*>(bi));
}

std::int32_t Last(void* bi) {
    return ubrk_last(static_cast<UBreakIterator*>(bi));
}

std::int32_t Preceding(void* bi, std::int32_t offset) {
    return ubrk_preceding(static_cast<UBreakIterator*>(bi), offset);
}

std::int32_t Following(void* bi, std::int32_t offset) {
    return ubrk_following(static_cast<UBreakIterator*>(bi), offset);
}

std::int8_t IsBoundary(void* bi, std::int32_t offset) {
    return ubrk_isBoundary(static_cast<UBreakIterator*>(bi), offset);
}

std::int32_t GetRuleStatus(void* bi) {
    return ubrk_getRuleStatus(static_cast<UBreakIterator*>(bi));
}

std::int32_t GetRuleStatusVec(void* bi, std::int32_t* fillInVec, std::int32_t capacity, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t count = ubrk_getRuleStatusVec(static_cast<UBreakIterator*>(bi), fillInVec, capacity, &local);
    *status = static_cast<std::int32_t>(local);
    return count;
}

const char* GetLocaleByType(const void* bi, std::int32_t type, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const char* locale = ubrk_getLocaleByType(static_cast<const UBreakIterator*>(bi),
                                              static_cast<ULocDataLocaleType>(type), &local);
    *status = static_cast<std::int32_t>(local);
    return locale;
}

std::int32_t GetBinaryRules(void* bi, std::uint8_t* binaryRules, std::int32_t rulesCapacity, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t length = ubrk_getBinaryRules(static_cast<UBreakIterator*>(bi), binaryRules, rulesCapacity, &local);
    *status = static_cast<std::int32_t>(local);
    return length;
}

std::int32_t CountAvailable() {
    return ubrk_countAvailable();
}

const char* GetAvailable(std::int32_t index) {
    return ubrk_getAvailable(index);
}

}
