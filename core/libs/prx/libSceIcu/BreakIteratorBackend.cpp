#include "prx/libSceIcu/BreakIteratorBackend.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/ubrk.h"
#include "unicode/utext.h"
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace Icu::BreakIteratorBackend {

static_assert(sizeof(ParseErrorData) == sizeof(UParseError));

namespace {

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

struct SharedGuestUText {
    void* guestText = nullptr;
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
        delete shared;
    }
}

void SyncChunkFromGuest(UText* ut, SharedGuestUText* shared, const char* caller) {
    UText snapshot{};
    if (!CopyIn(&snapshot, shared->guestText, sizeof(snapshot))) {
        GuestFault_nid_no_patch(caller);
    }
    auto* buffer = const_cast<HostChunkBuffer*>(static_cast<const HostChunkBuffer*>(ut->q));
    ut->chunkNativeStart = snapshot.chunkNativeStart;
    ut->chunkNativeLimit = snapshot.chunkNativeLimit;
    ut->nativeIndexingLimit = snapshot.nativeIndexingLimit;
    ut->chunkOffset = snapshot.chunkOffset;
    ut->chunkLength = snapshot.chunkLength;
    ut->providerProperties = snapshot.providerProperties;
    if (snapshot.chunkLength > 0 && snapshot.chunkContents != nullptr) {
        const auto count = static_cast<std::size_t>(snapshot.chunkLength);
        buffer->chars.resize(count);
        if (!CopyIn(buffer->chars.data(), snapshot.chunkContents, count * sizeof(char16_t))) {
            GuestFault_nid_no_patch(caller);
        }
        ut->chunkContents = buffer->chars.data();
    } else {
        buffer->chars.clear();
        ut->chunkContents = nullptr;
    }
}

extern const UTextFuncs g_bridgeFuncs;

UText* U_CALLCONV BridgeClone(UText* dest, const UText* src, UBool, UErrorCode* status) {
    if (U_FAILURE(*status)) return dest;
    UText* result = utext_setup(dest, 0, status);
    if (U_FAILURE(*status) || !result) return result;
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(src->p));
    shared->refCount.fetch_add(1, std::memory_order_relaxed);
    auto* buffer = new HostChunkBuffer();
    if (src->q) {
        buffer->chars = static_cast<const HostChunkBuffer*>(src->q)->chars;
    }
    result->pFuncs = &g_bridgeFuncs;
    result->p = shared;
    result->q = buffer;
    result->providerProperties = src->providerProperties;
    result->chunkNativeStart = src->chunkNativeStart;
    result->chunkNativeLimit = src->chunkNativeLimit;
    result->nativeIndexingLimit = src->nativeIndexingLimit;
    result->chunkOffset = src->chunkOffset;
    result->chunkLength = src->chunkLength;
    result->chunkContents = buffer->chars.empty() ? nullptr : buffer->chars.data();
    return result;
}

int64_t U_CALLCONV BridgeNativeLength(UText* ut) {
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
    if (!shared || !shared->funcs.nativeLength) return 0;
    std::lock_guard lock(shared->mutex);
    return shared->funcs.nativeLength(shared->guestText);
}

UBool U_CALLCONV BridgeAccess(UText* ut, int64_t nativeIndex, UBool forward) {
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
    if (!shared || !shared->funcs.access) return false;
    std::lock_guard lock(shared->mutex);
    const std::int8_t ok = shared->funcs.access(shared->guestText, nativeIndex, forward ? 1 : 0);
    SyncChunkFromGuest(ut, shared, "ubrk_setUText");
    return ok != 0;
}

int32_t U_CALLCONV BridgeExtract(UText* ut, int64_t nativeStart, int64_t nativeLimit, char16_t* dest,
                                 int32_t destCapacity, UErrorCode* status) {
    if (U_FAILURE(*status)) return 0;
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
    if (!shared || !shared->funcs.extract) {
        *status = U_UNSUPPORTED_ERROR;
        return 0;
    }
    std::lock_guard lock(shared->mutex);
    std::int32_t guestStatus = static_cast<std::int32_t>(*status);
    const std::int32_t count = shared->funcs.extract(shared->guestText, nativeStart, nativeLimit, dest,
                                                     destCapacity, &guestStatus);
    *status = static_cast<UErrorCode>(guestStatus);
    return count;
}

int64_t U_CALLCONV BridgeMapOffsetToNative(const UText* ut) {
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
    if (!shared || !shared->funcs.mapOffsetToNative) {
        return ut->chunkNativeStart + ut->chunkOffset;
    }
    std::lock_guard lock(shared->mutex);
    const std::int32_t offset = ut->chunkOffset;
    CopyOut(static_cast<std::uint8_t*>(shared->guestText) + offsetof(UText, chunkOffset), &offset, sizeof(offset));
    return shared->funcs.mapOffsetToNative(shared->guestText);
}

int32_t U_CALLCONV BridgeMapNativeIndexToUTF16(const UText* ut, int64_t nativeIndex) {
    auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
    if (!shared || !shared->funcs.mapNativeIndexToUTF16) {
        return static_cast<std::int32_t>(nativeIndex - ut->chunkNativeStart);
    }
    std::lock_guard lock(shared->mutex);
    return shared->funcs.mapNativeIndexToUTF16(shared->guestText, nativeIndex);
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

UText* BuildBridgeUText(void* guestUText, UErrorCode* status, const char* caller) {
    UText guestSnapshot{};
    if (!CopyIn(&guestSnapshot, guestUText, sizeof(guestSnapshot))) {
        GuestFault_nid_no_patch(caller);
    }
    if (guestSnapshot.magic != UTEXT_MAGIC || guestSnapshot.pFuncs == nullptr) {
        GuestFault_nid_no_patch(caller);
    }
    GuestUTextFuncs guestFuncs{};
    if (!CopyIn(&guestFuncs, guestSnapshot.pFuncs, sizeof(guestFuncs))) {
        GuestFault_nid_no_patch(caller);
    }
    if (!guestFuncs.nativeLength || !guestFuncs.access) {
        GuestFault_nid_no_patch(caller);
    }
    UText* hostText = utext_setup(nullptr, 0, status);
    if (U_FAILURE(*status) || !hostText) return nullptr;
    auto* shared = new SharedGuestUText();
    shared->guestText = guestUText;
    shared->funcs = guestFuncs;
    auto* buffer = new HostChunkBuffer();
    hostText->pFuncs = &g_bridgeFuncs;
    hostText->p = shared;
    hostText->q = buffer;
    SyncChunkFromGuest(hostText, shared, caller);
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
    UText* bridged = BuildBridgeUText(guestUText, &local, caller);
    if (bridged) {
        ubrk_setUText(static_cast<UBreakIterator*>(bi), bridged, &local);
        utext_close(bridged);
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
    UText* bridged = BuildBridgeUText(guestUText, &local, caller);
    if (bridged) {
        ubrk_refreshUText(static_cast<UBreakIterator*>(bi), bridged, &local);
        utext_close(bridged);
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
