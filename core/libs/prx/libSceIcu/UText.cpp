#include "prx/libSceIcu/UTextBackend.hpp"
#include "prx/libSceIcu/Configuration.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libSceIcu/include/InventoryExports.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libc/include/General.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr std::uint32_t UtextMagic = 0x345ad82c;
constexpr std::int32_t UtextHeapAllocated = 1;
constexpr std::int32_t UtextExtraHeapAllocated = 2;
constexpr std::int32_t UtextOpen = 4;

constexpr std::int32_t ProviderLengthIsExpensive = 1 << 1;
constexpr std::int32_t ProviderWritable = 1 << 3;
constexpr std::int32_t ProviderHasMetaData = 1 << 4;

constexpr std::int32_t Sentinel = -1;
constexpr std::int32_t MemoryAllocationError = 7;
constexpr std::int32_t NoWritePermission = 30;

constexpr std::size_t PageBytes = 4096;

constexpr std::size_t GuestUnicodeStringSize = 64;
constexpr std::size_t GuestUnicodeStringFlagsOffset = 8;
constexpr std::size_t GuestUnicodeStringStackOffset = 10;
constexpr std::size_t GuestUnicodeStringLongLengthOffset = 12;
constexpr std::size_t GuestUnicodeStringArrayOffset = 24;
constexpr std::int32_t GuestUnicodeStringStackCapacity = 27;
constexpr std::int16_t GuestUnicodeStringIsBogus = 1;
constexpr std::int16_t GuestUnicodeStringUsingStackBuffer = 2;
constexpr int GuestUnicodeStringLengthShift = 5;

using CloneFn = UText* (APS5_VABI*)(UText*, const UText*, std::int8_t, std::int32_t*);
using NativeLengthFn = std::int64_t (APS5_VABI*)(UText*);
using AccessFn = std::int8_t (APS5_VABI*)(UText*, std::int64_t, std::int8_t);
using ExtractFn = std::int32_t (APS5_VABI*)(UText*, std::int64_t, std::int64_t, char16_t*, std::int32_t, std::int32_t*);
using ReplaceFn = std::int32_t (APS5_VABI*)(UText*, std::int64_t, std::int64_t, const char16_t*, std::int32_t, std::int32_t*);
using CopyFn = void (APS5_VABI*)(UText*, std::int64_t, std::int64_t, std::int64_t, std::int8_t, std::int32_t*);
using MapOffsetToNativeFn = std::int64_t (APS5_VABI*)(const UText*);
using MapNativeIndexToUTF16Fn = std::int32_t (APS5_VABI*)(const UText*, std::int64_t);
using CloseFn = void (APS5_VABI*)(UText*);

struct GuestUTextFuncs {
    std::int32_t tableSize;
    std::int32_t reserved1;
    std::int32_t reserved2;
    std::int32_t reserved3;
    CloneFn clone;
    NativeLengthFn nativeLength;
    AccessFn access;
    ExtractFn extract;
    ReplaceFn replace;
    CopyFn copy;
    MapOffsetToNativeFn mapOffsetToNative;
    MapNativeIndexToUTF16Fn mapNativeIndexToUTF16;
    CloseFn close;
    CloseFn spare1;
    CloseFn spare2;
    CloseFn spare3;
};

struct GuestUText {
    std::uint32_t magic;
    std::int32_t flags;
    std::int32_t providerProperties;
    std::int32_t sizeOfStruct;
    std::int64_t chunkNativeLimit;
    std::int32_t extraSize;
    std::int32_t nativeIndexingLimit;
    std::int64_t chunkNativeStart;
    std::int32_t chunkOffset;
    std::int32_t chunkLength;
    const char16_t* chunkContents;
    const GuestUTextFuncs* pFuncs;
    void* pExtra;
    const void* context;
    const void* p;
    const void* q;
    const void* r;
    void* privP;
    std::int64_t a;
    std::int32_t b;
    std::int32_t c;
    std::int64_t privA;
    std::int32_t privB;
    std::int32_t privC;
};

static_assert(sizeof(GuestUTextFuncs) == 112);
static_assert(offsetof(GuestUTextFuncs, clone) == 16);
static_assert(offsetof(GuestUTextFuncs, close) == 80);
static_assert(sizeof(GuestUText) == 144);
static_assert(offsetof(GuestUText, magic) == 0);
static_assert(offsetof(GuestUText, flags) == 4);
static_assert(offsetof(GuestUText, providerProperties) == 8);
static_assert(offsetof(GuestUText, extraSize) == 24);
static_assert(offsetof(GuestUText, pFuncs) == 56);
static_assert(offsetof(GuestUText, pExtra) == 64);
static_assert(offsetof(GuestUText, context) == 72);
static_assert(offsetof(GuestUText, privP) == 104);

struct ErrnoGuard {
    int saved;
    ErrnoGuard() : saved(errno) {}
    ~ErrnoGuard() { errno = saved; }
};

template <typename T>
T ReadValue(const void* source, const char* caller) {
    if (!source) GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    T value{};
    if (!GuestCopyIn_nid_no_patch(&value, source, sizeof(T))) GuestFault_nid_no_patch(caller);
    return value;
}

template <typename T>
void WriteValue(void* destination, const T& value, const char* caller) {
    if (!destination) GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(destination, &value, sizeof(T))) GuestFault_nid_no_patch(caller);
}

template <typename T>
T ReadField(const UText* text, std::size_t offset, const char* caller) {
    return ReadValue<T>(reinterpret_cast<const std::uint8_t*>(text) + offset, caller);
}

template <typename T>
void WriteField(UText* text, std::size_t offset, const T& value, const char* caller) {
    WriteValue<T>(reinterpret_cast<std::uint8_t*>(text) + offset, value, caller);
}

void ZeroGuestBytes(void* destination, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    if (!destination) GuestFault_nid_no_patch(caller);
    std::array<std::uint8_t, 256> zeros{};
    std::size_t offset = 0;
    while (offset < bytes) {
        const std::size_t chunk = std::min(zeros.size(), bytes - offset);
        ErrnoGuard guard;
        if (!GuestCopyOut_nid_no_patch(static_cast<std::uint8_t*>(destination) + offset, zeros.data(), chunk)) {
            GuestFault_nid_no_patch(caller);
        }
        offset += chunk;
    }
}

void RequireGuestReadable(const void* source, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    if (!source) GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    if (!GuestReadable_nid_no_patch(source, bytes)) GuestFault_nid_no_patch(caller);
}

void ValidateTerminatedUTF8(const char* source, const char* caller) {
    if (!source) GuestFault_nid_no_patch(caller);
    auto address = reinterpret_cast<std::uintptr_t>(source);
    std::array<char, PageBytes> chunk{};
    for (;;) {
        const std::size_t count = PageBytes - (address % PageBytes);
        {
            ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(chunk.data(), reinterpret_cast<const void*>(address), count)) {
                GuestFault_nid_no_patch(caller);
            }
        }
        if (std::memchr(chunk.data(), 0, count) != nullptr) return;
        address += count;
    }
}

void ValidateTerminatedUChars(const char16_t* source, const char* caller) {
    if (!source) GuestFault_nid_no_patch(caller);
    auto address = reinterpret_cast<std::uintptr_t>(source);
    std::array<char16_t, PageBytes / sizeof(char16_t)> chunk{};
    for (;;) {
        const std::size_t count = std::max<std::size_t>(1, (PageBytes - (address % PageBytes)) / sizeof(char16_t));
        {
            ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(chunk.data(), reinterpret_cast<const void*>(address), count * sizeof(char16_t))) {
                GuestFault_nid_no_patch(caller);
            }
        }
        if (std::find(chunk.data(), chunk.data() + count, char16_t{0}) != chunk.data() + count) return;
        address += count * sizeof(char16_t);
    }
}

std::u16string ReadGuestU16(const char16_t* source, std::int32_t length, const char* caller) {
    std::u16string out;
    if (length == 0) return out;
    if (!source) GuestFault_nid_no_patch(caller);
    if (length > 0) {
        out.resize(static_cast<std::size_t>(length));
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(out.data(), source, static_cast<std::size_t>(length) * sizeof(char16_t))) {
            GuestFault_nid_no_patch(caller);
        }
        return out;
    }
    auto address = reinterpret_cast<std::uintptr_t>(source);
    std::array<char16_t, PageBytes / sizeof(char16_t)> chunk{};
    for (;;) {
        const std::size_t count = std::max<std::size_t>(1, (PageBytes - (address % PageBytes)) / sizeof(char16_t));
        {
            ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(chunk.data(), reinterpret_cast<const void*>(address), count * sizeof(char16_t))) {
                GuestFault_nid_no_patch(caller);
            }
        }
        const char16_t* end = std::find(chunk.data(), chunk.data() + count, char16_t{0});
        out.append(chunk.data(), static_cast<std::size_t>(end - chunk.data()));
        if (end != chunk.data() + count) return out;
        address += count * sizeof(char16_t);
    }
}

std::int32_t ReadStatus(const std::int32_t* status, const char* caller) {
    Icu::RequireStatus(status);
    return ReadValue<std::int32_t>(status, caller);
}

void WriteStatus(std::int32_t* status, std::int32_t incoming, std::int32_t outgoing, const char* caller) {
    if (outgoing == incoming) return;
    WriteValue<std::int32_t>(status, outgoing, caller);
}

GuestUText LoadUText(const UText* ut, const char* caller) {
    return ReadValue<GuestUText>(ut, caller);
}

void StoreUText(UText* ut, const GuestUText& value, const char* caller) {
    WriteValue<GuestUText>(ut, value, caller);
}

GuestUTextFuncs LoadFuncs(const GuestUText& ut, const char* caller) {
    return ReadValue<GuestUTextFuncs>(ut.pFuncs, caller);
}

char16_t ReadChunkUnit(const GuestUText& ut, std::int32_t offset, const char* caller) {
    return ReadValue<char16_t>(ut.chunkContents + offset, caller);
}

bool IsLead(std::int32_t c) {
    return (static_cast<std::uint32_t>(c) & 0xfffffc00u) == 0xd800u;
}

bool IsTrail(std::int32_t c) {
    return (static_cast<std::uint32_t>(c) & 0xfffffc00u) == 0xdc00u;
}

bool IsSurrogate(std::int32_t c) {
    return (static_cast<std::uint32_t>(c) & 0xfffff800u) == 0xd800u;
}

std::int32_t GetSupplementary(std::int32_t lead, std::int32_t trail) {
    return (lead << 10) + trail - ((0xd800 << 10) + 0xdc00 - 0x10000);
}

Icu::UTextBackend::ChunkState ToChunkState(const GuestUText& g) {
    Icu::UTextBackend::ChunkState state{};
    state.providerProperties = g.providerProperties;
    state.chunkNativeLimit = g.chunkNativeLimit;
    state.nativeIndexingLimit = g.nativeIndexingLimit;
    state.chunkNativeStart = g.chunkNativeStart;
    state.chunkOffset = g.chunkOffset;
    state.chunkLength = g.chunkLength;
    state.chunkContents = g.chunkContents;
    return state;
}

void ApplyChunkState(GuestUText& g, const Icu::UTextBackend::ChunkState& state) {
    g.providerProperties = state.providerProperties;
    g.chunkNativeLimit = state.chunkNativeLimit;
    g.nativeIndexingLimit = state.nativeIndexingLimit;
    g.chunkNativeStart = state.chunkNativeStart;
    g.chunkOffset = state.chunkOffset;
    g.chunkLength = state.chunkLength;
    g.chunkContents = state.chunkContents;
}

Icu::UTextBackend::Handle* HostHandle(const GuestUText& g, const char* caller) {
    auto* handle = static_cast<Icu::UTextBackend::Handle*>(g.privP);
    if (!handle) GuestFault_nid_no_patch(caller);
    return handle;
}

UText* APS5_VABI HostClone(UText* dest, const UText* src, std::int8_t deep, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    const GuestUText srcGuest = LoadUText(src, __func__);
    auto* srcHandle = HostHandle(srcGuest, __func__);
    std::int32_t local = incoming;
    Icu::UTextBackend::ChunkState destState{};
    auto* destHandle = Icu::UTextBackend::Clone(srcHandle, ToChunkState(srcGuest), deep != 0, &destState, &local);
    if (local > 0 || !destHandle) {
        WriteStatus(status, incoming, local, __func__);
        return nullptr;
    }
    UText* result = utext_setup(dest, 0, status);
    const std::int32_t setupStatus = ReadStatus(status, __func__);
    if (setupStatus > 0 || !result) {
        Icu::UTextBackend::Close(destHandle);
        return result;
    }
    GuestUText destGuest = LoadUText(result, __func__);
    destGuest.pFuncs = srcGuest.pFuncs;
    destGuest.context = (deep != 0) ? Icu::UTextBackend::Context(destHandle) : srcGuest.context;
    destGuest.privP = destHandle;
    ApplyChunkState(destGuest, destState);
    StoreUText(result, destGuest, __func__);
    WriteStatus(status, incoming, local, __func__);
    return result;
}

std::int64_t APS5_VABI HostNativeLength(UText* ut) {
    GuestUText g = LoadUText(ut, __func__);
    auto* handle = HostHandle(g, __func__);
    auto state = ToChunkState(g);
    const std::int64_t length = Icu::UTextBackend::NativeLength(handle, &state);
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    return length;
}

std::int8_t APS5_VABI HostAccess(UText* ut, std::int64_t nativeIndex, std::int8_t forward) {
    GuestUText g = LoadUText(ut, __func__);
    auto* handle = HostHandle(g, __func__);
    auto state = ToChunkState(g);
    const bool ok = Icu::UTextBackend::Access(handle, nativeIndex, forward != 0, &state);
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    return ok ? 1 : 0;
}

std::int32_t APS5_VABI HostExtract(UText* ut, std::int64_t start, std::int64_t limit, char16_t* dest,
                                   std::int32_t destCapacity, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    if (destCapacity < 0 || (dest == nullptr && destCapacity > 0)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    GuestUText g = LoadUText(ut, __func__);
    auto* handle = HostHandle(g, __func__);
    auto state = ToChunkState(g);
    std::vector<char16_t> buffer(destCapacity > 0 ? static_cast<std::size_t>(destCapacity) : 0u);
    std::int32_t local = incoming;
    const std::int32_t length = Icu::UTextBackend::Extract(
        handle, start, limit, destCapacity > 0 ? buffer.data() : nullptr, destCapacity, &state, &local);
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    if (destCapacity > 0 && (local <= 0 || local == Icu::BufferOverflow)) {
        const std::size_t written = (length < destCapacity)
            ? static_cast<std::size_t>(length) + 1u
            : static_cast<std::size_t>(destCapacity);
        if (written > 0) {
            ErrnoGuard guard;
            if (!GuestCopyOut_nid_no_patch(dest, buffer.data(), written * sizeof(char16_t))) {
                GuestFault_nid_no_patch(__func__);
            }
        }
    }
    WriteStatus(status, incoming, local, __func__);
    return length;
}

std::int32_t APS5_VABI HostReplace(UText* ut, std::int64_t start, std::int64_t limit, const char16_t* replacementText,
                                   std::int32_t replacementLength, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    if (replacementText == nullptr && replacementLength != 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    if (replacementLength < -1) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    const std::u16string hostReplacement = ReadGuestU16(replacementText, replacementLength, __func__);
    GuestUText g = LoadUText(ut, __func__);
    auto* handle = HostHandle(g, __func__);
    auto state = ToChunkState(g);
    std::int32_t local = incoming;
    const std::int32_t delta = Icu::UTextBackend::Replace(
        handle, start, limit, hostReplacement.c_str(), static_cast<std::int32_t>(hostReplacement.size()), &state, &local);
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    WriteStatus(status, incoming, local, __func__);
    return delta;
}

void APS5_VABI HostCopy(UText* ut, std::int64_t start, std::int64_t limit, std::int64_t destIndex,
                        std::int8_t move, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    GuestUText g = LoadUText(ut, __func__);
    auto* handle = HostHandle(g, __func__);
    auto state = ToChunkState(g);
    std::int32_t local = incoming;
    Icu::UTextBackend::Copy(handle, start, limit, destIndex, move != 0, &state, &local);
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    WriteStatus(status, incoming, local, __func__);
}

std::int64_t APS5_VABI HostMapOffsetToNative(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    const auto* handle = HostHandle(g, __func__);
    return Icu::UTextBackend::MapOffsetToNative(handle, ToChunkState(g));
}

std::int32_t APS5_VABI HostMapNativeIndexToUTF16(const UText* ut, std::int64_t nativeIndex) {
    const GuestUText g = LoadUText(ut, __func__);
    const auto* handle = HostHandle(g, __func__);
    return Icu::UTextBackend::MapNativeIndexToUTF16(handle, ToChunkState(g), nativeIndex);
}

void APS5_VABI HostClose(UText* ut) {
    GuestUText g = LoadUText(ut, __func__);
    auto* handle = static_cast<Icu::UTextBackend::Handle*>(g.privP);
    if (handle) {
        Icu::UTextBackend::Close(handle);
        g.privP = nullptr;
        g.context = nullptr;
        StoreUText(ut, g, __func__);
    }
}

const GuestUTextFuncs gUtf8Funcs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0, 0, 0,
    HostClone,
    HostNativeLength,
    HostAccess,
    HostExtract,
    nullptr,
    nullptr,
    HostMapOffsetToNative,
    HostMapNativeIndexToUTF16,
    HostClose,
    nullptr, nullptr, nullptr
};

const GuestUTextFuncs gUCharsFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0, 0, 0,
    HostClone,
    HostNativeLength,
    HostAccess,
    HostExtract,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    HostClose,
    nullptr, nullptr, nullptr
};

const GuestUTextFuncs gConstUniStrFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0, 0, 0,
    HostClone,
    HostNativeLength,
    HostAccess,
    HostExtract,
    HostReplace,
    HostCopy,
    nullptr,
    nullptr,
    HostClose,
    nullptr, nullptr, nullptr
};

const char gEmptyUtf8[] = {0};
const char16_t gEmptyUChars[] = {0};

bool CallAccess(UText* ut, std::int64_t index, bool forward, const char* caller) {
    const GuestUText g = LoadUText(ut, caller);
    const GuestUTextFuncs funcs = LoadFuncs(g, caller);
    if (!funcs.access) GuestFault_nid_no_patch(caller);
    return funcs.access(ut, index, forward ? 1 : 0) != 0;
}

}

extern "C" {

UText* APS5_VABI utext_setup(UText* ut, std::int32_t extraSpace, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return ut;
    if (extraSpace < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return ut;
    }
    if (ut == nullptr) {
        std::size_t spaceRequired = sizeof(GuestUText);
        if (extraSpace > 0) {
            if (extraSpace > INT32_MAX - static_cast<std::int32_t>(sizeof(GuestUText))) {
                WriteStatus(status, incoming, MemoryAllocationError, __func__);
                return nullptr;
            }
            spaceRequired += static_cast<std::size_t>(extraSpace);
        }
        void* raw = uprv_malloc_nid_postfix(spaceRequired);
        if (!raw) {
            WriteStatus(status, incoming, MemoryAllocationError, __func__);
            return nullptr;
        }
        GuestUText init{};
        init.magic = UtextMagic;
        init.flags = UtextHeapAllocated | UtextOpen;
        init.sizeOfStruct = static_cast<std::int32_t>(sizeof(GuestUText));
        if (extraSpace > 0) {
            init.extraSize = extraSpace;
            init.pExtra = static_cast<std::uint8_t*>(raw) + sizeof(GuestUText);
        }
        StoreUText(reinterpret_cast<UText*>(raw), init, __func__);
        if (extraSpace > 0) {
            ZeroGuestBytes(init.pExtra, static_cast<std::size_t>(extraSpace), __func__);
        }
        return reinterpret_cast<UText*>(raw);
    }

    const std::uint32_t magic = ReadField<std::uint32_t>(ut, offsetof(GuestUText, magic), __func__);
    if (magic != UtextMagic) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return ut;
    }

    GuestUText g = LoadUText(ut, __func__);
    if ((g.flags & UtextOpen) != 0 && g.pFuncs != nullptr) {
        const CloseFn closeFn = ReadValue<CloseFn>(
            reinterpret_cast<const std::uint8_t*>(g.pFuncs) + offsetof(GuestUTextFuncs, close), __func__);
        if (closeFn != nullptr) closeFn(ut);
        g = LoadUText(ut, __func__);
    }
    g.flags &= ~UtextOpen;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, flags), g.flags, __func__);

    if (extraSpace > g.extraSize) {
        if ((g.flags & UtextExtraHeapAllocated) != 0) {
            IcuReleaseMemory_nid_no_patch(g.pExtra);
            g.pExtra = nullptr;
            g.extraSize = 0;
            g.flags &= ~UtextExtraHeapAllocated;
        }
        void* extra = uprv_malloc_nid_postfix(static_cast<std::size_t>(extraSpace));
        if (!extra) {
            StoreUText(ut, g, __func__);
            WriteStatus(status, incoming, MemoryAllocationError, __func__);
            return ut;
        }
        g.pExtra = extra;
        g.extraSize = extraSpace;
        g.flags |= UtextExtraHeapAllocated;
    }

    g.flags |= UtextOpen;
    g.context = nullptr;
    g.chunkContents = nullptr;
    g.p = nullptr;
    g.q = nullptr;
    g.r = nullptr;
    g.a = 0;
    g.b = 0;
    g.c = 0;
    g.chunkOffset = 0;
    g.chunkLength = 0;
    g.chunkNativeStart = 0;
    g.chunkNativeLimit = 0;
    g.nativeIndexingLimit = 0;
    g.providerProperties = 0;
    g.privA = 0;
    g.privB = 0;
    g.privC = 0;
    g.privP = nullptr;
    StoreUText(ut, g, __func__);
    if (g.pExtra != nullptr && g.extraSize > 0) {
        ZeroGuestBytes(g.pExtra, static_cast<std::size_t>(g.extraSize), __func__);
    }
    return ut;
}

UText* APS5_VABI utext_close(UText* ut) {
    if (!ut) return nullptr;
    const std::uint32_t magic = ReadField<std::uint32_t>(ut, offsetof(GuestUText, magic), __func__);
    const std::int32_t initialFlags = ReadField<std::int32_t>(ut, offsetof(GuestUText, flags), __func__);
    if (magic != UtextMagic || (initialFlags & UtextOpen) == 0) return ut;
    const auto* functions = ReadField<const GuestUTextFuncs*>(ut, offsetof(GuestUText, pFuncs), __func__);
    if (functions != nullptr) {
        const CloseFn close = ReadValue<CloseFn>(
            reinterpret_cast<const std::uint8_t*>(functions) + offsetof(GuestUTextFuncs, close), __func__);
        if (close != nullptr) close(ut);
    }
    std::int32_t flags = ReadField<std::int32_t>(ut, offsetof(GuestUText, flags), __func__) & ~UtextOpen;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, flags), flags, __func__);
    if ((flags & UtextExtraHeapAllocated) != 0) {
        IcuReleaseMemory_nid_no_patch(ReadField<void*>(ut, offsetof(GuestUText, pExtra), __func__));
        WriteField<void*>(ut, offsetof(GuestUText, pExtra), nullptr, __func__);
        flags = ReadField<std::int32_t>(ut, offsetof(GuestUText, flags), __func__) & ~UtextExtraHeapAllocated;
        WriteField<std::int32_t>(ut, offsetof(GuestUText, flags), flags, __func__);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, extraSize), 0, __func__);
    }
    WriteField<const GuestUTextFuncs*>(ut, offsetof(GuestUText, pFuncs), nullptr, __func__);
    if ((flags & UtextHeapAllocated) != 0) {
        WriteField<std::uint32_t>(ut, offsetof(GuestUText, magic), 0, __func__);
        IcuReleaseMemory_nid_no_patch(ut);
        return nullptr;
    }
    return ut;
}

UText* APS5_VABI utext_openUTF8_nid_postfix(UText* ut, const char* s, std::int64_t length, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (s == nullptr && length == 0) {
        s = gEmptyUtf8;
    }
    if (s == nullptr || length < -1 || length > INT32_MAX) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    if (length > 0) {
        RequireGuestReadable(s, static_cast<std::size_t>(length), __func__);
    } else if (length == -1) {
        ValidateTerminatedUTF8(s, __func__);
    }
    std::int32_t local = incoming;
    Icu::UTextBackend::ChunkState state{};
    auto* handle = Icu::UTextBackend::OpenUTF8(s, length, &state, &local);
    if (local > 0 || !handle) {
        WriteStatus(status, incoming, local, __func__);
        return nullptr;
    }
    ut = utext_setup(ut, 0, status);
    const std::int32_t setupStatus = ReadStatus(status, __func__);
    if (setupStatus > 0 || !ut) {
        Icu::UTextBackend::Close(handle);
        return ut;
    }
    GuestUText g = LoadUText(ut, __func__);
    g.pFuncs = &gUtf8Funcs;
    g.context = s;
    g.privP = handle;
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    WriteStatus(status, incoming, local, __func__);
    return ut;
}

UText* APS5_VABI utext_openUChars(UText* ut, const char16_t* s, std::int64_t length, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (s == nullptr && length == 0) {
        s = gEmptyUChars;
    }
    if (s == nullptr || length < -1 || length > INT32_MAX) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    if (length > 0) {
        RequireGuestReadable(s, static_cast<std::size_t>(length) * sizeof(char16_t), __func__);
    } else if (length == -1) {
        ValidateTerminatedUChars(s, __func__);
    }
    std::int32_t local = incoming;
    Icu::UTextBackend::ChunkState state{};
    auto* handle = Icu::UTextBackend::OpenUChars(s, length, &state, &local);
    if (local > 0 || !handle) {
        WriteStatus(status, incoming, local, __func__);
        return nullptr;
    }
    ut = utext_setup(ut, 0, status);
    const std::int32_t setupStatus = ReadStatus(status, __func__);
    if (setupStatus > 0 || !ut) {
        Icu::UTextBackend::Close(handle);
        return ut;
    }
    GuestUText g = LoadUText(ut, __func__);
    g.pFuncs = &gUCharsFuncs;
    g.context = s;
    g.privP = handle;
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    WriteStatus(status, incoming, local, __func__);
    return ut;
}

UText* APS5_VABI utext_openConstUnicodeString(UText* ut, const void* s, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return ut;
    std::array<std::uint8_t, GuestUnicodeStringSize> raw{};
    if (!s) GuestFault_nid_no_patch(__func__);
    {
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(raw.data(), s, raw.size())) GuestFault_nid_no_patch(__func__);
    }
    std::int16_t flags = 0;
    std::memcpy(&flags, raw.data() + GuestUnicodeStringFlagsOffset, sizeof(flags));
    if ((flags & GuestUnicodeStringIsBogus) != 0) {
        if (ut != nullptr) {
            std::int32_t openStatus = 0;
            ut = utext_openUChars(ut, nullptr, 0, &openStatus);
        }
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return ut;
    }
    std::int32_t length = flags >> GuestUnicodeStringLengthShift;
    if (flags < 0) {
        std::memcpy(&length, raw.data() + GuestUnicodeStringLongLengthOffset, sizeof(length));
    }
    if (length < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return ut;
    }
    const char16_t* buffer = gEmptyUChars;
    if (length > 0) {
        if ((flags & GuestUnicodeStringUsingStackBuffer) != 0) {
            if (length > GuestUnicodeStringStackCapacity) {
                WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
                return ut;
            }
            buffer = reinterpret_cast<const char16_t*>(
                static_cast<const std::uint8_t*>(s) + GuestUnicodeStringStackOffset);
        } else {
            const char16_t* array = nullptr;
            std::memcpy(&array, raw.data() + GuestUnicodeStringArrayOffset, sizeof(array));
            RequireGuestReadable(array, static_cast<std::size_t>(length) * sizeof(char16_t), __func__);
            buffer = array;
        }
    }
    std::int32_t local = incoming;
    Icu::UTextBackend::ChunkState state{};
    auto* handle = Icu::UTextBackend::OpenConstUnicodeString(buffer, length, &state, &local);
    if (local > 0 || !handle) {
        WriteStatus(status, incoming, local, __func__);
        return nullptr;
    }
    ut = utext_setup(ut, 0, status);
    const std::int32_t setupStatus = ReadStatus(status, __func__);
    if (setupStatus > 0 || !ut) {
        Icu::UTextBackend::Close(handle);
        return ut;
    }
    GuestUText g = LoadUText(ut, __func__);
    g.pFuncs = &gConstUniStrFuncs;
    g.context = s;
    g.privP = handle;
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    WriteStatus(status, incoming, local, __func__);
    return ut;
}

UText* APS5_VABI utext_clone_nid_postfix(UText* dest, const UText* src, std::int8_t deep, std::int8_t readOnly,
                                         std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return dest;
    const GuestUText srcGuest = LoadUText(src, __func__);
    const GuestUTextFuncs funcs = LoadFuncs(srcGuest, __func__);
    if (!funcs.clone) GuestFault_nid_no_patch(__func__);
    UText* result = funcs.clone(dest, src, deep, status);
    const std::int32_t afterStatus = ReadStatus(status, __func__);
    if (afterStatus > 0) return result;
    if (result == nullptr) {
        WriteStatus(status, afterStatus, MemoryAllocationError, __func__);
        return nullptr;
    }
    if (readOnly != 0) {
        utext_freeze_nid_postfix(result);
    }
    return result;
}

std::int8_t APS5_VABI utext_equals_nid_postfix(const UText* a, const UText* b) {
    if (!a || !b) return 0;
    const std::uint32_t magicA = ReadField<std::uint32_t>(a, offsetof(GuestUText, magic), __func__);
    const std::uint32_t magicB = ReadField<std::uint32_t>(b, offsetof(GuestUText, magic), __func__);
    if (magicA != UtextMagic || magicB != UtextMagic) return 0;
    const GuestUText ga = LoadUText(a, __func__);
    const GuestUText gb = LoadUText(b, __func__);
    if (ga.pFuncs != gb.pFuncs) return 0;
    if (ga.context != gb.context) return 0;
    if (utext_getNativeIndex_nid_postfix(a) != utext_getNativeIndex_nid_postfix(b)) return 0;
    return 1;
}

std::int64_t APS5_VABI utext_nativeLength_nid_postfix(UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
    if (!funcs.nativeLength) GuestFault_nid_no_patch(__func__);
    return funcs.nativeLength(ut);
}

std::int8_t APS5_VABI utext_isLengthExpensive_nid_postfix(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    return (g.providerProperties & ProviderLengthIsExpensive) != 0 ? 1 : 0;
}

std::int64_t APS5_VABI utext_getNativeIndex_nid_postfix(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    if (g.chunkOffset <= g.nativeIndexingLimit) {
        return g.chunkNativeStart + g.chunkOffset;
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
    if (!funcs.mapOffsetToNative) GuestFault_nid_no_patch(__func__);
    return funcs.mapOffsetToNative(ut);
}

void APS5_VABI utext_setNativeIndex_nid_postfix(UText* ut, std::int64_t nativeIndex) {
    GuestUText g = LoadUText(ut, __func__);
    if (nativeIndex < g.chunkNativeStart || nativeIndex >= g.chunkNativeLimit) {
        CallAccess(ut, nativeIndex, true, __func__);
        g = LoadUText(ut, __func__);
    } else if (static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart) <= g.nativeIndexingLimit) {
        g.chunkOffset = static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    } else {
        const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
        if (!funcs.mapNativeIndexToUTF16) GuestFault_nid_no_patch(__func__);
        g.chunkOffset = funcs.mapNativeIndexToUTF16(ut, nativeIndex);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    }
    if (g.chunkOffset < g.chunkLength) {
        const char16_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
        if (IsTrail(c)) {
            if (g.chunkOffset == 0) {
                CallAccess(ut, g.chunkNativeStart, false, __func__);
                g = LoadUText(ut, __func__);
            }
            if (g.chunkOffset > 0) {
                const char16_t lead = ReadChunkUnit(g, g.chunkOffset - 1, __func__);
                if (IsLead(lead)) {
                    g.chunkOffset--;
                    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
                }
            }
        }
    }
}

std::int8_t APS5_VABI utext_moveIndex32_nid_postfix(UText* ut, std::int32_t delta) {
    GuestUText g = LoadUText(ut, __func__);
    if (delta > 0) {
        do {
            if (g.chunkOffset >= g.chunkLength) {
                if (!CallAccess(ut, g.chunkNativeLimit, true, __func__)) return 0;
                g = LoadUText(ut, __func__);
            }
            const char16_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
            if (IsSurrogate(c)) {
                if (utext_next32_nid_postfix(ut) == Sentinel) return 0;
                g = LoadUText(ut, __func__);
            } else {
                g.chunkOffset++;
                WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
            }
        } while (--delta > 0);
    } else if (delta < 0) {
        do {
            if (g.chunkOffset <= 0) {
                if (!CallAccess(ut, g.chunkNativeStart, false, __func__)) return 0;
                g = LoadUText(ut, __func__);
            }
            const char16_t c = ReadChunkUnit(g, g.chunkOffset - 1, __func__);
            if (IsSurrogate(c)) {
                if (utext_previous32_nid_postfix(ut) == Sentinel) return 0;
                g = LoadUText(ut, __func__);
            } else {
                g.chunkOffset--;
                WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
            }
        } while (++delta < 0);
    }
    return 1;
}

std::int64_t APS5_VABI utext_getPreviousNativeIndex_nid_postfix(UText* ut) {
    GuestUText g = LoadUText(ut, __func__);
    const std::int32_t i = g.chunkOffset - 1;
    if (i >= 0) {
        const char16_t c = ReadChunkUnit(g, i, __func__);
        if (!IsTrail(c)) {
            if (i <= g.nativeIndexingLimit) {
                return g.chunkNativeStart + i;
            }
            WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), i, __func__);
            const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
            if (!funcs.mapOffsetToNative) GuestFault_nid_no_patch(__func__);
            const std::int64_t result = funcs.mapOffsetToNative(ut);
            WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), i + 1, __func__);
            return result;
        }
    }
    if (g.chunkOffset == 0 && g.chunkNativeStart == 0) return 0;
    utext_previous32_nid_postfix(ut);
    const std::int64_t result = utext_getNativeIndex_nid_postfix(ut);
    utext_next32_nid_postfix(ut);
    return result;
}

std::int32_t APS5_VABI utext_current32_nid_postfix(UText* ut) {
    GuestUText g = LoadUText(ut, __func__);
    if (g.chunkOffset == g.chunkLength) {
        if (!CallAccess(ut, g.chunkNativeLimit, true, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
    }
    const std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
    if (!IsLead(c)) return c;
    std::int32_t trail = 0;
    if (g.chunkOffset + 1 < g.chunkLength) {
        trail = ReadChunkUnit(g, g.chunkOffset + 1, __func__);
    } else {
        const std::int64_t nativePosition = g.chunkNativeLimit;
        if (CallAccess(ut, nativePosition, true, __func__)) {
            const GuestUText nextG = LoadUText(ut, __func__);
            trail = ReadChunkUnit(nextG, nextG.chunkOffset, __func__);
        }
        const bool restored = CallAccess(ut, nativePosition, false, __func__);
        g = LoadUText(ut, __func__);
        g.chunkOffset = g.chunkLength - 1;
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
        if (!restored) return Sentinel;
    }
    if (IsTrail(trail)) return GetSupplementary(c, trail);
    return c;
}

std::int32_t APS5_VABI utext_char32At_nid_postfix(UText* ut, std::int64_t nativeIndex) {
    GuestUText g = LoadUText(ut, __func__);
    if (nativeIndex >= g.chunkNativeStart && nativeIndex < g.chunkNativeStart + g.nativeIndexingLimit) {
        g.chunkOffset = static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
        const std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
        if (!IsSurrogate(c)) return c;
    }
    utext_setNativeIndex_nid_postfix(ut, nativeIndex);
    g = LoadUText(ut, __func__);
    if (nativeIndex >= g.chunkNativeStart && g.chunkOffset < g.chunkLength) {
        std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
        if (IsSurrogate(c)) c = utext_current32_nid_postfix(ut);
        return c;
    }
    return Sentinel;
}

std::int32_t APS5_VABI utext_next32_nid_postfix(UText* ut) {
    GuestUText g = LoadUText(ut, __func__);
    if (g.chunkOffset >= g.chunkLength) {
        if (!CallAccess(ut, g.chunkNativeLimit, true, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
    }
    const std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
    g.chunkOffset++;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    if (!IsLead(c)) return c;
    if (g.chunkOffset >= g.chunkLength) {
        if (!CallAccess(ut, g.chunkNativeLimit, true, __func__)) return c;
        g = LoadUText(ut, __func__);
    }
    const std::int32_t trail = ReadChunkUnit(g, g.chunkOffset, __func__);
    if (!IsTrail(trail)) return c;
    g.chunkOffset++;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    return GetSupplementary(c, trail);
}

std::int32_t APS5_VABI utext_previous32_nid_postfix(UText* ut) {
    GuestUText g = LoadUText(ut, __func__);
    if (g.chunkOffset <= 0) {
        if (!CallAccess(ut, g.chunkNativeStart, false, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
    }
    g.chunkOffset--;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    const std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
    if (!IsTrail(c)) return c;
    if (g.chunkOffset <= 0) {
        if (!CallAccess(ut, g.chunkNativeStart, false, __func__)) return c;
        g = LoadUText(ut, __func__);
    }
    const std::int32_t lead = ReadChunkUnit(g, g.chunkOffset - 1, __func__);
    if (!IsLead(lead)) return c;
    g.chunkOffset--;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    return GetSupplementary(lead, c);
}

std::int32_t APS5_VABI utext_next32From_nid_postfix(UText* ut, std::int64_t nativeIndex) {
    GuestUText g = LoadUText(ut, __func__);
    if (nativeIndex < g.chunkNativeStart || nativeIndex >= g.chunkNativeLimit) {
        if (!CallAccess(ut, nativeIndex, true, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
    } else if (nativeIndex - g.chunkNativeStart <= static_cast<std::int64_t>(g.nativeIndexingLimit)) {
        g.chunkOffset = static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    } else {
        const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
        if (!funcs.mapNativeIndexToUTF16) GuestFault_nid_no_patch(__func__);
        g.chunkOffset = funcs.mapNativeIndexToUTF16(ut, nativeIndex);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    }
    std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
    g.chunkOffset++;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    if (IsSurrogate(c)) {
        utext_setNativeIndex_nid_postfix(ut, nativeIndex);
        c = utext_next32_nid_postfix(ut);
    }
    return c;
}

std::int32_t APS5_VABI utext_previous32From_nid_postfix(UText* ut, std::int64_t nativeIndex) {
    GuestUText g = LoadUText(ut, __func__);
    if (nativeIndex <= g.chunkNativeStart || nativeIndex > g.chunkNativeLimit) {
        if (!CallAccess(ut, nativeIndex, false, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
    } else if (nativeIndex - g.chunkNativeStart <= static_cast<std::int64_t>(g.nativeIndexingLimit)) {
        g.chunkOffset = static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    } else {
        const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
        if (!funcs.mapNativeIndexToUTF16) GuestFault_nid_no_patch(__func__);
        g.chunkOffset = funcs.mapNativeIndexToUTF16(ut, nativeIndex);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
        if (g.chunkOffset == 0) {
            if (!CallAccess(ut, nativeIndex, false, __func__)) return Sentinel;
            g = LoadUText(ut, __func__);
        }
    }
    g.chunkOffset--;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    std::int32_t cPrev = ReadChunkUnit(g, g.chunkOffset, __func__);
    if (IsSurrogate(cPrev)) {
        utext_setNativeIndex_nid_postfix(ut, nativeIndex);
        cPrev = utext_previous32_nid_postfix(ut);
    }
    return cPrev;
}

std::int32_t APS5_VABI utext_extract_nid_postfix(UText* ut, std::int64_t nativeStart, std::int64_t nativeLimit,
                                                 char16_t* dest, std::int32_t destCapacity, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    const GuestUText g = LoadUText(ut, __func__);
    const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
    if (!funcs.extract) GuestFault_nid_no_patch(__func__);
    return funcs.extract(ut, nativeStart, nativeLimit, dest, destCapacity, status);
}

std::int8_t APS5_VABI utext_isWritable_nid_postfix(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    return (g.providerProperties & ProviderWritable) != 0 ? 1 : 0;
}

void APS5_VABI utext_freeze_nid_postfix(UText* ut) {
    const std::int32_t props = ReadField<std::int32_t>(ut, offsetof(GuestUText, providerProperties), __func__);
    WriteField<std::int32_t>(ut, offsetof(GuestUText, providerProperties), props & ~ProviderWritable, __func__);
}

std::int8_t APS5_VABI utext_hasMetaData_nid_postfix(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    return (g.providerProperties & ProviderHasMetaData) != 0 ? 1 : 0;
}

std::int32_t APS5_VABI utext_replace_nid_postfix(UText* ut, std::int64_t nativeStart, std::int64_t nativeLimit,
                                                 const char16_t* replacementText, std::int32_t replacementLength,
                                                 std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    const GuestUText g = LoadUText(ut, __func__);
    if ((g.providerProperties & ProviderWritable) == 0) {
        WriteStatus(status, incoming, NoWritePermission, __func__);
        return 0;
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
    if (!funcs.replace) GuestFault_nid_no_patch(__func__);
    return funcs.replace(ut, nativeStart, nativeLimit, replacementText, replacementLength, status);
}

void APS5_VABI utext_copy_nid_postfix(UText* ut, std::int64_t nativeStart, std::int64_t nativeLimit,
                                      std::int64_t destIndex, std::int8_t move, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    const GuestUText g = LoadUText(ut, __func__);
    if ((g.providerProperties & ProviderWritable) == 0) {
        WriteStatus(status, incoming, NoWritePermission, __func__);
        return;
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
    const auto fn = funcs.copy;
    if (!fn) GuestFault_nid_no_patch(__func__);
    fn(ut, nativeStart, nativeLimit, destIndex, move, status);
}

}
