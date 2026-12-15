#include "prx/libSceIcu/BreakIteratorBackend.hpp"
#include "prx/libSceIcu/BreakIteratorInternal.hpp"
#include "prx/libSceIcu/Configuration.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/HostThreadLocal.hpp"
#include "unicode/brkiter.h"
#include "unicode/ubrk.h"
#include "unicode/utext.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <utility>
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

bool IsWritable(void* destination, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestWritable_nid_no_patch(destination, bytes);
    errno = savedErrno;
    return ok;
}

template <typename Fn>
bool IsExecutable(Fn fn) {
    return fn && GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(fn));
}

template <typename Fn>
bool IsOptionalExecutable(Fn fn) {
    return !fn || GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(fn));
}

using BridgeFaultScope = FaultScope;

thread_local BridgeFaultScope* g_activeFaultScope = nullptr;

struct GuestCallbackDepthTag {};

std::uint32_t& GuestCallbackDepth() noexcept {
    return HostThreadLocal<std::uint32_t, GuestCallbackDepthTag>();
}

class GuestCallbackScope {
public:
    GuestCallbackScope() noexcept {
        ++GuestCallbackDepth();
    }

    GuestCallbackScope(const GuestCallbackScope&) = delete;
    GuestCallbackScope& operator=(const GuestCallbackScope&) = delete;

    ~GuestCallbackScope() noexcept {
        --GuestCallbackDepth();
    }
};

void RecordBridgeFault(const char* caller) noexcept {
    if (g_activeFaultScope) {
        g_activeFaultScope->RecordCaller(caller);
    }
}

void RecordBridgeException() noexcept {
    if (g_activeFaultScope) {
        g_activeFaultScope->RecordException(std::current_exception());
    }
}

bool HasActiveBridgeFault() noexcept {
    return g_activeFaultScope && g_activeFaultScope->HasFault();
}

constexpr std::int32_t UtextHeapAllocated = 1;
constexpr std::int32_t UtextOpen = 4;

struct AdoptedGuestUText {
    void* guestText = nullptr;
    GuestUTextClose closeFn = nullptr;
    bool heapAllocated = false;
};

struct SharedGuestUText {
    void* guestText = nullptr;
    UText ownedCopy{};
    bool usesOwnedCopy = false;
    bool ownedClone = false;
    AdoptedGuestUText adopted{};
    GuestUTextFuncs funcs{};
    std::mutex mutex;
    std::uint64_t nextChunkToken = 0;
    std::uint64_t activeChunkToken = 0;
    std::int64_t activeChunkNativeStart = 0;
    std::int64_t activeChunkNativeLimit = 0;
    std::int32_t activeChunkLength = 0;
    std::int32_t activeChunkNativeIndexingLimit = 0;
    std::int32_t activeChunkUtf16Base = 0;
    std::atomic<std::int32_t> refCount{1};
};

struct HostChunkBuffer {
    std::vector<char16_t> chars;
    std::uint64_t chunkToken = 0;
    bool hasAccessOrigin = false;
    std::int64_t lastAccessIndex = 0;
    std::int32_t lastAccessChunkOffset = 0;
    bool lastAccessForward = true;
    bool lastAccessOk = false;
};

void CloseAdoptedGuestUText(const AdoptedGuestUText& adopted) noexcept {
    if (!adopted.guestText) return;
    if (adopted.closeFn && IsExecutable(adopted.closeFn)) {
        try {
            const GuestCallbackScope callbackScope;
            adopted.closeFn(adopted.guestText);
        } catch (...) {
        }
    }
    auto* base = static_cast<std::uint8_t*>(adopted.guestText);
    std::int32_t flags = 0;
    bool writable = CopyIn(&flags, base + offsetof(UText, flags), sizeof(flags));
    if (writable) {
        flags &= ~UtextOpen;
        writable = CopyOut(base + offsetof(UText, flags), &flags, sizeof(flags));
    }
    if (writable) {
        const void* nullFuncs = nullptr;
        writable = CopyOut(base + offsetof(UText, pFuncs), &nullFuncs, sizeof(nullFuncs));
    }
    if (writable && adopted.heapAllocated) {
        const std::uint32_t zeroMagic = 0;
        if (CopyOut(base + offsetof(UText, magic), &zeroMagic, sizeof(zeroMagic))) {
            try {
                const GuestCallbackScope callbackScope;
                IcuReleaseMemory_nid_no_patch(adopted.guestText);
            } catch (...) {
            }
        }
    }
}

void ReleaseShared(SharedGuestUText* shared) {
    if (!shared) return;
    if (shared->refCount.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        if (shared->ownedClone && shared->adopted.guestText) {
            CloseAdoptedGuestUText(shared->adopted);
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

void InvalidateBridge(UText* ut) noexcept {
    if (!ut) return;
    auto* buffer = const_cast<HostChunkBuffer*>(static_cast<const HostChunkBuffer*>(ut->q));
    if (buffer) {
        buffer->chars.clear();
        buffer->chunkToken = 0;
        buffer->hasAccessOrigin = false;
        buffer->lastAccessChunkOffset = 0;
    }
    ut->chunkContents = nullptr;
    ut->chunkLength = 0;
    ut->chunkOffset = 0;
    ut->nativeIndexingLimit = 0;
    ut->chunkNativeStart = 0;
    ut->chunkNativeLimit = 0;
}

bool LoadGuestUTextFuncs(const UText& snapshot, GuestUTextFuncs& outFuncs) {
    if (snapshot.magic != UTEXT_MAGIC || snapshot.pFuncs == nullptr) {
        return false;
    }
    if (!CopyIn(&outFuncs, snapshot.pFuncs, sizeof(outFuncs))) {
        return false;
    }
    return IsExecutable(outFuncs.nativeLength)
           && IsExecutable(outFuncs.access)
           && IsOptionalExecutable(outFuncs.clone)
           && IsOptionalExecutable(outFuncs.extract)
           && IsOptionalExecutable(outFuncs.mapOffsetToNative)
           && IsOptionalExecutable(outFuncs.mapNativeIndexToUTF16)
           && IsOptionalExecutable(outFuncs.close);
}

using ActiveSharedUTextList = std::vector<const SharedGuestUText*>;

struct ActiveSharedUTextsTag {};

ActiveSharedUTextList& ActiveSharedUTexts() {
    return HostThreadLocal<ActiveSharedUTextList, ActiveSharedUTextsTag>();
}

bool IsActiveSharedUText(const SharedGuestUText* shared) {
    const auto& active = ActiveSharedUTexts();
    return std::find(active.begin(), active.end(), shared) != active.end();
}

class SharedUTextLock {
public:
    SharedUTextLock() noexcept = default;
    SharedUTextLock(const SharedUTextLock&) = delete;
    SharedUTextLock& operator=(const SharedUTextLock&) = delete;

    bool TryAcquire(SharedGuestUText& shared) {
        if (IsActiveSharedUText(&shared)) return false;
        if (IsInGuestCallback()) {
            if (!shared.mutex.try_lock()) return false;
        } else {
            shared.mutex.lock();
        }
        try {
            ActiveSharedUTexts().push_back(&shared);
        } catch (...) {
            shared.mutex.unlock();
            throw;
        }
        shared_ = &shared;
        return true;
    }

    ~SharedUTextLock() noexcept {
        if (!shared_) return;
        auto& active = ActiveSharedUTexts();
        const auto it = std::find(active.rbegin(), active.rend(), shared_);
        if (it != active.rend()) active.erase(std::next(it).base());
        shared_->mutex.unlock();
    }

private:
    SharedGuestUText* shared_ = nullptr;
};

OwnedShared CreateSharedFromGuest(void* guestUText, bool deep, UErrorCode* status, const char* caller, bool deferFault) {
    UText guestSnapshot{};
    if (!CopyIn(&guestSnapshot, guestUText, sizeof(guestSnapshot))) {
        if (deferFault) {
            RecordBridgeFault(caller);
            if (status) *status = U_INTERNAL_PROGRAM_ERROR;
            return nullptr;
        }
        GuestFault_nid_no_patch(caller);
    }
    GuestUTextFuncs guestFuncs{};
    if (!LoadGuestUTextFuncs(guestSnapshot, guestFuncs)) {
        if (deferFault) {
            RecordBridgeFault(caller);
            if (status) *status = U_INTERNAL_PROGRAM_ERROR;
            return nullptr;
        }
        GuestFault_nid_no_patch(caller);
    }
    if (guestFuncs.clone != nullptr) {
        std::int32_t cloneStatus = 0;
        void* clonedGuest = nullptr;
        {
            const GuestCallbackScope callbackScope;
            clonedGuest = guestFuncs.clone(nullptr, guestUText, deep ? 1 : 0, &cloneStatus);
        }
        if (cloneStatus > 0) {
            *status = static_cast<UErrorCode>(cloneStatus);
            return nullptr;
        }
        if (!clonedGuest) {
            *status = U_MEMORY_ALLOCATION_ERROR;
            return nullptr;
        }
        UText clonedSnapshot{};
        if (!CopyIn(&clonedSnapshot, clonedGuest, sizeof(clonedSnapshot))
            || !IsWritable(clonedGuest, sizeof(clonedSnapshot))) {
            if (deferFault) {
                RecordBridgeFault(caller);
                if (status) *status = U_INTERNAL_PROGRAM_ERROR;
                return nullptr;
            }
            GuestFault_nid_no_patch(caller);
        }
        GuestUTextFuncs clonedFuncs{};
        if (!LoadGuestUTextFuncs(clonedSnapshot, clonedFuncs)) {
            if (clonedSnapshot.magic == UTEXT_MAGIC && (clonedSnapshot.flags & UtextOpen) != 0
                && clonedSnapshot.pFuncs != nullptr) {
                GuestUTextFuncs fallbackFuncs{};
                if (CopyIn(&fallbackFuncs, clonedSnapshot.pFuncs, sizeof(fallbackFuncs))
                    && IsOptionalExecutable(fallbackFuncs.close)) {
                    const AdoptedGuestUText rejected{
                        clonedGuest,
                        fallbackFuncs.close,
                        (clonedSnapshot.flags & UtextHeapAllocated) != 0,
                    };
                    CloseAdoptedGuestUText(rejected);
                }
            }
            if (deferFault) {
                RecordBridgeFault(caller);
                if (status) *status = U_INTERNAL_PROGRAM_ERROR;
                return nullptr;
            }
            GuestFault_nid_no_patch(caller);
        }
        OwnedShared shared(new SharedGuestUText());
        shared->guestText = clonedGuest;
        shared->ownedClone = true;
        shared->adopted = {
            clonedGuest,
            clonedFuncs.close,
            (clonedSnapshot.flags & UtextHeapAllocated) != 0,
        };
        shared->funcs = clonedFuncs;
        return shared;
    }
    if (guestSnapshot.extraSize != 0) {
        if (status) *status = U_UNSUPPORTED_ERROR;
        return nullptr;
    }
    OwnedShared shared(new SharedGuestUText());
    shared->funcs = guestFuncs;
    shared->ownedCopy = guestSnapshot;
    shared->usesOwnedCopy = true;
    shared->guestText = &shared->ownedCopy;
    return shared;
}

bool IsChunkMetadataValid(const UText& snapshot, bool checkAccess, std::int64_t accessedIndex, bool accessForward,
                          bool accessOk) noexcept {
    bool validMeta = snapshot.chunkLength >= 0 && snapshot.chunkLength <= MaxChunkLength
                     && snapshot.chunkOffset >= 0 && snapshot.chunkOffset <= snapshot.chunkLength
                     && snapshot.nativeIndexingLimit >= 0 && snapshot.nativeIndexingLimit <= snapshot.chunkLength
                     && snapshot.chunkNativeStart >= 0 && snapshot.chunkNativeStart <= snapshot.chunkNativeLimit
                     && (snapshot.chunkLength == 0 || snapshot.chunkContents != nullptr);
    if (validMeta && checkAccess && accessOk) {
        validMeta = snapshot.chunkLength > 0 && snapshot.chunkContents != nullptr
                    && snapshot.chunkNativeStart < snapshot.chunkNativeLimit;
        if (validMeta) {
            if (accessForward) {
                validMeta = snapshot.chunkOffset < snapshot.chunkLength
                            && (accessedIndex < 0
                                    ? (snapshot.chunkNativeStart == 0 && snapshot.chunkOffset == 0)
                                    : (accessedIndex >= snapshot.chunkNativeStart
                                       && accessedIndex < snapshot.chunkNativeLimit));
            } else {
                validMeta = snapshot.chunkOffset > 0
                            && (accessedIndex <= snapshot.chunkNativeLimit
                                    ? accessedIndex > snapshot.chunkNativeStart
                                    : snapshot.chunkOffset == snapshot.chunkLength);
            }
        }
    }
    return validMeta;
}

bool SyncChunkFromGuest(UText* ut, SharedGuestUText* shared, const char* caller, bool deferFault,
                        bool checkAccess = false, std::int64_t accessedIndex = 0, bool accessForward = true,
                        bool accessOk = false) {
    UText snapshot{};
    if (!CopyIn(&snapshot, shared->guestText, sizeof(snapshot))) {
        InvalidateBridge(ut);
        if (deferFault) {
            RecordBridgeFault(caller);
            return false;
        }
        GuestFault_nid_no_patch(caller);
    }
    if (!IsChunkMetadataValid(snapshot, checkAccess, accessedIndex, accessForward, accessOk)) {
        InvalidateBridge(ut);
        if (deferFault) {
            RecordBridgeFault(caller);
            return false;
        }
        GuestFault_nid_no_patch(caller);
    }
    std::vector<char16_t> staged;
    if (snapshot.chunkLength > 0) {
        std::size_t remaining = static_cast<std::size_t>(snapshot.chunkLength);
        if (remaining > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)) {
            InvalidateBridge(ut);
            if (deferFault) {
                RecordBridgeFault(caller);
                return false;
            }
            GuestFault_nid_no_patch(caller);
        }
        const auto base = reinterpret_cast<std::uintptr_t>(snapshot.chunkContents);
        std::size_t byteOffset = 0;
        char16_t chunk[2048];
        while (remaining > 0) {
            if (byteOffset > std::numeric_limits<std::uintptr_t>::max() - base) {
                InvalidateBridge(ut);
                if (deferFault) {
                    RecordBridgeFault(caller);
                    return false;
                }
                GuestFault_nid_no_patch(caller);
            }
            const std::size_t units = std::min<std::size_t>(remaining, sizeof(chunk) / sizeof(char16_t));
            const std::size_t bytes = units * sizeof(char16_t);
            if (!CopyIn(chunk, reinterpret_cast<const void*>(base + byteOffset), bytes)) {
                InvalidateBridge(ut);
                if (deferFault) {
                    RecordBridgeFault(caller);
                    return false;
                }
                GuestFault_nid_no_patch(caller);
            }
            staged.insert(staged.end(), chunk, chunk + units);
            byteOffset += bytes;
            remaining -= units;
        }
    }
    auto* buffer = const_cast<HostChunkBuffer*>(static_cast<const HostChunkBuffer*>(ut->q));
    buffer->chars.swap(staged);
    const std::uint64_t token = ++shared->nextChunkToken;
    shared->activeChunkToken = token;
    shared->activeChunkNativeStart = snapshot.chunkNativeStart;
    shared->activeChunkNativeLimit = snapshot.chunkNativeLimit;
    shared->activeChunkLength = snapshot.chunkLength;
    shared->activeChunkNativeIndexingLimit = snapshot.nativeIndexingLimit;
    shared->activeChunkUtf16Base = 0;
    buffer->chunkToken = token;
    buffer->hasAccessOrigin = checkAccess;
    if (checkAccess) {
        buffer->lastAccessIndex = accessedIndex;
        buffer->lastAccessChunkOffset = snapshot.chunkOffset;
        buffer->lastAccessForward = accessForward;
        buffer->lastAccessOk = accessOk;
    }
    ut->chunkNativeStart = snapshot.chunkNativeStart;
    ut->chunkNativeLimit = snapshot.chunkNativeLimit;
    ut->nativeIndexingLimit = snapshot.nativeIndexingLimit;
    ut->chunkOffset = snapshot.chunkOffset;
    ut->chunkLength = snapshot.chunkLength;
    ut->providerProperties = snapshot.providerProperties;
    ut->chunkContents = buffer->chars.empty() ? nullptr : buffer->chars.data();
    return true;
}

struct RestoreRequirement {
    bool checkOffset = false;
    std::int32_t offset = 0;
    bool checkNativeIndex = false;
    std::int64_t nativeIndex = 0;
};

bool ChunkSatisfiesRequirement(std::int64_t nativeStart, std::int64_t nativeLimit, std::int32_t chunkLength,
                               std::int32_t utf16Base, const RestoreRequirement& req) noexcept {
    if (req.checkOffset) {
        const std::int64_t localOffset = static_cast<std::int64_t>(req.offset) - utf16Base;
        if (localOffset < 0 || localOffset > chunkLength) {
            return false;
        }
    }
    if (req.checkNativeIndex && (req.nativeIndex < nativeStart || req.nativeIndex > nativeLimit)) {
        return false;
    }
    return true;
}

bool ChunkOverlapMatchesHost(const UText& restored, const HostChunkBuffer& buffer, std::int32_t utf16Base,
                             std::int32_t hostChunkLength) {
    if (hostChunkLength < 0 || restored.chunkLength < 0
        || static_cast<std::size_t>(hostChunkLength) != buffer.chars.size()) {
        return false;
    }
    const std::int64_t restoredStart = utf16Base < 0 ? -static_cast<std::int64_t>(utf16Base) : 0;
    const std::int64_t hostStart = utf16Base > 0 ? static_cast<std::int64_t>(utf16Base) : 0;
    if (restoredStart > restored.chunkLength || hostStart > hostChunkLength) {
        return false;
    }
    const std::int64_t remainingRestored = static_cast<std::int64_t>(restored.chunkLength) - restoredStart;
    const std::int64_t remainingHost = static_cast<std::int64_t>(hostChunkLength) - hostStart;
    const std::int64_t commonLen = std::min(remainingRestored, remainingHost);
    if (commonLen <= 0) {
        return true;
    }
    if (!restored.chunkContents) {
        return false;
    }
    std::size_t remaining = static_cast<std::size_t>(commonLen);
    if (remaining > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)
        || static_cast<std::size_t>(restoredStart) > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)) {
        return false;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(restored.chunkContents);
    std::size_t byteOffset = static_cast<std::size_t>(restoredStart) * sizeof(char16_t);
    std::size_t comparedUnits = static_cast<std::size_t>(hostStart);
    char16_t chunk[2048];
    while (remaining > 0) {
        if (byteOffset > std::numeric_limits<std::uintptr_t>::max() - base) {
            return false;
        }
        const std::size_t units = std::min<std::size_t>(remaining, sizeof(chunk) / sizeof(char16_t));
        const std::size_t bytes = units * sizeof(char16_t);
        if (!CopyIn(chunk, reinterpret_cast<const void*>(base + byteOffset), bytes)) {
            return false;
        }
        if (std::memcmp(chunk, buffer.chars.data() + comparedUnits, bytes) != 0) {
            return false;
        }
        byteOffset += bytes;
        comparedUnits += units;
        remaining -= units;
    }
    return true;
}

bool RestoreSharedChunk(const UText* ut, SharedGuestUText* shared, const char* caller, const RestoreRequirement& req,
                        std::int32_t& outUtf16Base) {
    const auto* buffer = static_cast<const HostChunkBuffer*>(ut->q);
    if (!buffer || buffer->chunkToken == 0) {
        RecordBridgeFault(caller);
        return false;
    }
    if (shared->activeChunkToken == buffer->chunkToken
        && ChunkSatisfiesRequirement(shared->activeChunkNativeStart, shared->activeChunkNativeLimit,
                                     shared->activeChunkLength, shared->activeChunkUtf16Base, req)) {
        outUtf16Base = shared->activeChunkUtf16Base;
        return true;
    }
    if (!IsExecutable(shared->funcs.access)) {
        RecordBridgeFault(caller);
        return false;
    }
    const std::int64_t accessIndex = buffer->hasAccessOrigin ? buffer->lastAccessIndex : ut->chunkNativeStart;
    const std::int8_t accessForward = (!buffer->hasAccessOrigin || buffer->lastAccessForward) ? 1 : 0;
    shared->activeChunkToken = 0;
    std::int8_t ok = 0;
    {
        const GuestCallbackScope callbackScope;
        ok = shared->funcs.access(shared->guestText, accessIndex, accessForward);
    }
    UText restored{};
    if (!CopyIn(&restored, shared->guestText, sizeof(restored))) {
        RecordBridgeFault(caller);
        return false;
    }
    const bool okMismatch = buffer->hasAccessOrigin ? ((ok != 0) != buffer->lastAccessOk)
                                                    : (ut->chunkLength > 0 && ok == 0);
    if (okMismatch || !IsChunkMetadataValid(restored, true, accessIndex, accessForward != 0, ok != 0)) {
        RecordBridgeFault(caller);
        return false;
    }
    std::int64_t initialBase = 0;
    if (ok != 0) {
        const std::int32_t expectedOffset = buffer->hasAccessOrigin ? buffer->lastAccessChunkOffset : 0;
        initialBase = static_cast<std::int64_t>(expectedOffset) - restored.chunkOffset;
        if (initialBase < std::numeric_limits<std::int32_t>::min()
            || initialBase > std::numeric_limits<std::int32_t>::max()) {
            RecordBridgeFault(caller);
            return false;
        }
        if ((restored.chunkNativeStart == ut->chunkNativeStart && initialBase != 0)
            || (restored.chunkNativeStart > ut->chunkNativeStart && initialBase <= 0)
            || (restored.chunkNativeStart < ut->chunkNativeStart && initialBase >= 0)) {
            RecordBridgeFault(caller);
            return false;
        }
    } else if (restored.chunkNativeStart != ut->chunkNativeStart) {
        RecordBridgeFault(caller);
        return false;
    }
    std::int32_t utf16Base = static_cast<std::int32_t>(initialBase);
    if (!ChunkOverlapMatchesHost(restored, *buffer, utf16Base, ut->chunkLength)) {
        RecordBridgeFault(caller);
        return false;
    }
    bool steppedForward = false;
    bool steppedBackward = false;
    while (!ChunkSatisfiesRequirement(restored.chunkNativeStart, restored.chunkNativeLimit, restored.chunkLength,
                                      utf16Base, req)) {
        const bool needBackward = (req.checkOffset && req.offset < utf16Base)
                                  || (req.checkNativeIndex && req.nativeIndex < restored.chunkNativeStart);
        if (needBackward) {
            if (steppedForward || utf16Base <= 0 || restored.chunkNativeStart <= ut->chunkNativeStart) {
                RecordBridgeFault(caller);
                return false;
            }
            steppedBackward = true;
            const std::int64_t prevUtf16 = utf16Base;
            const std::int64_t prevNative = restored.chunkNativeStart;
            std::int8_t stepOk = 0;
            {
                const GuestCallbackScope callbackScope;
                stepOk = shared->funcs.access(shared->guestText, prevNative, 0);
            }
            if (stepOk == 0 || !CopyIn(&restored, shared->guestText, sizeof(restored))
                || !IsChunkMetadataValid(restored, true, prevNative, false, true)
                || restored.chunkNativeLimit < prevNative) {
                RecordBridgeFault(caller);
                return false;
            }
            if ((restored.chunkNativeLimit == prevNative && restored.chunkOffset != restored.chunkLength)
                || (restored.chunkNativeLimit > prevNative && restored.chunkOffset >= restored.chunkLength)) {
                RecordBridgeFault(caller);
                return false;
            }
            const std::int64_t nextBase = prevUtf16 - restored.chunkOffset;
            if (nextBase < std::numeric_limits<std::int32_t>::min()
                || nextBase > std::numeric_limits<std::int32_t>::max()) {
                RecordBridgeFault(caller);
                return false;
            }
            if ((restored.chunkNativeStart == ut->chunkNativeStart && nextBase != 0)
                || (restored.chunkNativeStart > ut->chunkNativeStart && nextBase <= 0)
                || (restored.chunkNativeStart < ut->chunkNativeStart && nextBase >= 0)) {
                RecordBridgeFault(caller);
                return false;
            }
            utf16Base = static_cast<std::int32_t>(nextBase);
            if (!ChunkOverlapMatchesHost(restored, *buffer, utf16Base, ut->chunkLength)) {
                RecordBridgeFault(caller);
                return false;
            }
            continue;
        }
        if (steppedBackward) {
            RecordBridgeFault(caller);
            return false;
        }
        steppedForward = true;
        const std::int64_t nextUtf16 = static_cast<std::int64_t>(utf16Base) + restored.chunkLength;
        if (restored.chunkLength <= 0 || restored.chunkNativeLimit <= restored.chunkNativeStart
            || nextUtf16 <= 0 || nextUtf16 >= ut->chunkLength
            || restored.chunkNativeLimit >= ut->chunkNativeLimit) {
            RecordBridgeFault(caller);
            return false;
        }
        const std::int64_t nextNative = restored.chunkNativeLimit;
        std::int8_t stepOk = 0;
        {
            const GuestCallbackScope callbackScope;
            stepOk = shared->funcs.access(shared->guestText, nextNative, 1);
        }
        if (stepOk == 0 || !CopyIn(&restored, shared->guestText, sizeof(restored))
            || !IsChunkMetadataValid(restored, true, nextNative, true, true)) {
            RecordBridgeFault(caller);
            return false;
        }
        if ((restored.chunkNativeStart == nextNative && restored.chunkOffset != 0)
            || (restored.chunkNativeStart < nextNative && restored.chunkOffset <= 0)) {
            RecordBridgeFault(caller);
            return false;
        }
        const std::int64_t nextBase = nextUtf16 - restored.chunkOffset;
        if (nextBase < std::numeric_limits<std::int32_t>::min()
            || nextBase > std::numeric_limits<std::int32_t>::max()) {
            RecordBridgeFault(caller);
            return false;
        }
        if ((restored.chunkNativeStart == ut->chunkNativeStart && nextBase != 0)
            || (restored.chunkNativeStart > ut->chunkNativeStart && nextBase <= 0)
            || (restored.chunkNativeStart < ut->chunkNativeStart && nextBase >= 0)) {
            RecordBridgeFault(caller);
            return false;
        }
        utf16Base = static_cast<std::int32_t>(nextBase);
        if (!ChunkOverlapMatchesHost(restored, *buffer, utf16Base, ut->chunkLength)) {
            RecordBridgeFault(caller);
            return false;
        }
    }
    shared->activeChunkToken = buffer->chunkToken;
    shared->activeChunkNativeStart = restored.chunkNativeStart;
    shared->activeChunkNativeLimit = restored.chunkNativeLimit;
    shared->activeChunkLength = restored.chunkLength;
    shared->activeChunkNativeIndexingLimit = restored.nativeIndexingLimit;
    shared->activeChunkUtf16Base = utf16Base;
    outUtf16Base = utf16Base;
    return true;
}

extern const UTextFuncs g_bridgeFuncs;

UText* U_CALLCONV BridgeClone(UText* dest, const UText* src, UBool deep, UErrorCode* status) {
    try {
        if (U_FAILURE(*status)) return dest;
        auto* srcShared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(src->p));
        if (!srcShared) {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
            return dest;
        }
        OwnedShared newShared;
        {
            SharedUTextLock lock;
            if (!lock.TryAcquire(*srcShared)) {
                RecordBridgeFault("ubrk_safeClone");
                *status = U_INTERNAL_PROGRAM_ERROR;
                return nullptr;
            }
            if (srcShared->funcs.clone != nullptr || srcShared->usesOwnedCopy) {
                newShared = CreateSharedFromGuest(srcShared->guestText, deep != 0, status, "ubrk_safeClone", true);
                if (U_FAILURE(*status) || !newShared) return HasActiveBridgeFault() ? nullptr : dest;
            } else {
                srcShared->refCount.fetch_add(1, std::memory_order_relaxed);
                newShared.reset(srcShared);
            }
        }
        auto newBuffer = std::make_unique<HostChunkBuffer>();
        if (src->q) {
            *newBuffer = *static_cast<const HostChunkBuffer*>(src->q);
            if (newShared.get() != srcShared) {
                newBuffer->chunkToken = ++newShared->nextChunkToken;
                newShared->activeChunkToken = newBuffer->chunkToken;
                newShared->activeChunkNativeStart = src->chunkNativeStart;
                newShared->activeChunkNativeLimit = src->chunkNativeLimit;
                newShared->activeChunkLength = src->chunkLength;
                newShared->activeChunkNativeIndexingLimit = src->nativeIndexingLimit;
                newShared->activeChunkUtf16Base = 0;
            }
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
    } catch (...) {
        RecordBridgeException();
        if (status) *status = U_INTERNAL_PROGRAM_ERROR;
        return nullptr;
    }
}

int64_t U_CALLCONV BridgeNativeLength(UText* ut) {
    try {
        auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
        if (!shared || !shared->funcs.nativeLength) return 0;
        if (!IsExecutable(shared->funcs.nativeLength)) {
            InvalidateBridge(ut);
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        SharedUTextLock lock;
        if (!lock.TryAcquire(*shared)) {
            InvalidateBridge(ut);
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        std::int64_t length = 0;
        {
            const GuestCallbackScope callbackScope;
            length = shared->funcs.nativeLength(shared->guestText);
        }
        if (length < 0) {
            InvalidateBridge(ut);
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        return length;
    } catch (...) {
        InvalidateBridge(ut);
        RecordBridgeException();
        return 0;
    }
}

UBool U_CALLCONV BridgeAccess(UText* ut, int64_t nativeIndex, UBool forward) {
    try {
        auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
        if (!shared || !shared->funcs.access) return false;
        if (!IsExecutable(shared->funcs.access)) {
            InvalidateBridge(ut);
            RecordBridgeFault("ubrk_setUText");
            return false;
        }
        SharedUTextLock lock;
        if (!lock.TryAcquire(*shared)) {
            InvalidateBridge(ut);
            RecordBridgeFault("ubrk_setUText");
            return false;
        }
        shared->activeChunkToken = 0;
        std::int8_t ok = 0;
        {
            const GuestCallbackScope callbackScope;
            ok = shared->funcs.access(shared->guestText, nativeIndex, forward ? 1 : 0);
        }
        if (!SyncChunkFromGuest(ut, shared, "ubrk_setUText", true, true, nativeIndex, forward != 0, ok != 0)) {
            return false;
        }
        return ok != 0;
    } catch (...) {
        InvalidateBridge(ut);
        RecordBridgeException();
        return false;
    }
}

int32_t U_CALLCONV BridgeMapNativeIndexToUTF16(const UText* ut, int64_t nativeIndex) {
    try {
        auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
        if (!shared || !shared->funcs.mapNativeIndexToUTF16) {
            const std::int64_t delta = nativeIndex - ut->chunkNativeStart;
            if (delta < 0 || delta > ut->chunkLength) {
                RecordBridgeFault("ubrk_setUText");
                return 0;
            }
            return static_cast<std::int32_t>(delta);
        }
        if (!IsExecutable(shared->funcs.mapNativeIndexToUTF16)) {
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        SharedUTextLock lock;
        if (!lock.TryAcquire(*shared)) {
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        if (nativeIndex < ut->chunkNativeStart || nativeIndex > ut->chunkNativeLimit) {
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        if (ut->chunkLength == 0) {
            return 0;
        }
        const RestoreRequirement req{false, 0, true, nativeIndex};
        std::int32_t utf16Base = 0;
        if (!RestoreSharedChunk(ut, shared, "ubrk_setUText", req, utf16Base)) {
            return 0;
        }
        std::int32_t offset = 0;
        const std::int64_t nativeDelta = nativeIndex - shared->activeChunkNativeStart;
        if (nativeDelta >= 0 && nativeDelta <= static_cast<std::int64_t>(shared->activeChunkNativeIndexingLimit)) {
            offset = static_cast<std::int32_t>(nativeDelta);
        } else {
            const GuestCallbackScope callbackScope;
            offset = shared->funcs.mapNativeIndexToUTF16(shared->guestText, nativeIndex);
        }
        if (offset < 0 || offset > shared->activeChunkLength) {
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        const std::int64_t hostOffset = static_cast<std::int64_t>(utf16Base) + offset;
        if (hostOffset < 0 || hostOffset > ut->chunkLength) {
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        return static_cast<std::int32_t>(hostOffset);
    } catch (...) {
        RecordBridgeException();
        return 0;
    }
}

int32_t U_CALLCONV BridgeExtract(UText* ut, int64_t nativeStart, int64_t nativeLimit, char16_t* dest,
                                 int32_t destCapacity, UErrorCode* status) {
    try {
        if (U_FAILURE(*status)) return 0;
        if (destCapacity < 0 || (dest == nullptr && destCapacity > 0)) {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
            return 0;
        }
        const std::int64_t length = BridgeNativeLength(ut);
        if (HasActiveBridgeFault()) {
            *status = U_INTERNAL_PROGRAM_ERROR;
            return 0;
        }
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
                const UBool accessed = BridgeAccess(ut, pos, true);
                if (HasActiveBridgeFault()) {
                    *status = U_INTERNAL_PROGRAM_ERROR;
                    return 0;
                }
                if (!accessed) break;
            }
            if (ut->chunkLength <= 0 || ut->chunkContents == nullptr) break;
            std::int32_t startOff = 0;
            if (pos > ut->chunkNativeStart) {
                if (pos - ut->chunkNativeStart <= ut->nativeIndexingLimit) {
                    startOff = static_cast<std::int32_t>(pos - ut->chunkNativeStart);
                } else {
                    startOff = BridgeMapNativeIndexToUTF16(ut, pos);
                    if (HasActiveBridgeFault()) {
                        *status = U_INTERNAL_PROGRAM_ERROR;
                        return 0;
                    }
                }
            }
            std::int32_t endOff = ut->chunkLength;
            if (nativeLimit < ut->chunkNativeLimit) {
                if (nativeLimit - ut->chunkNativeStart <= ut->nativeIndexingLimit) {
                    endOff = static_cast<std::int32_t>(nativeLimit - ut->chunkNativeStart);
                } else {
                    endOff = BridgeMapNativeIndexToUTF16(ut, nativeLimit);
                    if (HasActiveBridgeFault()) {
                        *status = U_INTERNAL_PROGRAM_ERROR;
                        return 0;
                    }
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
    } catch (...) {
        InvalidateBridge(ut);
        RecordBridgeException();
        if (status) *status = U_INTERNAL_PROGRAM_ERROR;
        return 0;
    }
}

int64_t U_CALLCONV BridgeMapOffsetToNative(const UText* ut) {
    try {
        auto* shared = const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p));
        if (!shared || !shared->funcs.mapOffsetToNative) {
            return ut->chunkNativeStart + ut->chunkOffset;
        }
        if (!IsExecutable(shared->funcs.mapOffsetToNative)) {
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        SharedUTextLock lock;
        if (!lock.TryAcquire(*shared)) {
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        if (ut->chunkLength == 0 && ut->chunkOffset == 0 && ut->chunkNativeStart == ut->chunkNativeLimit) {
            return ut->chunkNativeStart;
        }
        const RestoreRequirement req{true, ut->chunkOffset, false, 0};
        std::int32_t utf16Base = 0;
        if (!RestoreSharedChunk(ut, shared, "ubrk_setUText", req, utf16Base)) {
            return 0;
        }
        const std::int32_t offset = static_cast<std::int32_t>(static_cast<std::int64_t>(ut->chunkOffset) - utf16Base);
        std::int64_t nativeIndex = 0;
        if (offset <= shared->activeChunkNativeIndexingLimit) {
            if (offset > shared->activeChunkNativeLimit - shared->activeChunkNativeStart) {
                RecordBridgeFault("ubrk_setUText");
                return 0;
            }
            nativeIndex = shared->activeChunkNativeStart + offset;
        } else {
            if (!CopyOut(static_cast<std::uint8_t*>(shared->guestText) + offsetof(UText, chunkOffset), &offset,
                         sizeof(offset))) {
                RecordBridgeFault("ubrk_setUText");
                return 0;
            }
            const GuestCallbackScope callbackScope;
            nativeIndex = shared->funcs.mapOffsetToNative(shared->guestText);
        }
        if (nativeIndex < ut->chunkNativeStart || nativeIndex > ut->chunkNativeLimit) {
            RecordBridgeFault("ubrk_setUText");
            return 0;
        }
        return nativeIndex;
    } catch (...) {
        RecordBridgeException();
        return 0;
    }
}

void U_CALLCONV BridgeClose(UText* ut) {
    try {
        if (!ut) return;
        delete const_cast<HostChunkBuffer*>(static_cast<const HostChunkBuffer*>(ut->q));
        ut->q = nullptr;
        ReleaseShared(const_cast<SharedGuestUText*>(static_cast<const SharedGuestUText*>(ut->p)));
        ut->p = nullptr;
    } catch (...) {
    }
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
    OwnedShared shared = CreateSharedFromGuest(guestUText, false, status, caller, false);
    if (U_FAILURE(*status) || !shared) return nullptr;
    auto buffer = std::make_unique<HostChunkBuffer>();
    OwnedUText hostText(utext_setup(nullptr, 0, status));
    if (U_FAILURE(*status) || !hostText) return nullptr;
    SharedGuestUText* sharedRaw = shared.get();
    hostText->pFuncs = &g_bridgeFuncs;
    hostText->p = shared.release();
    hostText->q = buffer.release();
    SyncChunkFromGuest(hostText.get(), sharedRaw, caller, false);
    return hostText;
}

}

FaultScope::FaultScope() noexcept : previous_(g_activeFaultScope) {
    g_activeFaultScope = this;
}

FaultScope::~FaultScope() noexcept {
    g_activeFaultScope = previous_;
}

void FaultScope::RecordCaller(const char* caller) noexcept {
    if (!hasFault_) {
        hasFault_ = true;
        caller_ = caller;
    }
}

void FaultScope::RecordException(std::exception_ptr exception) noexcept {
    if (!hasFault_) {
        hasFault_ = true;
        exception_ = std::move(exception);
    }
}

bool FaultScope::HasFault() const noexcept {
    return hasFault_;
}

void FaultScope::ThrowIfPending() {
    if (!hasFault_) return;
    hasFault_ = false;
    if (exception_) {
        std::exception_ptr ex = std::move(exception_);
        caller_ = nullptr;
        std::rethrow_exception(ex);
    }
    const char* caller = caller_;
    caller_ = nullptr;
    GuestFault_nid_no_patch(caller ? caller : "ubrk_setUText");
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
    BridgeFaultScope faultScope;
    UBreakIterator* cloned = ubrk_safeClone(static_cast<const UBreakIterator*>(bi), nullptr, bufferSize, &local);
    if (faultScope.HasFault()) {
        if (cloned) ubrk_close(cloned);
        faultScope.ThrowIfPending();
    }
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

bool UsesTextBuffer(const void* bi, const char16_t* text) {
    if (!bi || !text) return false;
    UText ut = UTEXT_INITIALIZER;
    UErrorCode status = U_ZERO_ERROR;
    UText* result = static_cast<const icu::BreakIterator*>(bi)->getUText(&ut, status);
    const bool matches = U_SUCCESS(status) && result != nullptr && result->context == text;
    if (result) utext_close(result);
    return matches;
}

void PreparedUTextDeleter::operator()(void* ut) const noexcept {
    if (ut) utext_close(static_cast<UText*>(ut));
}

bool IsInGuestCallback() noexcept {
    return GuestCallbackDepth() > 0;
}

PreparedUText PrepareUText(void* guestUText, std::int32_t* status, const char* caller) {
    auto local = static_cast<UErrorCode>(*status);
    OwnedUText bridged = BuildBridgeUText(guestUText, &local, caller);
    *status = static_cast<std::int32_t>(local);
    return PreparedUText(bridged.release());
}

void SetPreparedUText(void* bi, void* preparedUText, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    BridgeFaultScope faultScope;
    ubrk_setUText(static_cast<UBreakIterator*>(bi), static_cast<UText*>(preparedUText), &local);
    faultScope.ThrowIfPending();
    *status = static_cast<std::int32_t>(local);
}

void RefreshPreparedUText(void* bi, void* preparedUText, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    BridgeFaultScope faultScope;
    ubrk_refreshUText(static_cast<UBreakIterator*>(bi), static_cast<UText*>(preparedUText), &local);
    faultScope.ThrowIfPending();
    *status = static_cast<std::int32_t>(local);
}

std::int32_t Current(const void* bi) {
    BridgeFaultScope faultScope;
    const std::int32_t result = ubrk_current(static_cast<const UBreakIterator*>(bi));
    faultScope.ThrowIfPending();
    return result;
}

std::int32_t Next(void* bi) {
    BridgeFaultScope faultScope;
    const std::int32_t result = ubrk_next(static_cast<UBreakIterator*>(bi));
    faultScope.ThrowIfPending();
    return result;
}

std::int32_t Previous(void* bi) {
    BridgeFaultScope faultScope;
    const std::int32_t result = ubrk_previous(static_cast<UBreakIterator*>(bi));
    faultScope.ThrowIfPending();
    return result;
}

std::int32_t First(void* bi) {
    BridgeFaultScope faultScope;
    const std::int32_t result = ubrk_first(static_cast<UBreakIterator*>(bi));
    faultScope.ThrowIfPending();
    return result;
}

std::int32_t Last(void* bi) {
    BridgeFaultScope faultScope;
    const std::int32_t result = ubrk_last(static_cast<UBreakIterator*>(bi));
    faultScope.ThrowIfPending();
    return result;
}

std::int32_t Preceding(void* bi, std::int32_t offset) {
    BridgeFaultScope faultScope;
    const std::int32_t result = ubrk_preceding(static_cast<UBreakIterator*>(bi), offset);
    faultScope.ThrowIfPending();
    return result;
}

std::int32_t Following(void* bi, std::int32_t offset) {
    BridgeFaultScope faultScope;
    const std::int32_t result = ubrk_following(static_cast<UBreakIterator*>(bi), offset);
    faultScope.ThrowIfPending();
    return result;
}

std::int8_t IsBoundary(void* bi, std::int32_t offset) {
    BridgeFaultScope faultScope;
    const std::int8_t result = ubrk_isBoundary(static_cast<UBreakIterator*>(bi), offset);
    faultScope.ThrowIfPending();
    return result;
}

std::int32_t GetRuleStatus(void* bi) {
    BridgeFaultScope faultScope;
    const std::int32_t result = ubrk_getRuleStatus(static_cast<UBreakIterator*>(bi));
    faultScope.ThrowIfPending();
    return result;
}

std::int32_t GetRuleStatusVec(void* bi, std::int32_t* fillInVec, std::int32_t capacity, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    BridgeFaultScope faultScope;
    const std::int32_t count = ubrk_getRuleStatusVec(static_cast<UBreakIterator*>(bi), fillInVec, capacity, &local);
    faultScope.ThrowIfPending();
    *status = static_cast<std::int32_t>(local);
    return count;
}

const char* GetLocaleByType(const void* bi, std::int32_t type, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    BridgeFaultScope faultScope;
    const char* locale = ubrk_getLocaleByType(static_cast<const UBreakIterator*>(bi),
                                              static_cast<ULocDataLocaleType>(type), &local);
    faultScope.ThrowIfPending();
    *status = static_cast<std::int32_t>(local);
    return locale;
}

std::int32_t GetBinaryRules(void* bi, std::uint8_t* binaryRules, std::int32_t rulesCapacity, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    BridgeFaultScope faultScope;
    const std::int32_t length = ubrk_getBinaryRules(static_cast<UBreakIterator*>(bi), binaryRules, rulesCapacity, &local);
    faultScope.ThrowIfPending();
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
