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
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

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

using HandlePtr = std::shared_ptr<Icu::UTextBackend::Handle>;

struct BoundHandle {
    std::uint64_t token = 0;
    Icu::UTextBackend::ProviderKind provider = Icu::UTextBackend::ProviderKind::Utf8;
    HandlePtr handle;
};

struct ResolvedHandle {
    bool isBuiltin = false;
    Icu::UTextBackend::ProviderKind provider = Icu::UTextBackend::ProviderKind::Utf8;
    HandlePtr handle;
};

struct TrackedExtra {
    void* pExtra = nullptr;
    std::int32_t extraSize = 0;
    bool extraHeapAllocated = false;
    bool hasActive = true;
};

std::mutex gHandleMutex;
std::unordered_map<std::uintptr_t, BoundHandle> gHandles;
std::unordered_map<std::uintptr_t, TrackedExtra> gExtraAllocations;
std::unordered_set<std::uintptr_t> gHeapUTexts;
std::unordered_set<std::uintptr_t> gFrozenCustom;
std::uint64_t gNextToken = 0x4943555400000001ull;

extern const GuestUTextFuncs gUtf8Funcs;
extern const GuestUTextFuncs gUCharsFuncs;
extern const GuestUTextFuncs gConstUniStrFuncs;

UText* APS5_VABI HostClone(UText* dest, const UText* src, std::int8_t deep, std::int32_t* status);
std::int64_t APS5_VABI HostNativeLength(UText* ut);
std::int8_t APS5_VABI HostAccess(UText* ut, std::int64_t nativeIndex, std::int8_t forward);
std::int32_t APS5_VABI HostExtract(UText* ut, std::int64_t start, std::int64_t limit, char16_t* dest,
                                   std::int32_t destCapacity, std::int32_t* status);
std::int32_t APS5_VABI HostReplace(UText* ut, std::int64_t start, std::int64_t limit, const char16_t* replacementText,
                                   std::int32_t replacementLength, std::int32_t* status);
void APS5_VABI HostCopy(UText* ut, std::int64_t start, std::int64_t limit, std::int64_t destIndex,
                        std::int8_t move, std::int32_t* status);
std::int64_t APS5_VABI HostMapOffsetToNative(const UText* ut);
std::int32_t APS5_VABI HostMapNativeIndexToUTF16(const UText* ut, std::int64_t nativeIndex);
void APS5_VABI HostClose(UText* ut);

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

void RequireGuestWritable(void* destination, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    if (!destination) GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    if (!GuestWritable_nid_no_patch(destination, bytes)) GuestFault_nid_no_patch(caller);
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
    if (offset < 0 || offset >= ut.chunkLength) GuestFault_nid_no_patch(caller);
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

const GuestUTextFuncs* BuiltinFuncsFor(Icu::UTextBackend::ProviderKind provider) {
    switch (provider) {
        case Icu::UTextBackend::ProviderKind::Utf8: return &gUtf8Funcs;
        case Icu::UTextBackend::ProviderKind::UChars: return &gUCharsFuncs;
        case Icu::UTextBackend::ProviderKind::ConstUnicodeString: return &gConstUniStrFuncs;
    }
    return &gUtf8Funcs;
}

bool IsBuiltinFuncsTable(const GuestUTextFuncs* funcs) {
    return funcs == &gUtf8Funcs || funcs == &gUCharsFuncs || funcs == &gConstUniStrFuncs;
}

bool IsBuiltinHostCallback(std::uintptr_t address) {
    return address == reinterpret_cast<std::uintptr_t>(&HostClone) ||
           address == reinterpret_cast<std::uintptr_t>(&HostNativeLength) ||
           address == reinterpret_cast<std::uintptr_t>(&HostAccess) ||
           address == reinterpret_cast<std::uintptr_t>(&HostExtract) ||
           address == reinterpret_cast<std::uintptr_t>(&HostReplace) ||
           address == reinterpret_cast<std::uintptr_t>(&HostCopy) ||
           address == reinterpret_cast<std::uintptr_t>(&HostMapOffsetToNative) ||
           address == reinterpret_cast<std::uintptr_t>(&HostMapNativeIndexToUTF16) ||
           address == reinterpret_cast<std::uintptr_t>(&HostClose);
}

std::uintptr_t ResolveCodeTarget(std::uintptr_t address) {
#if defined(__x86_64__) || defined(_M_X64)
    for (int hop = 0; hop < 4; ++hop) {
        std::size_t toRead = 10;
        std::array<std::uint8_t, 10> bytes{};
        {
            ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(bytes.data(), reinterpret_cast<const void*>(address), toRead)) {
                toRead = std::min<std::size_t>(10, PageBytes - (address % PageBytes));
                if (toRead < 5 || !GuestCopyIn_nid_no_patch(bytes.data(), reinterpret_cast<const void*>(address), toRead)) {
                    break;
                }
            }
        }
        std::size_t offset = 0;
        if (toRead >= 4 && bytes[0] == 0xf3 && bytes[1] == 0x0f && bytes[2] == 0x1e && bytes[3] == 0xfa) {
            offset = 4;
        }
        if (offset + 6 <= toRead && bytes[offset] == 0xff && bytes[offset + 1] == 0x25) {
            std::int32_t disp = 0;
            std::memcpy(&disp, bytes.data() + offset + 2, sizeof(disp));
            const std::uintptr_t slotAddr = address + offset + 6 + static_cast<std::ptrdiff_t>(disp);
            std::uintptr_t target = 0;
            {
                ErrnoGuard guard;
                if (!GuestCopyIn_nid_no_patch(&target, reinterpret_cast<const void*>(slotAddr), sizeof(target))) {
                    break;
                }
            }
            if (target == 0 || target == address) break;
            address = target;
            continue;
        }
        if (offset + 5 <= toRead && bytes[offset] == 0xe9) {
            std::int32_t disp = 0;
            std::memcpy(&disp, bytes.data() + offset + 1, sizeof(disp));
            const std::uintptr_t target = address + offset + 5 + static_cast<std::ptrdiff_t>(disp);
            if (target == 0 || target == address) break;
            address = target;
            continue;
        }
        break;
    }
#endif
    return address;
}

bool IsDisallowedHostCodeAddress(std::uintptr_t address) {
#if defined(__linux__) || defined(__APPLE__)
    Dl_info targetInfo{};
    if (::dladdr(reinterpret_cast<const void*>(address), &targetInfo) == 0 || targetInfo.dli_fbase == nullptr) {
        return true;
    }
    const auto baseOf = [](const void* sym) -> void* {
        const std::uintptr_t symAddr = ResolveCodeTarget(reinterpret_cast<std::uintptr_t>(sym));
        Dl_info info{};
        return (::dladdr(reinterpret_cast<const void*>(symAddr), &info) != 0) ? info.dli_fbase : nullptr;
    };
    static void* const selfBase = baseOf(reinterpret_cast<const void*>(&HostClose));
    static void* const libcBase = baseOf(reinterpret_cast<const void*>(&GuestExecutableAddress_nid_no_patch));
    static void* const hostCBase = baseOf(reinterpret_cast<const void*>(&std::malloc));
    static void* const hostCxxBase = baseOf(reinterpret_cast<const void*>(&std::terminate));
    if (selfBase != nullptr && targetInfo.dli_fbase == selfBase) return true;
    if (libcBase != nullptr && targetInfo.dli_fbase == libcBase) return true;
    if (hostCBase != nullptr && targetInfo.dli_fbase == hostCBase) return true;
    if (hostCxxBase != nullptr && targetInfo.dli_fbase == hostCxxBase) return true;
    return false;
#elif defined(_WIN32)
    const auto moduleOf = [](std::uintptr_t symAddr) -> HMODULE {
        HMODULE mod = nullptr;
        if (!::GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(symAddr), &mod)) {
            return nullptr;
        }
        return mod;
    };
    const auto resolvedModuleOf = [&](const void* sym) -> HMODULE {
        return moduleOf(ResolveCodeTarget(reinterpret_cast<std::uintptr_t>(sym)));
    };
    const HMODULE targetMod = moduleOf(address);
    if (targetMod == nullptr) return true;
    static const HMODULE mainMod = ::GetModuleHandleA(nullptr);
    static const HMODULE selfMod = resolvedModuleOf(reinterpret_cast<const void*>(&HostClose));
    static const HMODULE libcMod = resolvedModuleOf(reinterpret_cast<const void*>(&GuestExecutableAddress_nid_no_patch));
    static const HMODULE hostCMod = resolvedModuleOf(reinterpret_cast<const void*>(&std::malloc));
    static const HMODULE hostCxxMod = resolvedModuleOf(reinterpret_cast<const void*>(&std::terminate));
    static const HMODULE kernel32Mod = ::GetModuleHandleA("kernel32.dll");
    static const HMODULE ntdllMod = ::GetModuleHandleA("ntdll.dll");
    if (selfMod != nullptr && targetMod == selfMod) return true;
    if (libcMod != nullptr && targetMod == libcMod) return true;
    if (kernel32Mod != nullptr && targetMod == kernel32Mod) return true;
    if (ntdllMod != nullptr && targetMod == ntdllMod) return true;
    if (hostCMod != nullptr && hostCMod != mainMod && targetMod == hostCMod) return true;
    if (hostCxxMod != nullptr && hostCxxMod != mainMod && targetMod == hostCxxMod) return true;
    return false;
#else
    (void)address;
    return false;
#endif
}

template <typename Fn>
Fn ValidateCustomCallback(Fn fn, bool allowNull, const char* caller) {
    if (fn == nullptr) {
        if (allowNull) return nullptr;
        GuestFault_nid_no_patch(caller);
    }
    const auto address = reinterpret_cast<std::uintptr_t>(fn);
    if (IsBuiltinHostCallback(address)) GuestFault_nid_no_patch(caller);
    {
        ErrnoGuard guard;
        if (!GuestExecutableAddress_nid_no_patch(address)) GuestFault_nid_no_patch(caller);
    }
    if (IsDisallowedHostCodeAddress(address)) GuestFault_nid_no_patch(caller);
    const std::uintptr_t resolved = ResolveCodeTarget(address);
    if (resolved != address) {
        if (IsBuiltinHostCallback(resolved)) GuestFault_nid_no_patch(caller);
        {
            ErrnoGuard guard;
            if (!GuestExecutableAddress_nid_no_patch(resolved)) GuestFault_nid_no_patch(caller);
        }
        if (IsDisallowedHostCodeAddress(resolved)) GuestFault_nid_no_patch(caller);
    }
    return fn;
}

std::uint64_t TokenFromPrivP(const void* privP) {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(privP));
}

void* PrivPFromToken(std::uint64_t token) {
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(token));
}

std::uint64_t AllocateToken() {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    std::uint64_t token = gNextToken++;
    if (token == 0) token = gNextToken++;
    return token;
}

void RegisterHandle(const UText* ut, std::uint64_t token, Icu::UTextBackend::ProviderKind provider, HandlePtr handle) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    const auto key = reinterpret_cast<std::uintptr_t>(ut);
    gFrozenCustom.erase(key);
    gHandles[key] = BoundHandle{token, provider, std::move(handle)};
}

void ClearFrozenCustom(const UText* ut) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    gFrozenCustom.erase(reinterpret_cast<std::uintptr_t>(ut));
}

bool TryRecordHeapUText(const UText* ut) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    try {
        gHeapUTexts.insert(reinterpret_cast<std::uintptr_t>(ut));
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

void ClearHeapUText(const UText* ut) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    gHeapUTexts.erase(reinterpret_cast<std::uintptr_t>(ut));
}

bool TryRecordExtraAllocation(const UText* ut, void* pExtra, std::int32_t extraSize, bool extraHeapAllocated) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    const auto key = reinterpret_cast<std::uintptr_t>(ut);
    if (pExtra == nullptr || extraSize <= 0) {
        gExtraAllocations.erase(key);
        return true;
    }
    try {
        gExtraAllocations[key] = TrackedExtra{pExtra, extraSize, extraHeapAllocated, true};
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

bool TryEnsureExtraSlot(const UText* ut, bool* insertedSlot) {
    *insertedSlot = false;
    std::lock_guard<std::mutex> lock(gHandleMutex);
    const auto key = reinterpret_cast<std::uintptr_t>(ut);
    if (gExtraAllocations.find(key) != gExtraAllocations.end()) return true;
    try {
        gExtraAllocations.emplace(key, TrackedExtra{nullptr, 0, false, false});
        *insertedSlot = true;
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

void CommitStagedExtraAllocation(const UText* ut, void* pExtra, std::int32_t extraSize) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    const auto key = reinterpret_cast<std::uintptr_t>(ut);
    const auto it = gExtraAllocations.find(key);
    if (it != gExtraAllocations.end()) {
        it->second = TrackedExtra{pExtra, extraSize, true, true};
    } else {
        gExtraAllocations[key] = TrackedExtra{pExtra, extraSize, true, true};
    }
}

void ReleaseInactiveExtraSlot(const UText* ut) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    const auto key = reinterpret_cast<std::uintptr_t>(ut);
    const auto it = gExtraAllocations.find(key);
    if (it != gExtraAllocations.end() && !it->second.hasActive) {
        gExtraAllocations.erase(it);
    }
}

struct StagedExtraGuard {
    const UText* ut = nullptr;
    void* extra = nullptr;
    bool insertedSlot = false;
    void Disarm() {
        extra = nullptr;
        insertedSlot = false;
    }
    ~StagedExtraGuard() {
        if (insertedSlot) ReleaseInactiveExtraSlot(ut);
        if (extra != nullptr) IcuReleaseMemory_nid_no_patch(extra);
    }
};

void ClearExtraAllocation(const UText* ut) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    gExtraAllocations.erase(reinterpret_cast<std::uintptr_t>(ut));
}

void ValidateRetainedExtra(const UText* ut, const GuestUText& g, const char* caller) {
    const bool hasExtraFlag = (g.flags & UtextExtraHeapAllocated) != 0;
    const bool claimsExtra = g.pExtra != nullptr || g.extraSize != 0 || hasExtraFlag;
    std::lock_guard<std::mutex> lock(gHandleMutex);
    const auto key = reinterpret_cast<std::uintptr_t>(ut);
    const auto it = gExtraAllocations.find(key);
    if (!claimsExtra) {
        if (it != gExtraAllocations.end() && it->second.hasActive) {
            gExtraAllocations.erase(it);
        }
        return;
    }
    if (it == gExtraAllocations.end() ||
        !it->second.hasActive ||
        it->second.pExtra != g.pExtra ||
        it->second.extraSize != g.extraSize ||
        it->second.extraHeapAllocated != hasExtraFlag) {
        GuestFault_nid_no_patch(caller);
    }
}

void ValidateCloseState(const UText* ut, const GuestUText& g, const char* caller) {
    const bool hasExtraFlag = (g.flags & UtextExtraHeapAllocated) != 0;
    const auto key = reinterpret_cast<std::uintptr_t>(ut);
    std::lock_guard<std::mutex> lock(gHandleMutex);
    const auto it = gExtraAllocations.find(key);
    if (it != gExtraAllocations.end() && it->second.hasActive) {
        if (it->second.pExtra != g.pExtra ||
            it->second.extraSize != g.extraSize ||
            it->second.extraHeapAllocated != hasExtraFlag) {
            GuestFault_nid_no_patch(caller);
        }
    } else if (hasExtraFlag && g.pExtra != nullptr) {
        const auto extraAddr = reinterpret_cast<std::uintptr_t>(g.pExtra);
        if (gHeapUTexts.find(extraAddr) != gHeapUTexts.end()) {
            GuestFault_nid_no_patch(caller);
        }
        for (const auto& entry : gExtraAllocations) {
            if (entry.second.hasActive && entry.second.pExtra == g.pExtra) {
                GuestFault_nid_no_patch(caller);
            }
        }
    }
    if ((g.flags & UtextHeapAllocated) != 0 && gHeapUTexts.find(key) == gHeapUTexts.end()) {
        for (const auto& entry : gExtraAllocations) {
            if (entry.second.hasActive && reinterpret_cast<std::uintptr_t>(entry.second.pExtra) == key) {
                GuestFault_nid_no_patch(caller);
            }
        }
    }
}

bool ConsumeCloseExtra(const UText* ut, const GuestUText& g, const char* caller, void** extraToRelease) {
    *extraToRelease = nullptr;
    const bool hasExtraFlag = (g.flags & UtextExtraHeapAllocated) != 0;
    const auto key = reinterpret_cast<std::uintptr_t>(ut);
    std::lock_guard<std::mutex> lock(gHandleMutex);
    const auto it = gExtraAllocations.find(key);
    if (it != gExtraAllocations.end() && it->second.hasActive) {
        if (it->second.pExtra != g.pExtra ||
            it->second.extraSize != g.extraSize ||
            it->second.extraHeapAllocated != hasExtraFlag) {
            GuestFault_nid_no_patch(caller);
        }
        if (it->second.extraHeapAllocated) {
            *extraToRelease = it->second.pExtra;
            gExtraAllocations.erase(it);
            return true;
        }
        return false;
    }
    if (hasExtraFlag && g.pExtra != nullptr) {
        const auto extraAddr = reinterpret_cast<std::uintptr_t>(g.pExtra);
        if (gHeapUTexts.find(extraAddr) != gHeapUTexts.end()) {
            GuestFault_nid_no_patch(caller);
        }
        for (const auto& entry : gExtraAllocations) {
            if (entry.second.hasActive && entry.second.pExtra == g.pExtra) {
                GuestFault_nid_no_patch(caller);
            }
        }
        *extraToRelease = g.pExtra;
        return true;
    }
    return false;
}

void ClearStaleRegistration(const UText* ut) {
    HandlePtr stale;
    {
        std::lock_guard<std::mutex> lock(gHandleMutex);
        const auto key = reinterpret_cast<std::uintptr_t>(ut);
        gFrozenCustom.erase(key);
        const auto it = gHandles.find(key);
        if (it != gHandles.end()) {
            stale = std::move(it->second.handle);
            gHandles.erase(it);
        }
    }
    stale.reset();
}

void MarkFrozenCustom(const UText* ut) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    gFrozenCustom.insert(reinterpret_cast<std::uintptr_t>(ut));
}

bool IsFrozenCustom(const UText* ut) {
    std::lock_guard<std::mutex> lock(gHandleMutex);
    return gFrozenCustom.find(reinterpret_cast<std::uintptr_t>(ut)) != gFrozenCustom.end();
}

ResolvedHandle ResolveHandle(const UText* ut, const GuestUText& g, const char* caller) {
    const auto key = reinterpret_cast<std::uintptr_t>(ut);
    std::lock_guard<std::mutex> lock(gHandleMutex);
    const auto it = gHandles.find(key);
    if (it != gHandles.end()) {
        const std::uint64_t token = TokenFromPrivP(g.privP);
        if (token == 0 || token != it->second.token || g.pFuncs != BuiltinFuncsFor(it->second.provider)) {
            GuestFault_nid_no_patch(caller);
        }
        return ResolvedHandle{true, it->second.provider, it->second.handle};
    }
    if (IsBuiltinFuncsTable(g.pFuncs)) {
        GuestFault_nid_no_patch(caller);
    }
    return ResolvedHandle{false, Icu::UTextBackend::ProviderKind::Utf8, nullptr};
}

bool CloseRegisteredBuiltin(UText* ut, const GuestUText& g, const char* caller) {
    HandlePtr handle;
    {
        const auto key = reinterpret_cast<std::uintptr_t>(ut);
        std::lock_guard<std::mutex> lock(gHandleMutex);
        const auto it = gHandles.find(key);
        if (it == gHandles.end()) {
            if (IsBuiltinFuncsTable(g.pFuncs)) {
                GuestFault_nid_no_patch(caller);
            }
            return false;
        }
        const std::uint64_t token = TokenFromPrivP(g.privP);
        if (token == 0 || token != it->second.token || g.pFuncs != BuiltinFuncsFor(it->second.provider)) {
            GuestFault_nid_no_patch(caller);
        }
        handle = std::move(it->second.handle);
        gHandles.erase(it);
    }
    handle.reset();
    GuestUText updated = g;
    updated.privP = nullptr;
    updated.context = nullptr;
    StoreUText(ut, updated, caller);
    return true;
}

void ValidateChunkCursor(const ResolvedHandle& resolved, const GuestUText& g, const char* caller) {
    if (resolved.isBuiltin) {
        if (!Icu::UTextBackend::ValidateCursor(resolved.handle.get(), ToChunkState(g))) {
            GuestFault_nid_no_patch(caller);
        }
        return;
    }
    if (g.chunkLength < 0 || g.chunkOffset < 0 || g.chunkOffset > g.chunkLength) {
        GuestFault_nid_no_patch(caller);
    }
}

void ValidateAndSyncChunkCursor(UText* ut, const ResolvedHandle& resolved, GuestUText& g, const char* caller) {
    if (resolved.isBuiltin) {
        auto state = ToChunkState(g);
        bool refreshed = false;
        if (!Icu::UTextBackend::ValidateAndRefreshCursor(resolved.handle.get(), &state, &refreshed)) {
            GuestFault_nid_no_patch(caller);
        }
        if (refreshed) {
            ApplyChunkState(g, state);
            StoreUText(ut, g, caller);
        }
        return;
    }
    if (g.chunkLength < 0 || g.chunkOffset < 0 || g.chunkOffset > g.chunkLength) {
        GuestFault_nid_no_patch(caller);
    }
}

UText* BuiltinClone(UText* dest, const UText* src, const GuestUText& srcGuest, const ResolvedHandle& srcResolved,
                    std::int8_t deep, std::int32_t* status, const char* caller) {
    const std::int32_t incoming = ReadStatus(status, caller);
    if (incoming > 0) return nullptr;
    std::int32_t local = incoming;
    Icu::UTextBackend::ChunkState destState{};
    bool validState = true;
    HandlePtr destHandle(
        Icu::UTextBackend::Clone(srcResolved.handle.get(), ToChunkState(srcGuest), deep != 0, &destState, &local, &validState),
        Icu::UTextBackend::Close);
    if (!validState) GuestFault_nid_no_patch(caller);
    if (local > 0 || !destHandle) {
        WriteStatus(status, incoming, local, caller);
        return nullptr;
    }
    UText* result = utext_setup(dest, 0, status);
    const std::int32_t setupStatus = ReadStatus(status, caller);
    if (setupStatus > 0 || !result) {
        return result;
    }
    const std::uint64_t token = AllocateToken();
    GuestUText destGuest = LoadUText(result, caller);
    destGuest.pFuncs = BuiltinFuncsFor(srcResolved.provider);
    destGuest.context = (deep != 0) ? Icu::UTextBackend::Context(destHandle.get()) : srcGuest.context;
    destGuest.privP = PrivPFromToken(token);
    ApplyChunkState(destGuest, destState);
    StoreUText(result, destGuest, caller);
    RegisterHandle(result, token, srcResolved.provider, std::move(destHandle));
    WriteStatus(status, incoming, local, caller);
    return result;
}

std::int64_t BuiltinNativeLength(UText* ut, GuestUText& g, const ResolvedHandle& resolved, const char* caller) {
    auto state = ToChunkState(g);
    std::int64_t length = 0;
    if (!Icu::UTextBackend::NativeLength(resolved.handle.get(), &state, &length)) {
        GuestFault_nid_no_patch(caller);
    }
    ApplyChunkState(g, state);
    StoreUText(ut, g, caller);
    return length;
}

bool BuiltinAccess(UText* ut, GuestUText& g, const ResolvedHandle& resolved, std::int64_t nativeIndex, bool forward,
                   const char* caller) {
    auto state = ToChunkState(g);
    bool accessed = false;
    if (!Icu::UTextBackend::Access(resolved.handle.get(), nativeIndex, forward, &state, &accessed)) {
        GuestFault_nid_no_patch(caller);
    }
    ApplyChunkState(g, state);
    StoreUText(ut, g, caller);
    return accessed;
}

std::int32_t BuiltinExtract(UText* ut, GuestUText& g, const ResolvedHandle& resolved, std::int64_t start,
                            std::int64_t limit, char16_t* dest, std::int32_t destCapacity, std::int32_t* status,
                            const char* caller) {
    const std::int32_t incoming = ReadStatus(status, caller);
    if (incoming > 0) return 0;
    if (destCapacity < 0 || (dest == nullptr && destCapacity > 0)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, caller);
        return 0;
    }
    auto state = ToChunkState(g);
    std::vector<char16_t> buffer(destCapacity > 0 ? static_cast<std::size_t>(destCapacity) : 0u);
    std::int32_t local = incoming;
    std::int32_t length = 0;
    if (!Icu::UTextBackend::Extract(resolved.handle.get(), start, limit, destCapacity > 0 ? buffer.data() : nullptr,
                                    destCapacity, &state, &local, &length)) {
        GuestFault_nid_no_patch(caller);
    }
    ApplyChunkState(g, state);
    StoreUText(ut, g, caller);
    if (destCapacity > 0 && (local <= 0 || local == Icu::BufferOverflow)) {
        const std::size_t written = (length < destCapacity)
            ? static_cast<std::size_t>(length) + 1u
            : static_cast<std::size_t>(destCapacity);
        if (written > 0) {
            ErrnoGuard guard;
            if (!GuestCopyOut_nid_no_patch(dest, buffer.data(), written * sizeof(char16_t))) {
                GuestFault_nid_no_patch(caller);
            }
        }
    }
    WriteStatus(status, incoming, local, caller);
    return length;
}

std::int32_t BuiltinReplace(UText* ut, GuestUText& g, const ResolvedHandle& resolved, std::int64_t start,
                            std::int64_t limit, const char16_t* replacementText, std::int32_t replacementLength,
                            std::int32_t* status, const char* caller) {
    const std::int32_t incoming = ReadStatus(status, caller);
    if (incoming > 0) return 0;
    if (!Icu::UTextBackend::IsWritable(resolved.handle.get())) {
        WriteStatus(status, incoming, NoWritePermission, caller);
        return 0;
    }
    if (replacementText == nullptr && replacementLength != 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, caller);
        return 0;
    }
    if (replacementLength < -1) {
        WriteStatus(status, incoming, Icu::IllegalArgument, caller);
        return 0;
    }
    const std::u16string hostReplacement = ReadGuestU16(replacementText, replacementLength, caller);
    auto state = ToChunkState(g);
    std::int32_t local = incoming;
    std::int32_t delta = 0;
    if (!Icu::UTextBackend::Replace(resolved.handle.get(), start, limit, hostReplacement.c_str(),
                                    static_cast<std::int32_t>(hostReplacement.size()), &state, &local, &delta)) {
        GuestFault_nid_no_patch(caller);
    }
    ApplyChunkState(g, state);
    StoreUText(ut, g, caller);
    WriteStatus(status, incoming, local, caller);
    return delta;
}

void BuiltinCopy(UText* ut, GuestUText& g, const ResolvedHandle& resolved, std::int64_t start, std::int64_t limit,
                 std::int64_t destIndex, std::int8_t move, std::int32_t* status, const char* caller) {
    const std::int32_t incoming = ReadStatus(status, caller);
    if (incoming > 0) return;
    if (!Icu::UTextBackend::IsWritable(resolved.handle.get())) {
        WriteStatus(status, incoming, NoWritePermission, caller);
        return;
    }
    auto state = ToChunkState(g);
    std::int32_t local = incoming;
    if (!Icu::UTextBackend::Copy(resolved.handle.get(), start, limit, destIndex, move != 0, &state, &local)) {
        GuestFault_nid_no_patch(caller);
    }
    ApplyChunkState(g, state);
    StoreUText(ut, g, caller);
    WriteStatus(status, incoming, local, caller);
}

std::int64_t BuiltinMapOffsetToNative(const GuestUText& g, const ResolvedHandle& resolved, const char* caller) {
    std::int64_t nativeIndex = 0;
    if (!Icu::UTextBackend::MapOffsetToNative(resolved.handle.get(), ToChunkState(g), &nativeIndex)) {
        GuestFault_nid_no_patch(caller);
    }
    return nativeIndex;
}

std::int32_t BuiltinMapNativeIndexToUTF16(const GuestUText& g, const ResolvedHandle& resolved, std::int64_t nativeIndex,
                                          const char* caller) {
    std::int32_t offset = 0;
    if (!Icu::UTextBackend::MapNativeIndexToUTF16(resolved.handle.get(), ToChunkState(g), nativeIndex, &offset)) {
        GuestFault_nid_no_patch(caller);
    }
    return offset;
}

UText* APS5_VABI HostClone(UText* dest, const UText* src, std::int8_t deep, std::int32_t* status) {
    const GuestUText srcGuest = LoadUText(src, __func__);
    const ResolvedHandle resolved = ResolveHandle(src, srcGuest, __func__);
    if (!resolved.isBuiltin) GuestFault_nid_no_patch(__func__);
    return BuiltinClone(dest, src, srcGuest, resolved, deep, status, __func__);
}

std::int64_t APS5_VABI HostNativeLength(UText* ut) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (!resolved.isBuiltin) GuestFault_nid_no_patch(__func__);
    return BuiltinNativeLength(ut, g, resolved, __func__);
}

std::int8_t APS5_VABI HostAccess(UText* ut, std::int64_t nativeIndex, std::int8_t forward) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (!resolved.isBuiltin) GuestFault_nid_no_patch(__func__);
    return BuiltinAccess(ut, g, resolved, nativeIndex, forward != 0, __func__) ? 1 : 0;
}

std::int32_t APS5_VABI HostExtract(UText* ut, std::int64_t start, std::int64_t limit, char16_t* dest,
                                   std::int32_t destCapacity, std::int32_t* status) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (!resolved.isBuiltin) GuestFault_nid_no_patch(__func__);
    return BuiltinExtract(ut, g, resolved, start, limit, dest, destCapacity, status, __func__);
}

std::int32_t APS5_VABI HostReplace(UText* ut, std::int64_t start, std::int64_t limit, const char16_t* replacementText,
                                   std::int32_t replacementLength, std::int32_t* status) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (!resolved.isBuiltin) GuestFault_nid_no_patch(__func__);
    return BuiltinReplace(ut, g, resolved, start, limit, replacementText, replacementLength, status, __func__);
}

void APS5_VABI HostCopy(UText* ut, std::int64_t start, std::int64_t limit, std::int64_t destIndex,
                        std::int8_t move, std::int32_t* status) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (!resolved.isBuiltin) GuestFault_nid_no_patch(__func__);
    BuiltinCopy(ut, g, resolved, start, limit, destIndex, move, status, __func__);
}

std::int64_t APS5_VABI HostMapOffsetToNative(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (!resolved.isBuiltin) GuestFault_nid_no_patch(__func__);
    return BuiltinMapOffsetToNative(g, resolved, __func__);
}

std::int32_t APS5_VABI HostMapNativeIndexToUTF16(const UText* ut, std::int64_t nativeIndex) {
    const GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (!resolved.isBuiltin) GuestFault_nid_no_patch(__func__);
    return BuiltinMapNativeIndexToUTF16(g, resolved, nativeIndex, __func__);
}

void APS5_VABI HostClose(UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    if (!CloseRegisteredBuiltin(ut, g, __func__)) GuestFault_nid_no_patch(__func__);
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
    GuestUText g = LoadUText(ut, caller);
    const ResolvedHandle resolved = ResolveHandle(ut, g, caller);
    if (resolved.isBuiltin) {
        return BuiltinAccess(ut, g, resolved, index, forward, caller);
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, caller);
    const AccessFn accessFn = ValidateCustomCallback(funcs.access, false, caller);
    return accessFn(ut, index, forward ? 1 : 0) != 0;
}

std::int64_t CallMapOffsetToNative(const UText* ut, const GuestUText& g, const ResolvedHandle& resolved,
                                   const char* caller) {
    if (resolved.isBuiltin) {
        return BuiltinMapOffsetToNative(g, resolved, caller);
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, caller);
    const MapOffsetToNativeFn mapFn = ValidateCustomCallback(funcs.mapOffsetToNative, false, caller);
    return mapFn(ut);
}

std::int32_t CallMapNativeIndexToUTF16(const UText* ut, const GuestUText& g, const ResolvedHandle& resolved,
                                       std::int64_t nativeIndex, const char* caller) {
    if (resolved.isBuiltin) {
        return BuiltinMapNativeIndexToUTF16(g, resolved, nativeIndex, caller);
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, caller);
    const MapNativeIndexToUTF16Fn mapFn = ValidateCustomCallback(funcs.mapNativeIndexToUTF16, false, caller);
    return mapFn(ut, nativeIndex);
}

void CloseProvider(UText* ut, const GuestUText& g, const char* caller) {
    if (CloseRegisteredBuiltin(ut, g, caller)) return;
    ClearFrozenCustom(ut);
    if (g.pFuncs != nullptr) {
        const CloseFn closeFn = ReadValue<CloseFn>(
            reinterpret_cast<const std::uint8_t*>(g.pFuncs) + offsetof(GuestUTextFuncs, close), caller);
        const CloseFn validated = ValidateCustomCallback(closeFn, true, caller);
        if (validated != nullptr) validated(ut);
    }
}

}

extern "C" {

UText* APS5_VABI utext_setup(UText* ut, std::int32_t extraSpace, std::int32_t* status) {
    if (!status) return ut;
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
        ClearStaleRegistration(reinterpret_cast<UText*>(raw));
        ClearExtraAllocation(reinterpret_cast<UText*>(raw));
        ClearHeapUText(reinterpret_cast<UText*>(raw));
        if (!TryRecordHeapUText(reinterpret_cast<UText*>(raw))) {
            IcuReleaseMemory_nid_no_patch(raw);
            WriteStatus(status, incoming, MemoryAllocationError, __func__);
            return nullptr;
        }
        if (extraSpace > 0) {
            if (!TryRecordExtraAllocation(reinterpret_cast<UText*>(raw), init.pExtra, extraSpace, false)) {
                ClearHeapUText(reinterpret_cast<UText*>(raw));
                IcuReleaseMemory_nid_no_patch(raw);
                WriteStatus(status, incoming, MemoryAllocationError, __func__);
                return nullptr;
            }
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
    ValidateRetainedExtra(ut, g, __func__);
    RequireGuestWritable(ut, sizeof(GuestUText), __func__);

    StagedExtraGuard staged{ut, nullptr, false};
    if (extraSpace > g.extraSize) {
        void* extra = uprv_malloc_nid_postfix(static_cast<std::size_t>(extraSpace));
        if (!extra) {
            WriteStatus(status, incoming, MemoryAllocationError, __func__);
            return ut;
        }
        staged.extra = extra;
        if (!TryEnsureExtraSlot(ut, &staged.insertedSlot)) {
            WriteStatus(status, incoming, MemoryAllocationError, __func__);
            return ut;
        }
    }

    if ((g.flags & UtextOpen) != 0) {
        CloseProvider(ut, g, __func__);
        g = LoadUText(ut, __func__);
        ValidateRetainedExtra(ut, g, __func__);
    } else {
        ClearStaleRegistration(ut);
    }
    if (IsBuiltinFuncsTable(g.pFuncs)) {
        g.pFuncs = nullptr;
    }

    if (staged.extra != nullptr) {
        void* oldExtra = ((g.flags & UtextExtraHeapAllocated) != 0) ? g.pExtra : nullptr;
        void* newExtra = staged.extra;
        CommitStagedExtraAllocation(ut, newExtra, extraSpace);
        staged.Disarm();
        if (oldExtra != nullptr) {
            IcuReleaseMemory_nid_no_patch(oldExtra);
        }
        g.pExtra = newExtra;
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
    const GuestUText g = LoadUText(ut, __func__);
    RequireGuestWritable(ut, sizeof(GuestUText), __func__);
    ValidateCloseState(ut, g, __func__);
    CloseProvider(ut, g, __func__);
    const GuestUText afterClose = LoadUText(ut, __func__);
    ValidateCloseState(ut, afterClose, __func__);
    std::int32_t flags = afterClose.flags & ~UtextOpen;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, flags), flags, __func__);
    void* extraToRelease = nullptr;
    const bool releaseExtra = ConsumeCloseExtra(ut, afterClose, __func__, &extraToRelease);
    if (releaseExtra) {
        IcuReleaseMemory_nid_no_patch(extraToRelease);
        WriteField<void*>(ut, offsetof(GuestUText, pExtra), nullptr, __func__);
        flags = ReadField<std::int32_t>(ut, offsetof(GuestUText, flags), __func__) & ~UtextExtraHeapAllocated;
        WriteField<std::int32_t>(ut, offsetof(GuestUText, flags), flags, __func__);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, extraSize), 0, __func__);
    }
    WriteField<const GuestUTextFuncs*>(ut, offsetof(GuestUText, pFuncs), nullptr, __func__);
    if ((flags & UtextHeapAllocated) != 0) {
        WriteField<std::uint32_t>(ut, offsetof(GuestUText, magic), 0, __func__);
        ClearExtraAllocation(ut);
        ClearHeapUText(ut);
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
    HandlePtr handle(Icu::UTextBackend::OpenUTF8(s, length, &state, &local), Icu::UTextBackend::Close);
    if (local > 0 || !handle) {
        WriteStatus(status, incoming, local, __func__);
        return nullptr;
    }
    ut = utext_setup(ut, 0, status);
    const std::int32_t setupStatus = ReadStatus(status, __func__);
    if (setupStatus > 0 || !ut) {
        return ut;
    }
    const std::uint64_t token = AllocateToken();
    GuestUText g = LoadUText(ut, __func__);
    g.pFuncs = &gUtf8Funcs;
    g.context = s;
    g.privP = PrivPFromToken(token);
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    RegisterHandle(ut, token, Icu::UTextBackend::ProviderKind::Utf8, std::move(handle));
    WriteStatus(status, incoming, local, __func__);
    return ut;
}

UText* APS5_VABI utext_openUChars(UText* ut, const char16_t* s, std::int64_t length, std::int32_t* status) {
    if (!status) return nullptr;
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
    HandlePtr handle(Icu::UTextBackend::OpenUChars(s, length, &state, &local), Icu::UTextBackend::Close);
    if (local > 0 || !handle) {
        WriteStatus(status, incoming, local, __func__);
        return nullptr;
    }
    ut = utext_setup(ut, 0, status);
    const std::int32_t setupStatus = ReadStatus(status, __func__);
    if (setupStatus > 0 || !ut) {
        return ut;
    }
    const std::uint64_t token = AllocateToken();
    GuestUText g = LoadUText(ut, __func__);
    g.pFuncs = &gUCharsFuncs;
    g.context = s;
    g.privP = PrivPFromToken(token);
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    RegisterHandle(ut, token, Icu::UTextBackend::ProviderKind::UChars, std::move(handle));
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
    HandlePtr handle(Icu::UTextBackend::OpenConstUnicodeString(buffer, length, &state, &local), Icu::UTextBackend::Close);
    if (local > 0 || !handle) {
        WriteStatus(status, incoming, local, __func__);
        return nullptr;
    }
    ut = utext_setup(ut, 0, status);
    const std::int32_t setupStatus = ReadStatus(status, __func__);
    if (setupStatus > 0 || !ut) {
        return ut;
    }
    const std::uint64_t token = AllocateToken();
    GuestUText g = LoadUText(ut, __func__);
    g.pFuncs = &gConstUniStrFuncs;
    g.context = s;
    g.privP = PrivPFromToken(token);
    ApplyChunkState(g, state);
    StoreUText(ut, g, __func__);
    RegisterHandle(ut, token, Icu::UTextBackend::ProviderKind::ConstUnicodeString, std::move(handle));
    WriteStatus(status, incoming, local, __func__);
    return ut;
}

UText* APS5_VABI utext_clone_nid_postfix(UText* dest, const UText* src, std::int8_t deep, std::int8_t readOnly,
                                         std::int32_t* status) {
    if (!status) return dest;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return dest;
    const GuestUText srcGuest = LoadUText(src, __func__);
    const ResolvedHandle resolved = ResolveHandle(src, srcGuest, __func__);
    UText* result = nullptr;
    if (resolved.isBuiltin) {
        result = BuiltinClone(dest, src, srcGuest, resolved, deep, status, __func__);
    } else {
        const GuestUTextFuncs funcs = LoadFuncs(srcGuest, __func__);
        const CloneFn cloneFn = ValidateCustomCallback(funcs.clone, false, __func__);
        result = cloneFn(dest, src, deep, status);
    }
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
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (resolved.isBuiltin) {
        return BuiltinNativeLength(ut, g, resolved, __func__);
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
    const NativeLengthFn lengthFn = ValidateCustomCallback(funcs.nativeLength, false, __func__);
    return lengthFn(ut);
}

std::int8_t APS5_VABI utext_isLengthExpensive_nid_postfix(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (resolved.isBuiltin) {
        return (Icu::UTextBackend::ProviderProperties(resolved.handle.get()) & ProviderLengthIsExpensive) != 0 ? 1 : 0;
    }
    return (g.providerProperties & ProviderLengthIsExpensive) != 0 ? 1 : 0;
}

std::int64_t APS5_VABI utext_getNativeIndex_nid_postfix(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateChunkCursor(resolved, g, __func__);
    if (g.chunkOffset <= g.nativeIndexingLimit) {
        return g.chunkNativeStart + g.chunkOffset;
    }
    return CallMapOffsetToNative(ut, g, resolved, __func__);
}

void APS5_VABI utext_setNativeIndex_nid_postfix(UText* ut, std::int64_t nativeIndex) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    if (nativeIndex < g.chunkNativeStart || nativeIndex >= g.chunkNativeLimit) {
        CallAccess(ut, nativeIndex, true, __func__);
        g = LoadUText(ut, __func__);
        ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    } else if (static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart) <= g.nativeIndexingLimit) {
        g.chunkOffset = static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    } else {
        g.chunkOffset = CallMapNativeIndexToUTF16(ut, g, resolved, nativeIndex, __func__);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    }
    if (g.chunkOffset < g.chunkLength) {
        const char16_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
        if (IsTrail(c)) {
            if (g.chunkOffset == 0) {
                CallAccess(ut, g.chunkNativeStart, false, __func__);
                g = LoadUText(ut, __func__);
                ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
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
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    if (delta > 0) {
        do {
            if (g.chunkOffset >= g.chunkLength) {
                if (!CallAccess(ut, g.chunkNativeLimit, true, __func__)) return 0;
                g = LoadUText(ut, __func__);
                ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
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
                ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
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
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    const std::int32_t i = g.chunkOffset - 1;
    if (i >= 0) {
        const char16_t c = ReadChunkUnit(g, i, __func__);
        if (!IsTrail(c)) {
            if (i <= g.nativeIndexingLimit) {
                return g.chunkNativeStart + i;
            }
            WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), i, __func__);
            g.chunkOffset = i;
            const std::int64_t result = CallMapOffsetToNative(ut, g, resolved, __func__);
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
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    if (g.chunkOffset == g.chunkLength) {
        if (!CallAccess(ut, g.chunkNativeLimit, true, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
        ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    }
    const std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
    if (!IsLead(c)) return c;
    std::int32_t trail = 0;
    if (g.chunkOffset + 1 < g.chunkLength) {
        trail = ReadChunkUnit(g, g.chunkOffset + 1, __func__);
    } else {
        const std::int64_t nativePosition = g.chunkNativeLimit;
        if (CallAccess(ut, nativePosition, true, __func__)) {
            GuestUText nextG = LoadUText(ut, __func__);
            ValidateAndSyncChunkCursor(ut, resolved, nextG, __func__);
            trail = ReadChunkUnit(nextG, nextG.chunkOffset, __func__);
        }
        const bool restored = CallAccess(ut, nativePosition, false, __func__);
        g = LoadUText(ut, __func__);
        ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
        g.chunkOffset = g.chunkLength - 1;
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
        if (!restored) return Sentinel;
    }
    if (IsTrail(trail)) return GetSupplementary(c, trail);
    return c;
}

std::int32_t APS5_VABI utext_char32At_nid_postfix(UText* ut, std::int64_t nativeIndex) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    if (nativeIndex >= g.chunkNativeStart && nativeIndex < g.chunkNativeStart + g.nativeIndexingLimit) {
        g.chunkOffset = static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
        const std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
        if (!IsSurrogate(c)) return c;
    }
    utext_setNativeIndex_nid_postfix(ut, nativeIndex);
    g = LoadUText(ut, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    if (nativeIndex >= g.chunkNativeStart && g.chunkOffset < g.chunkLength) {
        std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
        if (IsSurrogate(c)) c = utext_current32_nid_postfix(ut);
        return c;
    }
    return Sentinel;
}

std::int32_t APS5_VABI utext_next32_nid_postfix(UText* ut) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    if (g.chunkOffset >= g.chunkLength) {
        if (!CallAccess(ut, g.chunkNativeLimit, true, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
        ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    }
    const std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
    g.chunkOffset++;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    if (!IsLead(c)) return c;
    if (g.chunkOffset >= g.chunkLength) {
        if (!CallAccess(ut, g.chunkNativeLimit, true, __func__)) return c;
        g = LoadUText(ut, __func__);
        ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    }
    const std::int32_t trail = ReadChunkUnit(g, g.chunkOffset, __func__);
    if (!IsTrail(trail)) return c;
    g.chunkOffset++;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    return GetSupplementary(c, trail);
}

std::int32_t APS5_VABI utext_previous32_nid_postfix(UText* ut) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    if (g.chunkOffset <= 0) {
        if (!CallAccess(ut, g.chunkNativeStart, false, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
        ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    }
    g.chunkOffset--;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    const std::int32_t c = ReadChunkUnit(g, g.chunkOffset, __func__);
    if (!IsTrail(c)) return c;
    if (g.chunkOffset <= 0) {
        if (!CallAccess(ut, g.chunkNativeStart, false, __func__)) return c;
        g = LoadUText(ut, __func__);
        ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    }
    const std::int32_t lead = ReadChunkUnit(g, g.chunkOffset - 1, __func__);
    if (!IsLead(lead)) return c;
    g.chunkOffset--;
    WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    return GetSupplementary(lead, c);
}

std::int32_t APS5_VABI utext_next32From_nid_postfix(UText* ut, std::int64_t nativeIndex) {
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    if (nativeIndex < g.chunkNativeStart || nativeIndex >= g.chunkNativeLimit) {
        if (!CallAccess(ut, nativeIndex, true, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
        ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    } else if (nativeIndex - g.chunkNativeStart <= static_cast<std::int64_t>(g.nativeIndexingLimit)) {
        g.chunkOffset = static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    } else {
        g.chunkOffset = CallMapNativeIndexToUTF16(ut, g, resolved, nativeIndex, __func__);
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
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    if (nativeIndex <= g.chunkNativeStart || nativeIndex > g.chunkNativeLimit) {
        if (!CallAccess(ut, nativeIndex, false, __func__)) return Sentinel;
        g = LoadUText(ut, __func__);
        ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
    } else if (nativeIndex - g.chunkNativeStart <= static_cast<std::int64_t>(g.nativeIndexingLimit)) {
        g.chunkOffset = static_cast<std::int32_t>(nativeIndex - g.chunkNativeStart);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
    } else {
        g.chunkOffset = CallMapNativeIndexToUTF16(ut, g, resolved, nativeIndex, __func__);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, chunkOffset), g.chunkOffset, __func__);
        if (g.chunkOffset == 0) {
            if (!CallAccess(ut, nativeIndex, false, __func__)) return Sentinel;
            g = LoadUText(ut, __func__);
            ValidateAndSyncChunkCursor(ut, resolved, g, __func__);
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
    if (!status) return 0;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (resolved.isBuiltin) {
        return BuiltinExtract(ut, g, resolved, nativeStart, nativeLimit, dest, destCapacity, status, __func__);
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
    const ExtractFn extractFn = ValidateCustomCallback(funcs.extract, false, __func__);
    return extractFn(ut, nativeStart, nativeLimit, dest, destCapacity, status);
}

std::int8_t APS5_VABI utext_isWritable_nid_postfix(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (resolved.isBuiltin) {
        return Icu::UTextBackend::IsWritable(resolved.handle.get()) ? 1 : 0;
    }
    if (IsFrozenCustom(ut)) return 0;
    return (g.providerProperties & ProviderWritable) != 0 ? 1 : 0;
}

void APS5_VABI utext_freeze_nid_postfix(UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (resolved.isBuiltin) {
        Icu::UTextBackend::ChunkState state{};
        Icu::UTextBackend::Freeze(resolved.handle.get(), &state);
        WriteField<std::int32_t>(ut, offsetof(GuestUText, providerProperties), state.providerProperties, __func__);
        return;
    }
    MarkFrozenCustom(ut);
    WriteField<std::int32_t>(ut, offsetof(GuestUText, providerProperties), g.providerProperties & ~ProviderWritable, __func__);
}

std::int8_t APS5_VABI utext_hasMetaData_nid_postfix(const UText* ut) {
    const GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (resolved.isBuiltin) {
        return (Icu::UTextBackend::ProviderProperties(resolved.handle.get()) & ProviderHasMetaData) != 0 ? 1 : 0;
    }
    return (g.providerProperties & ProviderHasMetaData) != 0 ? 1 : 0;
}

std::int32_t APS5_VABI utext_replace_nid_postfix(UText* ut, std::int64_t nativeStart, std::int64_t nativeLimit,
                                                 const char16_t* replacementText, std::int32_t replacementLength,
                                                 std::int32_t* status) {
    if (!status) return 0;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (resolved.isBuiltin) {
        return BuiltinReplace(ut, g, resolved, nativeStart, nativeLimit, replacementText, replacementLength, status, __func__);
    }
    if (IsFrozenCustom(ut) || (g.providerProperties & ProviderWritable) == 0) {
        WriteStatus(status, incoming, NoWritePermission, __func__);
        return 0;
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
    const ReplaceFn replaceFn = ValidateCustomCallback(funcs.replace, false, __func__);
    return replaceFn(ut, nativeStart, nativeLimit, replacementText, replacementLength, status);
}

void APS5_VABI utext_copy_nid_postfix(UText* ut, std::int64_t nativeStart, std::int64_t nativeLimit,
                                      std::int64_t destIndex, std::int8_t move, std::int32_t* status) {
    if (!status) return;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    GuestUText g = LoadUText(ut, __func__);
    const ResolvedHandle resolved = ResolveHandle(ut, g, __func__);
    if (resolved.isBuiltin) {
        BuiltinCopy(ut, g, resolved, nativeStart, nativeLimit, destIndex, move, status, __func__);
        return;
    }
    if (IsFrozenCustom(ut) || (g.providerProperties & ProviderWritable) == 0) {
        WriteStatus(status, incoming, NoWritePermission, __func__);
        return;
    }
    const GuestUTextFuncs funcs = LoadFuncs(g, __func__);
    const CopyFn copyFn = ValidateCustomCallback(funcs.copy, false, __func__);
    copyFn(ut, nativeStart, nativeLimit, destIndex, move, status);
}

}
