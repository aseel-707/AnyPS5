#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libSceNpCommon/include/Api.hpp"
#include "prx/libSceUserService/UserService.hpp"
#include "prx/libSceRtc/include/Rtc.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <random>
#include <stdexcept>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include "SceTypes.hpp"
#include "prx/libc/include/MallocManagedSize.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/Pthread/include/Cond.hpp"
#include "prx/libkernel/Pthread/include/Mutex.hpp"
#include "prx/libkernel/Semaphore/include/Semaphore.hpp"

static_assert(sizeof(NpCallout) == 0x28);

static_assert(sizeof(NpCalloutContext) == 0x28);

static_assert(sizeof(NpKernelMemory) == 0x18);

static_assert(sizeof(NpMemoryHeap) == 0x20);

namespace {

constexpr int NP_ERROR_NULL_ARGUMENT = static_cast<int>(0x80550003);
constexpr int NP_ERROR_INVALID_ARGUMENT = static_cast<int>(0x80558009);
constexpr int NP_ERROR_IPC_ALREADY_INITIALIZED = static_cast<int>(0x80559D00);
constexpr int NP_ERROR_IPC_NOT_INITIALIZED = static_cast<int>(0x80559D01);
constexpr int NP_ERROR_ONLINE_ID_MISMATCH = static_cast<int>(0x80550609);
constexpr int NP_ERROR_INVALID_NP_ID = static_cast<int>(0x80550605);
constexpr int RTC_ERROR_INVALID_POINTER = static_cast<int>(0x80B50002);
constexpr std::size_t NP_ID_OPT_OFFSET = 0x14;
constexpr std::size_t NP_ID_PLATFORM_OFFSET = 0x18;
constexpr std::size_t NP_ID_TERMINATOR_FLAG_OFFSET = 0x1C;

struct ErrnoGuard {
    int saved;
    ErrnoGuard() : saved(errno) {}
    ~ErrnoGuard() { errno = saved; }
};

bool CopyIn(void* destination, const void* source, std::size_t size) {
    const ErrnoGuard guard;
    return GuestCopyIn_nid_no_patch(destination, source, size);
}

bool CopyOut(void* destination, const void* source, std::size_t size) {
    const ErrnoGuard guard;
    return GuestCopyOut_nid_no_patch(destination, source, size);
}

bool Writable(void* destination, std::size_t size) {
    const ErrnoGuard guard;
    return GuestWritable_nid_no_patch(destination, size);
}

bool Readable(const void* source, std::size_t size) {
    const ErrnoGuard guard;
    return GuestReadable_nid_no_patch(source, size);
}

template <typename TField, typename TObject>
TField* GuestFieldPtr(TObject* base, std::size_t offset) {
    if (base == nullptr) return nullptr;
    const auto address = reinterpret_cast<std::uintptr_t>(base);
    if (offset > UINTPTR_MAX - address) return nullptr;
    return reinterpret_cast<TField*>(address + offset);
}

template <typename TField, typename TObject>
const TField* GuestFieldPtr(const TObject* base, std::size_t offset) {
    if (base == nullptr) return nullptr;
    const auto address = reinterpret_cast<std::uintptr_t>(base);
    if (offset > UINTPTR_MAX - address) return nullptr;
    return reinterpret_cast<const TField*>(address + offset);
}

template <typename T>
T LoadGuestOrFault(const void* source, const char* function) {
    T local{};
    if (!CopyIn(&local, source, sizeof(local))) GuestFault_nid_no_patch(function);
    return local;
}

void StoreGuestOrFault(void* destination, const void* source, std::size_t bytes, const char* function) {
    if (!CopyOut(destination, source, bytes)) GuestFault_nid_no_patch(function);
}

void RequireGuestReadable(const void* source, std::size_t bytes, const char* function) {
    if (!Readable(source, bytes)) GuestFault_nid_no_patch(function);
}

void RequireGuestWritable(void* destination, std::size_t bytes, const char* function) {
    if (!Writable(destination, bytes)) GuestFault_nid_no_patch(function);
}

std::int32_t AtomicCas32(std::int32_t* target, std::int32_t expected, std::int32_t desired) {
    std::atomic_ref<std::int32_t>(*target).compare_exchange_strong(expected, desired);
    return expected;
}

std::int32_t AtomicInc32(std::int32_t* target) {
    return std::atomic_ref<std::int32_t>(*target).fetch_add(1);
}

std::int32_t AtomicDec32(std::int32_t* target) {
    return std::atomic_ref<std::int32_t>(*target).fetch_sub(1);
}

struct MutexUnlockGuard {
    PthreadMutex* mutex;
    explicit MutexUnlockGuard(PthreadMutex* target) : mutex(target) {}
    ~MutexUnlockGuard() {
        if (mutex != nullptr) sceNpMutexUnlock(mutex);
    }
    void Release() {
        if (mutex != nullptr) {
            sceNpMutexUnlock(mutex);
            mutex = nullptr;
        }
    }
};

bool GuestTextLength(const char* text, std::size_t maximum, std::size_t& length) {
    char chunk[4096]{};
    for (std::size_t offset = 0; offset < maximum;) {
        const auto address = reinterpret_cast<std::uintptr_t>(text) + offset;
        const std::size_t count = std::min(sizeof(chunk) - address % sizeof(chunk), maximum - offset);
        if (!CopyIn(chunk, text + offset, count)) return false;
        if (const void* end = std::memchr(chunk, 0, count)) {
            length = offset + static_cast<std::size_t>(static_cast<const char*>(end) - chunk);
            return true;
        }
        offset += count;
    }
    length = maximum;
    return true;
}

bool CopyGuestStringWithTerminator(char* destination, const char* source, std::size_t length) {
    if (!Writable(destination, length + 1)) return false;
    std::array<char, 512> chunk{};
    std::size_t offset = 0;
    while (offset < length) {
        const std::size_t remaining = length - offset;
        const std::size_t count = std::min(remaining, chunk.size() - 1);
        if (!CopyIn(chunk.data(), source + offset, count)) return false;
        if (count == remaining) {
            chunk[count] = '\0';
            return CopyOut(destination + offset, chunk.data(), count + 1);
        }
        if (!CopyOut(destination + offset, chunk.data(), count)) return false;
        offset += count;
    }
    const char terminator = '\0';
    return CopyOut(destination, &terminator, 1);
}

char* DuplicateGuestText(NpAllocatorEx* allocator, const char* text, std::size_t length) {
    auto* copy = static_cast<char*>(_sceNpAllocatorExMalloc(allocator, length + 1));
    if (copy == nullptr) return nullptr;
    if (!CopyGuestStringWithTerminator(copy, text, length)) {
        _sceNpAllocatorExFree(allocator, copy);
        return nullptr;
    }
    return copy;
}

std::uint32_t NpIdWord(const std::uint8_t* npId, std::size_t offset) {
    std::uint32_t value;
    std::memcpy(&value, npId + offset, sizeof(value));
    return value;
}
constexpr std::size_t NP_ONLINE_ID_MAX = 16;
constexpr std::size_t NP_ONLINE_ID_MIN = 3;
constexpr int NP_ERROR_INVALID_ARGUMENT_UTIL = static_cast<int>(0x80550601);
constexpr std::size_t NP_LANGUAGE_CODE_SIZE = 6;
constexpr std::size_t NP_LANGUAGE_CODE2_SIZE = 0x24;

struct NpLanguageCodes {
    const char* code;
    const char* tag;
};

constexpr NpLanguageCodes NP_LANGUAGE_CODES[] {
    {"ja", "ja-JP"}, {"en", "en-US"}, {"fr", "fr-FR"}, {"es", "es-ES"}, {"de", "de-DE"}, {"it", "it-IT"},
    {"nl", "nl-NL"}, {"pt", "pt-PT"}, {"ru", "ru-RU"}, {"ko", "ko-KR"}, {"zh-TW", "zh-Hant"}, {"zh-CN", "zh-Hans"},
    {"fi", "fi-FI"}, {"sv", "sv-SE"}, {"da", "da-DK"}, {"no", "no-NO"}, {"pl", "pl-PL"}, {"pt-BR", "pt-BR"},
    {"en-GB", "en-GB"}, {"tr", "tr-TR"}, {"es-MX", "es-419"}, {"ar", "ar-AE"}, {"fr-CA", "fr-CA"}, {"cs", "cs-CZ"},
    {"hu", "hu-HU"}, {"el", "el-GR"}, {"ro", "ro-RO"}, {"th", "th-TH"}, {"vi", "vi-VN"}, {"id", "id-ID"},
    {"uk", "uk-UA"},
};

const NpLanguageCodes* FindLanguageCodes(int language) {
    if (language < 0 || static_cast<std::size_t>(language) >= std::size(NP_LANGUAGE_CODES)) return nullptr;
    return &NP_LANGUAGE_CODES[language];
}

void CopyText(char* out, const char* text, std::size_t size) {
    std::strncpy(out, text, size - 1);
    out[size - 1] = '\0';
}

std::atomic<std::uint32_t> g_debugIds {0};

constexpr int NP_UTIL_ERROR_BUFFER_TOO_SMALL = static_cast<int>(0x80550602);
constexpr int NP_UTIL_ERROR_OUT_OF_RANGE = static_cast<int>(0x8055060A);
constexpr std::size_t NP_TITLE_ID_SIZE = 13;
constexpr std::uint8_t NP_TITLE_ID_INDEX_MAX = 99;
constexpr std::size_t NP_DUMP_LINE_BYTES = 16;

bool IsAsciiLetter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool IsOnlineIdText(const char* text) {
    const std::size_t length = std::strlen(text);
    if (length < NP_ONLINE_ID_MIN || length > NP_ONLINE_ID_MAX || !IsAsciiLetter(text[0])) return false;
    return std::all_of(text + 1, text + length, [](char c) {
        return IsAsciiLetter(c) || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

constexpr int NP_ERROR_BUFFER_TOO_SMALL = static_cast<int>(0x80558008);

int ReadClock(RtcTick* time, int result) {
    if (result >= 0) return 0;
    const RtcTick zero{};
    CopyOut(time, &zero, sizeof(zero));
    return result;
}

void RequireTimeAdd(int result, const char* function) {
    if (result < 0) throw std::invalid_argument(std::string(function) + ": the tick is out of range");
}

std::uint64_t LoadTick(const RtcTick* value, const char* function) {
    return LoadGuestOrFault<RtcTick>(value, function).tick;
}

constexpr int NP_ERROR_TITLE_ID_INVALID = static_cast<int>(0x80559E11);
constexpr int NP_ERROR_TITLE_ID_BUFFER_TOO_SMALL = static_cast<int>(0x80559E0D);
constexpr std::size_t NP_TITLE_ID_CODE_LENGTH = 9;
constexpr std::size_t NP_TITLE_ID_LENGTH = 12;

void* const NpRefObjectVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np9RefObjectD1Ev), reinterpret_cast<void*>(&_ZN3sce2np9RefObjectD0Ev),
};

void* const NpTitleIdVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np9NpTitleIdD1Ev), reinterpret_cast<void*>(&_ZN3sce2np9NpTitleIdD0Ev),
};

bool SameTitleId(const char* lhs, const char* rhs) {
    return std::strncmp(lhs, rhs, NP_TITLE_ID_LENGTH) == 0;
}

void StoreObjectBytes(void* destination, const void* source, std::size_t bytes, const char* function) {
    StoreGuestOrFault(destination, source, bytes, function);
}

NpTitleId LoadTitleId(const NpTitleId* value, const char* function) {
    return LoadGuestOrFault<NpTitleId>(value, function);
}

bool IsTitleIdLetter(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool IsTitleIdDigit(char c) {
    return c >= '0' && c <= '9';
}

constexpr std::size_t NP_TITLE_SECRET_SIZE = sizeof(NpTitleSecret);

void* const NpTitleSecretVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np13NpTitleSecretD1Ev), reinterpret_cast<void*>(&_ZN3sce2np13NpTitleSecretD0Ev),
};

bool SameTitleSecret(const NpTitleSecret* lhs, const void* rhs) {
    return std::memcmp(lhs->data, rhs, NP_TITLE_SECRET_SIZE) == 0;
}

NpTitleSecret LoadSecret(const void* value, const char* function) {
    return LoadGuestOrFault<NpTitleSecret>(value, function);
}

int OnlyFailure(int result) {
    return result < 0 ? result : 0;
}

int StoreTitleId(NpTitleIdObject* out, const char* text, std::size_t length, std::size_t expected, const char* function) {
    if (length != expected) return NP_ERROR_TITLE_ID_INVALID;
    char localText[NP_TITLE_ID_LENGTH]{};
    if (!CopyIn(localText, text, length)) return NP_ERROR_INVALID_ARGUMENT;
    if (!std::all_of(localText, localText + 4, IsTitleIdLetter) ||
        !std::all_of(localText + 4, localText + NP_TITLE_ID_CODE_LENGTH, IsTitleIdDigit)) {
        return NP_ERROR_TITLE_ID_INVALID;
    }
    if (expected == NP_TITLE_ID_LENGTH &&
        (localText[9] != '_' || !IsTitleIdDigit(localText[10]) || !IsTitleIdDigit(localText[11]))) {
        return NP_ERROR_TITLE_ID_INVALID;
    }
    NpTitleId value{};
    std::memcpy(value.data, localText, NP_TITLE_ID_CODE_LENGTH);
    std::memcpy(value.data + NP_TITLE_ID_CODE_LENGTH, "_00", 3);
    StoreObjectBytes(GuestFieldPtr<NpTitleId>(out, offsetof(NpTitleIdObject, titleId)), &value, sizeof(value), function);
    return 0;
}

void* const NpCommIdVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np8NpCommIdD1Ev), reinterpret_cast<void*>(&_ZN3sce2np8NpCommIdD0Ev),
};

bool IsCommIdText(const char* text) {
    return std::all_of(text, text + 4, IsTitleIdLetter) && std::all_of(text + 4, text + NP_TITLE_ID_CODE_LENGTH, IsTitleIdDigit) &&
        text[9] == '_' && IsTitleIdDigit(text[10]) && IsTitleIdDigit(text[11]);
}

bool SameCommId(const NpCommunicationId& lhs, const NpCommunicationId& rhs) {
    return std::strncmp(lhs.data, rhs.data, sizeof(lhs.data)) == 0 && lhs.num == rhs.num;
}

NpCommunicationId LoadCommId(const NpCommunicationId* value, const char* function) {
    return LoadGuestOrFault<NpCommunicationId>(value, function);
}
constexpr std::size_t NP_SDK_VERSION_SIZE = 8;
constexpr std::size_t NP_RFC3339_BUFFER_MIN = 0x80;
constexpr std::size_t NP_USER_ID_LIST_SIZE = 20;
constexpr int USER_ID_INVALID = -1;
constexpr KernelClockid NP_SYSTEM_CLOCK = 4;

static_assert(sizeof(SceKernelSystemSwVersion) == 0x28);

template <typename T>
void WriteOptionalGuest(T* output, T value) {
    if (output == nullptr) return;
    CopyOut(output, &value, sizeof(value));
}

std::uint32_t SystemVersion() {
    SceKernelSystemSwVersion version {};
    version.size = sizeof(version);
    sceKernelGetSystemSwVersion_nid_postfix(&version);

    return version.version;
}

int BcdPair(std::uint32_t value, int shift) {
    return static_cast<int>((value >> (shift + 4)) & 0xF) * 10 + static_cast<int>((value >> shift) & 0xF);
}

constexpr int NP_ERROR_OUT_OF_MEMORY = static_cast<int>(0x80550005);
constexpr int NP_ERROR_NULL_OBJECT = static_cast<int>(0x80558005);
constexpr int NP_ERROR_HEAP_CREATE = static_cast<int>(0x8055800A);
constexpr std::uint64_t NP_KERNEL_MEMORY_ALIGNMENT = 0x4000;
constexpr int NP_KERNEL_MEMORY_PROTECTION = 3;
constexpr std::size_t NP_GLOBAL_HEAP_SIZE = 0x80000;
constexpr char NP_GLOBAL_HEAP_NAME[] = "NpCommonGlobalHeap";
constexpr std::size_t NP_IPC_CLIENT_HEAP_SIZE = 0x10000;
constexpr char NP_IPC_CLIENT_HEAP_NAME[] = "NpCommonIpcClientHeap";

void* APS5_VABI HeapAllocate(std::size_t size, void* context) {
    const auto heap = LoadGuestOrFault<NpHeap>(context, __func__);
    return heap.mspace != nullptr ? sceLibcMspaceMalloc_nid_postfix(heap.mspace, size) : nullptr;
}

void* APS5_VABI HeapReallocate(void* pointer, std::size_t size, void* context) {
    const auto heap = LoadGuestOrFault<NpHeap>(context, __func__);
    return heap.mspace != nullptr ? sceLibcMspaceRealloc_nid_postfix(heap.mspace, pointer, size) : nullptr;
}

void APS5_VABI HeapRelease(void* pointer, void* context) {
    const auto heap = LoadGuestOrFault<NpHeap>(context, __func__);
    if (heap.mspace != nullptr && pointer != nullptr) sceLibcMspaceFree_nid_postfix(heap.mspace, pointer);
}

void* APS5_VABI MemoryHeapAllocate(std::size_t size, void* context) {
    return HeapAllocate(size, GuestFieldPtr<NpHeap>(static_cast<NpMemoryHeap*>(context), offsetof(NpMemoryHeap, heap)));
}

void* APS5_VABI MemoryHeapReallocate(void* pointer, std::size_t size, void* context) {
    return HeapReallocate(pointer, size, GuestFieldPtr<NpHeap>(static_cast<NpMemoryHeap*>(context), offsetof(NpMemoryHeap, heap)));
}

void APS5_VABI MemoryHeapRelease(void* pointer, void* context) {
    HeapRelease(pointer, GuestFieldPtr<NpHeap>(static_cast<NpMemoryHeap*>(context), offsetof(NpMemoryHeap, heap)));
}

std::uint64_t AlignKernelMemory(std::uint64_t size) {
    const std::uint64_t remainder = size & (NP_KERNEL_MEMORY_ALIGNMENT - 1);
    return remainder == 0 ? size : size + NP_KERNEL_MEMORY_ALIGNMENT - remainder;
}

struct LiveKernelMapping {
    const NpKernelMemory* descriptor = nullptr;
    std::uint64_t size = 0;
};

struct StaleKernelDescriptor {
    void* address = nullptr;
    std::uint64_t size = 0;
};

constexpr std::size_t NP_MAX_STALE_DESCRIPTORS = 1024;

std::mutex g_liveKernelMappingsMutex;
std::unordered_map<void*, LiveKernelMapping> g_liveKernelMappings;
std::unordered_map<const NpKernelMemory*, StaleKernelDescriptor> g_staleKernelDescriptors;

void RecordStaleKernelDescriptorLocked(const NpKernelMemory* descriptor, void* address, std::uint64_t size) {
    if (descriptor == nullptr) return;
    if (g_staleKernelDescriptors.size() >= NP_MAX_STALE_DESCRIPTORS &&
        g_staleKernelDescriptors.find(descriptor) == g_staleKernelDescriptors.end()) {
        g_staleKernelDescriptors.erase(g_staleKernelDescriptors.begin());
    }
    g_staleKernelDescriptors[descriptor] = {address, size};
}

void TrackLiveKernelMapping(const NpKernelMemory* descriptor, void* address, std::uint64_t size) {
    if (address == nullptr) return;
    std::lock_guard lock(g_liveKernelMappingsMutex);
    g_staleKernelDescriptors.erase(descriptor);
    g_liveKernelMappings[address] = {descriptor, size};
}

bool ConsumeLiveKernelMapping(const NpKernelMemory* descriptor, void* address, std::uint64_t size) {
    if (address == nullptr) return false;
    std::lock_guard lock(g_liveKernelMappingsMutex);
    const auto it = g_liveKernelMappings.find(address);
    if (it == g_liveKernelMappings.end() || it->second.size != size) return false;
    if (it->second.descriptor != descriptor) {
        const auto staleIt = g_staleKernelDescriptors.find(descriptor);
        if (staleIt != g_staleKernelDescriptors.end() &&
            staleIt->second.address == address &&
            staleIt->second.size == size) {
            return false;
        }
    }
    const NpKernelMemory* originalDescriptor = it->second.descriptor;
    g_liveKernelMappings.erase(it);
    RecordStaleKernelDescriptorLocked(descriptor, address, size);
    if (originalDescriptor != descriptor) RecordStaleKernelDescriptorLocked(originalDescriptor, address, size);
    return true;
}

void RollbackLiveKernelMapping(const NpKernelMemory* descriptor, void* address, std::uint64_t size) {
    if (address == nullptr) return;
    {
        std::lock_guard lock(g_liveKernelMappingsMutex);
        const auto it = g_liveKernelMappings.find(address);
        if (it != g_liveKernelMappings.end() && it->second.descriptor == descriptor && it->second.size == size) {
            g_liveKernelMappings.erase(it);
        }
    }
    sceKernelMunmap(reinterpret_cast<std::uint64_t>(address), size);
}

struct KernelMappingRollbackGuard {
    const NpKernelMemory* descriptor = nullptr;
    void* address = nullptr;
    std::uint64_t size = 0;
    bool active = true;

    void Release() {
        active = false;
    }

    ~KernelMappingRollbackGuard() {
        if (!active || address == nullptr) return;
        RollbackLiveKernelMapping(descriptor, address, size);
    }
};

void UnmapKernelMemory(const NpKernelMemory* descriptor, void* address, std::uint64_t size) {
    if (ConsumeLiveKernelMapping(descriptor, address, size)) {
        sceKernelMunmap(reinterpret_cast<std::uint64_t>(address), size);
    }
}

int MapKernelMemory(NpKernelMemory* memory, std::uint64_t size, const char* name, void** mappedAddress = nullptr) {
    RequireGuestWritable(memory, sizeof(*memory), __func__);
    auto local = LoadGuestOrFault<NpKernelMemory>(memory, __func__);
    local.size = size;
    local.reserved = 0;
    const int result = sceKernelMapNamedFlexibleMemory(&local.address, size, NP_KERNEL_MEMORY_PROTECTION, 0, name);
    if (result < 0) return result;
    KernelMappingRollbackGuard rollback{memory, local.address, local.size};
    TrackLiveKernelMapping(memory, local.address, local.size);
    StoreGuestOrFault(memory, &local, sizeof(local), __func__);
    rollback.Release();
    if (mappedAddress != nullptr) *mappedAddress = local.address;
    return result;
}

void UnmapKernelMemory(NpKernelMemory* memory) {
    auto local = LoadGuestOrFault<NpKernelMemory>(memory, __func__);
    RequireGuestWritable(memory, sizeof(*memory), __func__);
    UnmapKernelMemory(memory, local.address, local.size);
    local.address = nullptr;
    StoreGuestOrFault(memory, &local, sizeof(local), __func__);
}

std::mutex g_liveHeapArenasMutex;
std::unordered_map<void*, const NpHeap*> g_liveHeapArenas;
std::unordered_map<const NpHeap*, void*> g_staleHeapDescriptors;

void RecordStaleHeapDescriptorLocked(const NpHeap* descriptor, void* mspace) {
    if (descriptor == nullptr) return;
    if (g_staleHeapDescriptors.size() >= NP_MAX_STALE_DESCRIPTORS &&
        g_staleHeapDescriptors.find(descriptor) == g_staleHeapDescriptors.end()) {
        g_staleHeapDescriptors.erase(g_staleHeapDescriptors.begin());
    }
    g_staleHeapDescriptors[descriptor] = mspace;
}

void TrackLiveHeapArena(const NpHeap* descriptor, void* mspace) {
    if (mspace == nullptr) return;
    std::lock_guard lock(g_liveHeapArenasMutex);
    g_staleHeapDescriptors.erase(descriptor);
    g_liveHeapArenas[mspace] = descriptor;
}

bool ConsumeLiveHeapArena(const NpHeap* descriptor, void* mspace) {
    if (mspace == nullptr) return false;
    std::lock_guard lock(g_liveHeapArenasMutex);
    const auto it = g_liveHeapArenas.find(mspace);
    if (it == g_liveHeapArenas.end()) return false;
    if (it->second != descriptor) {
        const auto staleIt = g_staleHeapDescriptors.find(descriptor);
        if (staleIt != g_staleHeapDescriptors.end() && staleIt->second == mspace) return false;
    }
    const NpHeap* originalDescriptor = it->second;
    g_liveHeapArenas.erase(it);
    RecordStaleHeapDescriptorLocked(descriptor, mspace);
    if (originalDescriptor != descriptor) RecordStaleHeapDescriptorLocked(originalDescriptor, mspace);
    return true;
}

void RollbackLiveHeapArena(const NpHeap* descriptor, void* mspace) {
    if (mspace == nullptr) return;
    {
        std::lock_guard lock(g_liveHeapArenasMutex);
        const auto it = g_liveHeapArenas.find(mspace);
        if (it != g_liveHeapArenas.end() && it->second == descriptor) g_liveHeapArenas.erase(it);
    }
    sceLibcMspaceDestroy_nid_postfix(mspace);
}

struct HeapRollbackGuard {
    const NpHeap* descriptor = nullptr;
    void* mspace = nullptr;
    bool active = true;

    void Release() {
        active = false;
    }

    ~HeapRollbackGuard() {
        if (!active || mspace == nullptr) return;
        RollbackLiveHeapArena(descriptor, mspace);
    }
};

int InitHeap(NpHeap* heap, void* base, std::size_t size, const char* name) {
    RequireGuestWritable(heap, sizeof(*heap), __func__);
    NpHeap local{};
    local.mspace = sceLibcMspaceCreate_nid_postfix(name, base, size, 0);
    HeapRollbackGuard rollback{heap, local.mspace};
    if (local.mspace != nullptr) TrackLiveHeapArena(heap, local.mspace);
    StoreGuestOrFault(heap, &local, sizeof(local), __func__);
    rollback.Release();
    return local.mspace != nullptr ? 0 : NP_ERROR_HEAP_CREATE;
}

void DestroyHeap(NpHeap* heap) {
    auto local = LoadGuestOrFault<NpHeap>(heap, __func__);
    if (local.mspace == nullptr) return;
    RequireGuestWritable(heap, sizeof(*heap), __func__);
    if (ConsumeLiveHeapArena(heap, local.mspace)) {
        sceLibcMspaceDestroy_nid_postfix(local.mspace);
    }
    local.mspace = nullptr;
    StoreGuestOrFault(heap, &local, sizeof(local), __func__);
}

int InitMemoryHeap(NpMemoryHeap* heap, std::uint64_t size, const char* name) {
    if (heap == nullptr) return NP_ERROR_NULL_OBJECT;
    RequireGuestWritable(heap, sizeof(*heap), __func__);
    auto* memoryPtr = GuestFieldPtr<NpKernelMemory>(heap, offsetof(NpMemoryHeap, memory));
    auto* heapPtr = GuestFieldPtr<NpHeap>(heap, offsetof(NpMemoryHeap, heap));
    const std::uint64_t alignedSize = AlignKernelMemory(size);
    void* mapped = nullptr;
    int result = MapKernelMemory(memoryPtr, alignedSize, name, &mapped);
    if (result < 0) return result;
    try {
        result = InitHeap(heapPtr, mapped, alignedSize, name);
    } catch (...) {
        UnmapKernelMemory(memoryPtr, mapped, alignedSize);
        const NpMemoryHeap empty{};
        CopyOut(heap, &empty, sizeof(empty));
        throw;
    }
    if (result >= 0) return result;
    UnmapKernelMemory(memoryPtr);
    const NpMemoryHeap empty{};
    StoreGuestOrFault(heap, &empty, sizeof(empty), __func__);
    return result;
}

void DestroyMemoryHeap(NpMemoryHeap* heap) {
    DestroyHeap(GuestFieldPtr<NpHeap>(heap, offsetof(NpMemoryHeap, heap)));
    UnmapKernelMemory(GuestFieldPtr<NpKernelMemory>(heap, offsetof(NpMemoryHeap, memory)));
}

NpAllocator MemoryHeapAllocator(NpMemoryHeap* heap) {
    return {MemoryHeapAllocate, MemoryHeapReallocate, MemoryHeapRelease, heap};
}

constexpr std::size_t NP_OBJECT_HEADER_SIZE = 16;

constexpr int NP_ERROR_OBJECT_ALREADY_INITIALIZED = static_cast<int>(0x80559E03);
constexpr std::int32_t NP_SEMAPHORE_CREATED = 1;
constexpr std::int32_t NP_SEMAPHORE_OPENED = 2;

void* const NpSemaphoreVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np9SemaphoreD1Ev), reinterpret_cast<void*>(&_ZN3sce2np9SemaphoreD0Ev),
};

void RequireSemaphoreInit(const NpSemaphoreObject* self) {
    if (self->state == 0) sceNpPanic();
}

void ReleaseSemaphore(NpSemaphoreObject* self) {
    if (self->state == NP_SEMAPHORE_OPENED) NotImplemented_nid_no_patch("sce::np::Semaphore: closing an opened semaphore (sceKernelCloseSema)");
    else if (self->state == NP_SEMAPHORE_CREATED) sceNpDeleteSema(self->sema);
}


void* const NpMutexVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np5MutexD1Ev), reinterpret_cast<void*>(&_ZN3sce2np5MutexD0Ev),
};

void* const NpCondVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np4CondD1Ev), reinterpret_cast<void*>(&_ZN3sce2np4CondD0Ev),
};

void RequireMutexInit(const NpMutexObject* self, const char* function) {
    if (!self->isInit) throw std::invalid_argument(std::string(function) + ": the mutex is not initialized");
}

void RequireMutexResult(int result, const char* function) {
    if (result != 0) throw std::runtime_error(std::string(function) + ": the kernel mutex call failed");
}

constexpr int NP_ERROR_STREAM_BUFFER_TOO_SMALL = static_cast<int>(0x80559E0D);
constexpr std::size_t NP_MEMORY_STREAM_SIZE = 0x20;

void* const NpMemoryStreamReaderVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np18MemoryStreamReaderD1Ev), reinterpret_cast<void*>(&_ZN3sce2np18MemoryStreamReaderD0Ev),
    reinterpret_cast<void*>(&_ZN3sce2np18MemoryStreamReader4ReadEPNS0_6HandleEPvmPm),
};

void* const NpMemoryStreamWriterVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np18MemoryStreamWriterD1Ev), reinterpret_cast<void*>(&_ZN3sce2np18MemoryStreamWriterD0Ev),
    reinterpret_cast<void*>(&_ZN3sce2np18MemoryStreamWriter5WriteEPNS0_6HandleEPKvmPm),
};
constexpr int NP_ERROR_STREAM_SHORT = static_cast<int>(0x80559E10);
constexpr std::size_t NP_STREAM_CHUNK = 0x100;

bool CopyGuestToGuest(void* destination, const void* source, std::size_t size) {
    if (!Readable(source, size) || !Writable(destination, size)) return false;
    std::array<std::uint8_t, 4096> chunk{};
    for (std::size_t offset = 0; offset < size; offset += chunk.size()) {
        const std::size_t count = std::min(chunk.size(), size - offset);
        if (!CopyIn(chunk.data(), static_cast<const std::uint8_t*>(source) + offset, count) ||
            !CopyOut(static_cast<std::uint8_t*>(destination) + offset, chunk.data(), count)) {
            return false;
        }
    }
    return true;
}

bool VirtualFunction(const void* self, void*& function) {
    constexpr std::uintptr_t entryOffset = 2 * sizeof(void*);
    std::uintptr_t vtable = 0;
    if (!CopyIn(&vtable, self, sizeof(vtable)) || vtable > UINTPTR_MAX - entryOffset) return false;
    const auto* entry = reinterpret_cast<const void*>(vtable + entryOffset);
    return Readable(entry, sizeof(function)) && CopyIn(&function, entry, sizeof(function));
}

int StreamRead(NpStreamReader* self, void* handle, void* out, std::size_t size, std::size_t* read) {
    using Read = int(APS5_VABI*)(NpStreamReader*, void*, void*, std::size_t, std::size_t*);
    void* function = nullptr;
    if (!VirtualFunction(self, function)) return NP_ERROR_INVALID_ARGUMENT;
    return reinterpret_cast<Read>(function)(self, handle, out, size, read);
}

int StreamWrite(NpStreamWriter* self, void* handle, const void* data, std::size_t size, std::size_t* written) {
    using Write = int(APS5_VABI*)(NpStreamWriter*, void*, const void*, std::size_t, std::size_t*);
    void* function = nullptr;
    if (!VirtualFunction(self, function)) return NP_ERROR_INVALID_ARGUMENT;
    return reinterpret_cast<Write>(function)(self, handle, data, size, written);
}

int StreamNotify(NpStreamCtx* ctx, const void* data, std::size_t size) {
    using Notify = int(APS5_VABI*)(NpStreamCtx*, const void*, std::size_t);
    if (ctx == nullptr) return 0;
    void* function = nullptr;
    if (!VirtualFunction(ctx, function)) return NP_ERROR_INVALID_ARGUMENT;
    return reinterpret_cast<Notify>(function)(ctx, data, size);
}

int ReadAll(NpStreamReader* self, void* handle, NpStreamCtx* ctx, void* out, std::size_t size, std::size_t* read) {
    if (!Writable(read, sizeof(*read))) return NP_ERROR_INVALID_ARGUMENT;
    auto* cursor = static_cast<std::uint8_t*>(out);
    std::size_t got = 0;
    std::size_t total = 0;
    for (std::size_t remaining = size; remaining != 0; remaining = size - total) {
        int result = StreamRead(self, handle, cursor, remaining, &got);
        if (result < 0) return result;
        result = StreamNotify(ctx, cursor, got);
        if (result < 0) return result;
        if (remaining < got) sceNpPanic();
        if (got == 0) {
            if (!CopyOut(read, &total, sizeof(total))) return NP_ERROR_INVALID_ARGUMENT;
            return 0;
        }
        total += got;
        cursor += got;
    }
    std::uint8_t probe = 0;
    int result = StreamRead(self, handle, &probe, 1, &got);
    if (result < 0) return result;
    result = StreamNotify(ctx, &probe, got);
    if (result < 0) return result;
    if (got != 0) return NP_ERROR_STREAM_BUFFER_TOO_SMALL;
    if (!CopyOut(read, &size, sizeof(size))) return NP_ERROR_INVALID_ARGUMENT;
    return 0;
}

int SkipAll(NpStreamReader* self, void* handle, NpStreamCtx* ctx, std::int64_t* skipped) {
    if (skipped != nullptr && (!Readable(skipped, sizeof(*skipped)) || !Writable(skipped, sizeof(*skipped)))) {
        return NP_ERROR_INVALID_ARGUMENT;
    }
    std::uint8_t buffer[NP_STREAM_CHUNK]{};
    while (true) {
        std::size_t got = 0;
        int result = StreamRead(self, handle, buffer, sizeof(buffer), &got);
        if (result >= 0 && got > sizeof(buffer)) return NP_ERROR_STREAM_BUFFER_TOO_SMALL;
        if (result >= 0) result = StreamNotify(ctx, buffer, got);
        if (skipped != nullptr) {
            std::int64_t currentSkipped = 0;
            if (!CopyIn(&currentSkipped, skipped, sizeof(currentSkipped))) return NP_ERROR_INVALID_ARGUMENT;
            currentSkipped += static_cast<std::int64_t>(got);
            if (!CopyOut(skipped, &currentSkipped, sizeof(currentSkipped))) return NP_ERROR_INVALID_ARGUMENT;
        }
        if (result < 0) return result;
        if (got == 0) return 0;
    }
}

int ReadData(NpStreamReader* self, void* handle, NpStreamCtx* ctx, void* out, std::size_t size, std::size_t* read) {
    if (read != nullptr && !Writable(read, sizeof(*read))) return NP_ERROR_INVALID_ARGUMENT;
    auto* bytes = static_cast<std::uint8_t*>(out);
    std::size_t total = 0;
    std::size_t got = 0;
    int result = 0;
    do {
        result = StreamRead(self, handle, bytes + total, size - total, &got);
        if (result >= 0 && got > size - total) result = NP_ERROR_STREAM_BUFFER_TOO_SMALL;
        if (result >= 0) result = StreamNotify(ctx, bytes + total, got);
        if (result < 0) break;
        total += got;
    } while (got != 0 && total != size);
    if (result >= 0) result = total == size ? 0 : NP_ERROR_STREAM_SHORT;
    if (read != nullptr && !CopyOut(read, &total, sizeof(total))) return NP_ERROR_INVALID_ARGUMENT;
    return result;
}

int SkipData(NpStreamReader* self, void* handle, NpStreamCtx* ctx, std::int64_t size, std::int64_t* skipped) {
    if (size < 1) return 0;
    if (skipped != nullptr && (!Readable(skipped, sizeof(*skipped)) || !Writable(skipped, sizeof(*skipped)))) {
        return NP_ERROR_INVALID_ARGUMENT;
    }
    std::uint8_t buffer[NP_STREAM_CHUNK]{};
    int result = 0;
    while (size >= 1) {
        std::size_t done = 0;
        result = ReadData(self, handle, ctx, buffer, std::min(static_cast<std::size_t>(size), sizeof(buffer)), &done);
        if (skipped != nullptr) {
            std::int64_t currentSkipped = 0;
            if (!CopyIn(&currentSkipped, skipped, sizeof(currentSkipped))) return NP_ERROR_INVALID_ARGUMENT;
            currentSkipped += static_cast<std::int64_t>(done);
            if (!CopyOut(skipped, &currentSkipped, sizeof(currentSkipped))) return NP_ERROR_INVALID_ARGUMENT;
        }
        size -= static_cast<std::int64_t>(done);
        if (result < 0) return result;
    }
    return 0;
}

int WriteFilledData(NpStreamWriter* self, void* handle, NpStreamCtx* ctx, char fill, std::int64_t size) {
    std::uint8_t buffer[NP_STREAM_CHUNK]{};
    std::memset(buffer, static_cast<std::uint8_t>(fill), sizeof(buffer));
    while (size > 0) {
        std::size_t written = 0;
        const std::size_t chunk = std::min(static_cast<std::size_t>(size), sizeof(buffer));
        int result = StreamWrite(self, handle, buffer, chunk, &written);
        if (result < 0) return result;
        if (written > chunk) return NP_ERROR_STREAM_BUFFER_TOO_SMALL;
        result = StreamNotify(ctx, buffer, written);
        if (result < 0) return result;
        size -= static_cast<std::int64_t>(written);
    }
    return 0;
}

int WriteData(NpStreamWriter* self, void* handle, NpStreamCtx* ctx, const void* data, std::size_t size, std::size_t* written) {
    if (written != nullptr && !Writable(written, sizeof(*written))) return NP_ERROR_INVALID_ARGUMENT;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::size_t total = 0;
    std::size_t got = 0;
    int result = 0;
    while (total < size) {
        result = StreamWrite(self, handle, bytes + total, size - total, &got);
        if (result >= 0 && got > size - total) result = NP_ERROR_STREAM_BUFFER_TOO_SMALL;
        if (result >= 0) result = StreamNotify(ctx, bytes + total, got);
        if (result < 0) break;
        total += got;
    }
    if (result >= 0) result = 0;
    if (written != nullptr && !CopyOut(written, &total, sizeof(total))) return NP_ERROR_INVALID_ARGUMENT;
    return result;
}

constexpr std::int32_t NP_EVENT_FLAG_CREATED = 1;
constexpr std::int32_t NP_EVENT_FLAG_OPENED = 2;

void* const NpEventFlagVtable[] = {
    nullptr, nullptr,
    reinterpret_cast<void*>(&_ZN3sce2np9EventFlagD1Ev), reinterpret_cast<void*>(&_ZN3sce2np9EventFlagD0Ev),
};

void RequireEventFlagInit(const NpEventFlagObject* self, const char* message) {
    if (self->state == 0) throw std::invalid_argument(message);
}

NpAllocator GuestAllocator(const void* allocator, const char* function) {
    return LoadGuestOrFault<NpAllocator>(allocator, function);
}

void* AllocateObject(std::size_t size, NpAllocator* allocator) {
    constexpr const char* Function = "sce::np::Object::operator new";
    const NpAllocator callbacks = GuestAllocator(allocator, Function);
    if (callbacks.allocate == nullptr) GuestFault_nid_no_patch(Function);
    auto* header = static_cast<std::uint8_t*>(callbacks.allocate(size + NP_OBJECT_HEADER_SIZE, callbacks.context));
    if (header == nullptr) return nullptr;
    if (!CopyOut(header, &allocator, sizeof(allocator))) {
        if (callbacks.release != nullptr) callbacks.release(header, callbacks.context);
        GuestFault_nid_no_patch(Function);
    }
    return header + NP_OBJECT_HEADER_SIZE;
}

void ReleaseObject(void* object) {
    constexpr const char* Function = "sce::np::Object::operator delete";
    if (object == nullptr) return;
    const auto address = reinterpret_cast<std::uintptr_t>(object);
    if (address < NP_OBJECT_HEADER_SIZE) GuestFault_nid_no_patch(Function);
    auto* header = reinterpret_cast<std::uint8_t*>(address - NP_OBJECT_HEADER_SIZE);
    NpAllocator* allocator = nullptr;
    if (!CopyIn(&allocator, header, sizeof(allocator))) GuestFault_nid_no_patch(Function);
    const NpAllocator callbacks = GuestAllocator(allocator, Function);
    if (callbacks.release == nullptr) GuestFault_nid_no_patch(Function);
    callbacks.release(header, callbacks.context);
}

constexpr int NP_ERROR_NOT_INITIALIZED = static_cast<int>(0x80558001);
constexpr int NP_ERROR_ALREADY_INITIALIZED = static_cast<int>(0x80558002);
constexpr int NP_ERROR_ALREADY_QUEUED = static_cast<int>(0x80558006);
constexpr std::uint64_t NP_CALLOUT_MAX_WAIT = 0xFFFFFFFF;

std::mutex g_randomMutex;
std::mt19937 g_random {std::random_device {}()};

NpMemoryHeap g_globalHeap {};
NpAllocator g_globalAllocator {};
NpAllocatorEx g_globalAllocatorEx {};
int g_archReferences = 0;
std::mutex g_archMutex;
std::mutex g_ipcClientMutex;
bool g_ipcClientInitialized = false;
NpMemoryHeap g_ipcClientHeap {};

constexpr int KERNEL_ERROR_EBUSY = static_cast<int>(0x80020010);
constexpr int KERNEL_ERROR_ETIMEDOUT = static_cast<int>(0x8002003C);
constexpr int KERNEL_ERROR_ECANCELED = static_cast<int>(0x80020055);
constexpr int NP_ERROR_TIMEOUT = static_cast<int>(0x8055800B);
constexpr int NP_ERROR_EVENT_FLAG_BUSY = static_cast<int>(0x8055800C);
constexpr int NP_ERROR_CANCELED = static_cast<int>(0x80558010);
constexpr int NP_ERROR_SEMA_BUSY = static_cast<int>(0x8055800D);
constexpr int NP_ERROR_MUTEX_BUSY = static_cast<int>(0x8055800F);
constexpr std::uint32_t NP_MUTEX_FLAG_RECURSIVE = 1;
constexpr int PTHREAD_MUTEX_TYPE_RECURSIVE = 2;
constexpr std::uint32_t NP_SEMA_FLAG_PRIORITY = 1;
constexpr std::uint32_t KERNEL_SEMA_ATTR_FIFO = 1;
constexpr std::uint32_t KERNEL_SEMA_ATTR_PRIORITY_SHIFT = 8;
constexpr int NP_THREAD_EXPLICIT_SCHED = 0;
constexpr int NP_THREAD_SCHED_POLICY = 1;

int NpResult(int result) {
    return result < 0 ? result : 0;
}

bool ClearGuestBytes(void* destination, std::size_t size) {
    constexpr std::array<std::uint8_t, 256> zeros{};
    if (!Writable(destination, size)) return false;
    for (std::size_t offset = 0; offset < size; offset += zeros.size()) {
        if (!CopyOut(static_cast<std::uint8_t*>(destination) + offset, zeros.data(), std::min(zeros.size(), size - offset))) {
            return false;
        }
    }
    return true;
}

int NpBusyResult(int result, int busy) {
    return result == KERNEL_ERROR_EBUSY ? busy : NpResult(result);
}

int InitMutex(PthreadMutex* mutex, const char* name, std::uint32_t flags) {
    PthreadMutexattr attr {};
    int result = scePthreadMutexattrInit(&attr);
    if (result < 0) return result;
    if ((flags & NP_MUTEX_FLAG_RECURSIVE) != 0) result = scePthreadMutexattrSettype(&attr, PTHREAD_MUTEX_TYPE_RECURSIVE);
    if (result >= 0) result = scePthreadMutexInit(mutex, &attr, name);
    scePthreadMutexattrDestroy(&attr);

    return NpResult(result);
}

int InitCond(PthreadCond* cond, const char* name) {
    PthreadCondattr attr {};
    const int result = scePthreadCondattrInit(&attr);
    if (result < 0) return result;
    const int created = scePthreadCondInit(cond, &attr, name);
    scePthreadCondattrDestroy(&attr);

    return created;
}

}

extern "C" {

int APS5_VABI sceNpAtomicCas32(std::int32_t* value, std::int32_t expected, std::int32_t desired) {
    if (value == nullptr || !Readable(value, sizeof(std::int32_t)) || !Writable(value, sizeof(std::int32_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    return AtomicCas32(value, expected, desired);
}

int APS5_VABI sceNpAtomicInc32(std::int32_t* value) {
    if (value == nullptr || !Readable(value, sizeof(std::int32_t)) || !Writable(value, sizeof(std::int32_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    return AtomicInc32(value);
}

int APS5_VABI sceNpAtomicDec32(std::int32_t* value) {
    if (value == nullptr || !Readable(value, sizeof(std::int32_t)) || !Writable(value, sizeof(std::int32_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    return AtomicDec32(value);
}

int APS5_VABI sceNpCondSignalAll(PthreadCond* cond) {
    return scePthreadCondBroadcast(cond);
}

int APS5_VABI sceNpCondSignalTo(PthreadCond* cond, Pthread thread) {
    return scePthreadCondSignalto(cond, thread);
}

int APS5_VABI sceNpCondWait(PthreadCond* cond, PthreadMutex* mutex) {
    return scePthreadCondWait(cond, mutex);
}

int APS5_VABI sceNpLwCondInit(PthreadCond* cond, const char* name) {
    return InitCond(cond, name);
}

int APS5_VABI sceNpLwCondDestroy(PthreadCond* cond) {
    return scePthreadCondDestroy(cond);
}

int APS5_VABI sceNpLwCondSignal(PthreadCond* cond) {
    return scePthreadCondSignal(cond);
}

int APS5_VABI sceNpLwCondSignalAll(PthreadCond* cond) {
    return scePthreadCondBroadcast(cond);
}

int APS5_VABI sceNpLwCondSignalTo(PthreadCond* cond, Pthread thread) {
    return scePthreadCondSignalto(cond, thread);
}

int APS5_VABI sceNpLwCondWait(PthreadCond* cond, PthreadMutex* mutex) {
    return scePthreadCondWait(cond, mutex);
}

int APS5_VABI sceNpCreateEventFlag(KernelEventFlag* flag, const char* name, std::uint32_t attr, std::uint64_t pattern) {
    return NpResult(sceKernelCreateEventFlag(flag, name, attr, pattern, nullptr));
}

int APS5_VABI sceNpDeleteEventFlag(KernelEventFlag flag) {
    return NpResult(sceKernelDeleteEventFlag(flag));
}

int APS5_VABI sceNpOpenEventFlag(KernelEventFlag* flag, const char* name) {
    return NpResult(sceKernelOpenEventFlag(flag, name));
}

int APS5_VABI sceNpCloseEventFlag(KernelEventFlag flag) {
    return NpResult(sceKernelCloseEventFlag(flag));
}

int APS5_VABI sceNpSetEventFlag(KernelEventFlag flag, std::uint64_t pattern) {
    return NpResult(sceKernelSetEventFlag(flag, pattern));
}

int APS5_VABI sceNpClearEventFlag(KernelEventFlag flag, std::uint64_t pattern) {
    return NpResult(sceKernelClearEventFlag(flag, pattern));
}

int APS5_VABI sceNpPollEventFlag(KernelEventFlag flag, std::uint64_t pattern, std::uint32_t mode, std::uint64_t* result) {
    return NpBusyResult(sceKernelPollEventFlag(flag, pattern, mode, result), NP_ERROR_EVENT_FLAG_BUSY);
}

int APS5_VABI sceNpCancelEventFlag(KernelEventFlag flag, std::uint64_t pattern, int* waiting) {
    return NpResult(sceKernelCancelEventFlag(flag, pattern, waiting));
}

int APS5_VABI sceNpWaitEventFlag(KernelEventFlag flag, std::uint64_t pattern, std::uint32_t mode, std::uint64_t* result, KernelUseconds* timeout) {
    const int status = sceKernelWaitEventFlag(flag, pattern, mode, result, timeout);
    if (status == KERNEL_ERROR_ETIMEDOUT) return NP_ERROR_TIMEOUT;
    if (status == KERNEL_ERROR_ECANCELED) return NP_ERROR_CANCELED;
    return NpResult(status);
}

int APS5_VABI sceNpCreateSema(KernelSema* sema, std::uint32_t flags, int initial, int maximum, const char* name) {
    const std::uint32_t attr = KERNEL_SEMA_ATTR_FIFO + ((flags & NP_SEMA_FLAG_PRIORITY) << KERNEL_SEMA_ATTR_PRIORITY_SHIFT);
    return NpResult(sceKernelCreateSema(sema, name, attr, initial, maximum, nullptr));
}

int APS5_VABI sceNpDeleteSema(KernelSema sema) {
    return NpResult(sceKernelDeleteSema(sema));
}

int APS5_VABI sceNpPollSema(KernelSema sema) {
    return NpBusyResult(sceKernelPollSema(sema, 1), NP_ERROR_SEMA_BUSY);
}

int APS5_VABI sceNpSignalSema(KernelSema sema) {
    return NpResult(sceKernelSignalSema(sema, 1));
}

int APS5_VABI sceNpWaitSema(KernelSema sema, KernelUseconds* timeout) {
    const int status = sceKernelWaitSema(sema, 1, timeout);
    return status == KERNEL_ERROR_ETIMEDOUT ? NP_ERROR_TIMEOUT : NpResult(status);
}

int APS5_VABI sceNpCreateThread(Pthread* thread, PthreadEntry entry, void* arg, int priority, std::size_t stackSize, KernelCpumask affinity, const char* name) {
    PthreadAttr attr {};
    int result = scePthreadAttrInit(&attr);
    if (result < 0) return result;
    result = scePthreadAttrSetstacksize(&attr, stackSize);
    if (result < 0) {
        scePthreadAttrDestroy(&attr);

        return result;
    }
    if (priority != 0) {
        result = scePthreadAttrSetinheritsched(&attr, NP_THREAD_EXPLICIT_SCHED);
        if (result >= 0) result = scePthreadAttrSetschedpolicy(&attr, NP_THREAD_SCHED_POLICY);
        if (result >= 0) {
            KernelSchedParam param {};
            param.sched_priority = priority;
            result = scePthreadAttrSetschedparam(&attr, &param);
        }
    }
    if (result >= 0 && affinity != 0) result = scePthreadAttrSetaffinity(&attr, affinity);
    if (result >= 0) result = scePthreadCreate(thread, &attr, entry, arg, name);
    scePthreadAttrDestroy(&attr);

    return result;
}

int APS5_VABI sceNpThreadGetId(Pthread* thread) {
    if (thread == nullptr) return NP_ERROR_INVALID_ARGUMENT;
    const Pthread self = scePthreadSelf();
    const bool copied = GuestCopyOut_nid_no_patch(thread, &self, sizeof(self));
    if (!copied) return NP_ERROR_INVALID_ARGUMENT;
    return 0;
}

int APS5_VABI sceNpGetProcessId(void) {
    return getpid_nid_postfix();
}

[[noreturn]] void APS5_VABI sceNpPanic(void) {
    std::abort();
}

int APS5_VABI sceNpDbgDumpText(const char* text, int length) {
    if (text == nullptr) return 0;
    const std::size_t maximum = length < 0 ? std::numeric_limits<std::size_t>::max() : static_cast<std::size_t>(length);
    char chunk[4096]{};
    std::size_t printed = 0;
    while (printed < maximum) {
        const auto address = reinterpret_cast<std::uintptr_t>(text) + printed;
        const std::size_t count = std::min(sizeof(chunk) - address % sizeof(chunk), maximum - printed);
        if (!CopyIn(chunk, text + printed, count)) break;
        const void* end = std::memchr(chunk, 0, count);
        const std::size_t used = end != nullptr ? static_cast<std::size_t>(static_cast<const char*>(end) - chunk) : count;
        if (std::fwrite(chunk, 1, used, stdout) != used) return -1;
        printed += used;
        if (end != nullptr) break;
    }
    return static_cast<int>(printed);
}

int APS5_VABI sceNpIpc2ClientInit(void) {
    std::lock_guard lock(g_ipcClientMutex);
    if (g_ipcClientInitialized) return NP_ERROR_IPC_ALREADY_INITIALIZED;
    const int result = InitMemoryHeap(&g_ipcClientHeap, NP_IPC_CLIENT_HEAP_SIZE, NP_IPC_CLIENT_HEAP_NAME);
    if (result < 0) return result;
    g_ipcClientInitialized = true;
    return 0;
}

int APS5_VABI sceNpIpc2ClientTerm(void) {
    std::lock_guard lock(g_ipcClientMutex);
    if (!g_ipcClientInitialized) return NP_ERROR_IPC_NOT_INITIALIZED;
    DestroyMemoryHeap(&g_ipcClientHeap);
    g_ipcClientInitialized = false;
    return 0;
}

int APS5_VABI sceNpArchInit(void) {
    std::lock_guard lock(g_archMutex);
    if (g_archReferences != 0) {
        ++g_archReferences;
        return 0;
    }
    const int result = InitMemoryHeap(&g_globalHeap, NP_GLOBAL_HEAP_SIZE, NP_GLOBAL_HEAP_NAME);
    if (result < 0) return result;
    g_archReferences = 1;
    return 0;
}

void APS5_VABI sceNpArchTerm(void) {
    std::lock_guard lock(g_archMutex);
    if (g_archReferences == 0) return;
    if (--g_archReferences == 0) DestroyMemoryHeap(&g_globalHeap);
}

int APS5_VABI sceNpHeapInit(NpHeap* heap, void* base, std::size_t size, const char* name) {
    return InitHeap(heap, base, size, name);
}

void APS5_VABI sceNpHeapDestroy(NpHeap* heap) {
    DestroyHeap(heap);
}

void APS5_VABI sceNpHeapGetAllocator(NpHeap* heap, NpAllocator* allocator) {
    const NpAllocator value{HeapAllocate, HeapReallocate, HeapRelease, heap};
    GuestCopyOut_nid_no_patch(allocator, &value, sizeof(value));
}

int APS5_VABI sceNpHeapGetStat(const NpHeap* heap, NpHeapStat* stat) {
    NpHeap local {};
    int savedErrno = errno;
    const bool read = GuestCopyIn_nid_no_patch(&local, heap, sizeof(local));
    errno = savedErrno;
    if (!read) return NP_ERROR_INVALID_ARGUMENT;
    MallocManagedSize stats {};
    stats.size = sizeof(stats);
    stats.version = 1;
    const int result = sceLibcMspaceMallocStats_nid_postfix(local.mspace, &stats);
    if (result != 0) return result;
    const NpHeapStat value {stats.maxSystemSize, stats.maxInuseSize, stats.currentInuseSize};
    savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(stat, &value, sizeof(value));
    errno = savedErrno;
    if (!copied) return NP_ERROR_INVALID_ARGUMENT;
    return 0;
}

void APS5_VABI sceNpHeapShowStat(const NpHeap* heap) {
    NpHeapStat stat {};
    if (sceNpHeapGetStat(heap, &stat) != 0) {
        std::printf("[NpCommon] heap statistics unavailable\n");
        return;
    }
    std::printf("[NpCommon] heap: system %llu bytes, peak in use %llu bytes, in use %llu bytes\n",
        static_cast<unsigned long long>(stat.maxSystemSize), static_cast<unsigned long long>(stat.maxInuseSize),
        static_cast<unsigned long long>(stat.currentInuseSize));
}

int APS5_VABI sceNpMemoryHeapInit(NpMemoryHeap* heap, std::uint64_t size, const char* name) {
    return InitMemoryHeap(heap, size, name);
}

void APS5_VABI sceNpMemoryHeapDestroy(NpMemoryHeap* heap) {
    DestroyMemoryHeap(heap);
}

void APS5_VABI sceNpMemoryHeapGetAllocator(NpMemoryHeap* heap, NpAllocator* allocator) {
    const NpAllocator value = MemoryHeapAllocator(heap);
    GuestCopyOut_nid_no_patch(allocator, &value, sizeof(value));
}

void APS5_VABI sceNpMemoryHeapGetAllocatorEx(NpMemoryHeap* heap, int outOfMemoryError, NpAllocatorEx* allocator) {
    NpAllocatorEx value{};
    value.allocator = MemoryHeapAllocator(heap);
    value.outOfMemoryError = outOfMemoryError;
    GuestCopyOut_nid_no_patch(allocator, &value, sizeof(value));
}

void APS5_VABI sceNpGlobalHeapGetAllocator(NpAllocator* allocator) {
    const NpAllocator value = MemoryHeapAllocator(&g_globalHeap);
    GuestCopyOut_nid_no_patch(allocator, &value, sizeof(value));
}

void APS5_VABI sceNpGlobalHeapGetAllocatorEx(NpAllocatorEx* allocator) {
    NpAllocatorEx value{};
    value.allocator = MemoryHeapAllocator(&g_globalHeap);
    value.outOfMemoryError = NP_ERROR_OUT_OF_MEMORY;
    GuestCopyOut_nid_no_patch(allocator, &value, sizeof(value));
}

NpAllocator* APS5_VABI sceNpGlobalHeapGetAllocatorPtr(void) {
    g_globalAllocator = MemoryHeapAllocator(&g_globalHeap);
    return &g_globalAllocator;
}

NpAllocatorEx* APS5_VABI sceNpGlobalHeapGetAllocatorExPtr(void) {
    g_globalAllocatorEx = {MemoryHeapAllocator(&g_globalHeap), NP_ERROR_OUT_OF_MEMORY};
    return &g_globalAllocatorEx;
}

NpAllocator* APS5_VABI _sceNpAllocatorExConvertAllocator(NpAllocatorEx* allocator) {
    return GuestFieldPtr<NpAllocator>(allocator, offsetof(NpAllocatorEx, allocator));
}

void* APS5_VABI _sceNpAllocatorExMalloc(NpAllocatorEx* allocator, std::size_t size) {
    const NpAllocator callbacks = GuestAllocator(allocator, __func__);
    if (callbacks.allocate == nullptr) GuestFault_nid_no_patch(__func__);
    return callbacks.allocate(size, callbacks.context);
}

void* APS5_VABI _sceNpAllocatorExRealloc(NpAllocatorEx* allocator, void* pointer, std::size_t size) {
    const NpAllocator callbacks = GuestAllocator(allocator, __func__);
    if (callbacks.reallocate == nullptr) GuestFault_nid_no_patch(__func__);
    return callbacks.reallocate(pointer, size, callbacks.context);
}

void APS5_VABI _sceNpAllocatorExFree(NpAllocatorEx* allocator, void* pointer) {
    const NpAllocator callbacks = GuestAllocator(allocator, __func__);
    if (callbacks.release == nullptr) GuestFault_nid_no_patch(__func__);
    callbacks.release(pointer, callbacks.context);
}

char* APS5_VABI _sceNpAllocatorExStrdup(NpAllocatorEx* allocator, const char* text) {
    std::size_t length = 0;
    if (!GuestTextLength(text, SIZE_MAX - 1, length)) return nullptr;
    return DuplicateGuestText(allocator, text, length);
}

char* APS5_VABI _sceNpAllocatorExStrndup(NpAllocatorEx* allocator, const char* text, std::size_t maxLength) {
    std::size_t length = 0;
    if (!GuestTextLength(text, std::min(maxLength, SIZE_MAX - 1), length)) return nullptr;
    return DuplicateGuestText(allocator, text, length);
}

void* APS5_VABI _sceNpHeapMalloc(NpHeap* heap, std::size_t size) {
    const auto local = LoadGuestOrFault<NpHeap>(heap, __func__);
    return local.mspace != nullptr ? sceLibcMspaceMalloc_nid_postfix(local.mspace, size) : nullptr;
}

void* APS5_VABI _sceNpHeapRealloc(NpHeap* heap, void* pointer, std::size_t size) {
    const auto local = LoadGuestOrFault<NpHeap>(heap, __func__);
    return local.mspace != nullptr ? sceLibcMspaceRealloc_nid_postfix(local.mspace, pointer, size) : nullptr;
}

void APS5_VABI _sceNpHeapFree(NpHeap* heap, void* pointer) {
    const auto local = LoadGuestOrFault<NpHeap>(heap, __func__);
    if (pointer != nullptr && local.mspace != nullptr) sceLibcMspaceFree_nid_postfix(local.mspace, pointer);
}

void* APS5_VABI _sceNpHeapMalloc_nid_postfix(NpHeap* heap, std::size_t size) {
    return _sceNpHeapMalloc(heap, size);
}

void* APS5_VABI _sceNpHeapRealloc_nid_postfix(NpHeap* heap, void* pointer, std::size_t size) {
    return _sceNpHeapRealloc(heap, pointer, size);
}

void APS5_VABI _sceNpHeapFree_nid_postfix(NpHeap* heap, void* pointer) {
    _sceNpHeapFree(heap, pointer);
}

char* APS5_VABI _sceNpHeapStrdup(NpHeap* heap, const char* text) {
    const auto local = LoadGuestOrFault<NpHeap>(heap, __func__);
    if (local.mspace == nullptr) return nullptr;
    std::size_t length = 0;
    if (!GuestTextLength(text, SIZE_MAX - 1, length)) return nullptr;
    auto* copy = static_cast<char*>(sceLibcMspaceMalloc_nid_postfix(local.mspace, length + 1));
    if (copy == nullptr) return nullptr;
    if (!CopyGuestStringWithTerminator(copy, text, length)) {
        sceLibcMspaceFree_nid_postfix(local.mspace, copy);
        return nullptr;
    }
    return copy;
}

char* APS5_VABI _sceNpHeapStrndup(NpHeap* heap, const char* text, std::size_t maxLength) {
    const auto local = LoadGuestOrFault<NpHeap>(heap, __func__);
    if (local.mspace == nullptr) return nullptr;
    std::size_t length = 0;
    if (!GuestTextLength(text, std::min(maxLength, SIZE_MAX - 1), length)) return nullptr;
    auto* copy = static_cast<char*>(sceLibcMspaceMalloc_nid_postfix(local.mspace, length + 1));
    if (copy == nullptr) return nullptr;
    if (!CopyGuestStringWithTerminator(copy, text, length)) {
        sceLibcMspaceFree_nid_postfix(local.mspace, copy);
        return nullptr;
    }
    return copy;
}

void* APS5_VABI _sceNpAllocatorMalloc(NpAllocator* allocator, std::size_t size) {
    const NpAllocator callbacks = GuestAllocator(allocator, __func__);
    if (callbacks.allocate == nullptr) GuestFault_nid_no_patch(__func__);
    return callbacks.allocate(size, callbacks.context);
}

void* APS5_VABI _sceNpAllocatorRealloc(NpAllocator* allocator, void* pointer, std::size_t size) {
    const NpAllocator callbacks = GuestAllocator(allocator, __func__);
    if (callbacks.reallocate == nullptr) GuestFault_nid_no_patch(__func__);
    return callbacks.reallocate(pointer, size, callbacks.context);
}

void APS5_VABI _sceNpAllocatorFree(NpAllocator* allocator, void* pointer) {
    const NpAllocator callbacks = GuestAllocator(allocator, __func__);
    if (callbacks.release == nullptr) GuestFault_nid_no_patch(__func__);
    callbacks.release(pointer, callbacks.context);
}

char* APS5_VABI _sceNpAllocatorStrdup(NpAllocator* allocator, const char* text) {
    const NpAllocator callbacks = GuestAllocator(allocator, __func__);
    if (callbacks.allocate == nullptr) GuestFault_nid_no_patch(__func__);
    std::size_t length = 0;
    if (!GuestTextLength(text, SIZE_MAX - 1, length)) return nullptr;
    auto* copy = static_cast<char*>(callbacks.allocate(length + 1, callbacks.context));
    if (copy == nullptr) return nullptr;
    if (!CopyGuestStringWithTerminator(copy, text, length)) {
        if (callbacks.release != nullptr) callbacks.release(copy, callbacks.context);
        return nullptr;
    }
    return copy;
}

char* APS5_VABI _sceNpAllocatorStrndup(NpAllocator* allocator, const char* text, std::size_t maxLength) {
    const NpAllocator callbacks = GuestAllocator(allocator, __func__);
    if (callbacks.allocate == nullptr) GuestFault_nid_no_patch(__func__);
    std::size_t length = 0;
    if (!GuestTextLength(text, std::min(maxLength, SIZE_MAX - 1), length)) return nullptr;
    auto* copy = static_cast<char*>(callbacks.allocate(length + 1, callbacks.context));
    if (copy == nullptr) return nullptr;
    if (!CopyGuestStringWithTerminator(copy, text, length)) {
        if (callbacks.release != nullptr) callbacks.release(copy, callbacks.context);
        return nullptr;
    }
    return copy;
}

void* APS5_VABI _sceNpMalloc(std::size_t size) {
    return _sceNpHeapMalloc(&g_globalHeap.heap, size);
}

void* APS5_VABI _sceNpRealloc(void* pointer, std::size_t size) {
    return _sceNpHeapRealloc(&g_globalHeap.heap, pointer, size);
}

void APS5_VABI _sceNpFree(void* pointer) {
    _sceNpHeapFree(&g_globalHeap.heap, pointer);
}

void* APS5_VABI _ZN3sce2np6ObjectnwEmR14SceNpAllocator(std::size_t size, NpAllocator* allocator) {
    return AllocateObject(size, allocator);
}

void* APS5_VABI _ZN3sce2np6ObjectnaEmR14SceNpAllocator(std::size_t size, NpAllocator* allocator) {
    return AllocateObject(size, allocator);
}

void APS5_VABI _ZN3sce2np6ObjectdlEPvR14SceNpAllocator(void* object, NpAllocator*) {
    ReleaseObject(object);
}

void APS5_VABI _ZN3sce2np6ObjectdaEPvR14SceNpAllocator(void* object, NpAllocator*) {
    ReleaseObject(object);
}

void* APS5_VABI _ZN3sce2np6ObjectnwEmR16SceNpAllocatorEx(std::size_t size, NpAllocatorEx* allocator) {
    return AllocateObject(size, GuestFieldPtr<NpAllocator>(allocator, offsetof(NpAllocatorEx, allocator)));
}

void* APS5_VABI _ZN3sce2np6ObjectnaEmR16SceNpAllocatorEx(std::size_t size, NpAllocatorEx* allocator) {
    return AllocateObject(size, GuestFieldPtr<NpAllocator>(allocator, offsetof(NpAllocatorEx, allocator)));
}

void APS5_VABI _ZN3sce2np6ObjectdlEPvR16SceNpAllocatorEx(void* object, NpAllocatorEx*) {
    ReleaseObject(object);
}

void APS5_VABI _ZN3sce2np6ObjectdaEPvR16SceNpAllocatorEx(void* object, NpAllocatorEx*) {
    ReleaseObject(object);
}

void APS5_VABI _ZN3sce2np6ObjectdlEPv(void* object) {
    ReleaseObject(object);
}

void APS5_VABI _ZN3sce2np6ObjectdaEPv(void* object) {
    ReleaseObject(object);
}

int APS5_VABI sceNpAllocateKernelMemoryNoAlignment(std::uint64_t size, const char* name, void** address, NpKernelMemory* memory) {
    if (memory == nullptr) return NP_ERROR_NULL_OBJECT;
    if (address != nullptr && !Writable(address, sizeof(*address))) return NP_ERROR_INVALID_ARGUMENT;
    void* mapped = nullptr;
    const int result = MapKernelMemory(memory, size, name, &mapped);
    if (result >= 0 && address != nullptr) {
        if (!CopyOut(address, &mapped, sizeof(mapped))) {
            sceNpFreeKernelMemory(memory);
            return NP_ERROR_INVALID_ARGUMENT;
        }
    }
    return result;
}

int APS5_VABI sceNpAllocateKernelMemoryWithAlignment(std::uint64_t size, const char* name, void** address, NpKernelMemory* memory) {
    return sceNpAllocateKernelMemoryNoAlignment(AlignKernelMemory(size), name, address, memory);
}

int APS5_VABI sceNpFreeKernelMemory(NpKernelMemory* memory) {
    if (memory == nullptr) return NP_ERROR_NULL_OBJECT;
    UnmapKernelMemory(memory);
    return 0;
}

void APS5_VABI sceNpGetSdkVersionUInt(std::uint32_t* version) {
    const std::uint32_t value = SystemVersion();
    if (version == nullptr) return;
    GuestCopyOut_nid_no_patch(version, &value, sizeof(value));
}

int APS5_VABI sceNpRtcConvertToPosixTime(const RtcTick* tick, std::int64_t* seconds) {
    if (tick == nullptr || seconds == nullptr) return NP_ERROR_INVALID_ARGUMENT;
    RtcTick localTick{};
    const bool copied = GuestCopyIn_nid_no_patch(&localTick, tick, sizeof(localTick));
    if (!copied || localTick.tick == 0) return NP_ERROR_INVALID_ARGUMENT;
    RtcDateTime time {};
    const int result = sceRtcSetTick(&time, &localTick);
    if (result < 0) return result;
    return NpResult(sceRtcGetTime_t(&time, seconds));
}

int APS5_VABI _ZN3sce2np4Time12GetUserClockEPS1_(NpTime* time) {
    return ReadClock(time, sceRtcGetCurrentTick(time));
}

int APS5_VABI _ZN3sce2np4Time15GetNetworkClockEPS1_(NpTime* time) {
    return ReadClock(time, sceRtcGetCurrentNetworkTick(time));
}

int APS5_VABI _ZN3sce2np4Time20GetDebugNetworkClockEPS1_(NpTime* time) {
    return ReadClock(time, sceRtcGetCurrentDebugNetworkTick(time));
}

int APS5_VABI _ZN3sce2np4Time11SetDateTimeERKNS0_8DateTimeE(NpTime* self, const RtcDateTime* dateTime) {
    RtcDateTime copy {};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&copy, dateTime, sizeof(copy));
    errno = savedErrno;
    if (!copied) return NP_ERROR_INVALID_ARGUMENT;
    const int result = sceRtcGetTick(&copy, self);
    return result < 0 ? result : 0;
}

int APS5_VABI _ZN3sce2np4Time11GetDateTimeEPNS0_8DateTimeE(const NpTime* self, RtcDateTime* dateTime) {
    RtcDateTime converted {};
    const int result = sceRtcSetTick(&converted, self);
    if (result < 0) return result;
    const bool copied = GuestCopyOut_nid_no_patch(dateTime, &converted, sizeof(converted));
    if (!copied) return NP_ERROR_INVALID_ARGUMENT;
    return 0;
}

int APS5_VABI _ZNK3sce2np4Time18ConvertToPosixTimeEPl(const NpTime* self, std::int64_t* seconds) {
    const int result = sceNpRtcConvertToPosixTime(self, seconds);
    return result < 0 ? result : 0;
}

NpTime* APS5_VABI _ZN3sce2np4Time15AddMicroSecondsEl(NpTime* self, std::int64_t microseconds) {
    RequireTimeAdd(sceRtcTickAddMicroseconds(self, self, microseconds), "sce::np::Time::AddMicroSeconds");
    return self;
}

NpTime* APS5_VABI _ZN3sce2np4Time10AddSecondsEl(NpTime* self, std::int64_t seconds) {
    RequireTimeAdd(sceRtcTickAddSeconds(self, self, seconds), "sce::np::Time::AddSeconds");
    return self;
}

NpTime* APS5_VABI _ZN3sce2np4Time10AddMinutesEl(NpTime* self, std::int64_t minutes) {
    RequireTimeAdd(sceRtcTickAddMinutes(self, self, minutes), "sce::np::Time::AddMinutes");
    return self;
}

NpTime* APS5_VABI _ZN3sce2np4Time8AddHoursEl(NpTime* self, std::int64_t hours) {
    RequireTimeAdd(sceRtcTickAddHours(self, self, static_cast<std::int32_t>(hours)), "sce::np::Time::AddHours");
    return self;
}

NpTime* APS5_VABI _ZN3sce2np4Time7AddDaysEl(NpTime* self, std::int64_t days) {
    RequireTimeAdd(sceRtcTickAddDays(self, self, static_cast<std::int32_t>(days)), "sce::np::Time::AddDays");
    return self;
}

bool APS5_VABI _ZNK3sce2np4Time27IsTimedoutSinceMicroSecondsERKS1_lPl(const NpTime* self, const NpTime* since, std::int64_t timeout,
    std::int64_t* remaining) {
    const std::uint64_t selfTick = LoadTick(self, __func__);
    const std::uint64_t sinceTick = LoadTick(since, __func__);
    const auto limit = static_cast<std::uint64_t>(timeout);
    const std::uint64_t elapsed = selfTick - sinceTick;
    const bool timedOut = timeout < 0 || selfTick < sinceTick || limit <= elapsed;
    WriteOptionalGuest(remaining, timedOut ? std::int64_t{0} : static_cast<std::int64_t>(limit - elapsed));
    return timedOut;
}

bool APS5_VABI _ZNK3sce2np4Time27IsTimedoutSinceMicroSecondsERKS1_jPj(const NpTime* self, const NpTime* since, std::uint32_t timeout,
    std::uint32_t* remaining) {
    const std::uint64_t selfTick = LoadTick(self, __func__);
    const std::uint64_t sinceTick = LoadTick(since, __func__);
    const std::uint64_t elapsed = selfTick - sinceTick;
    const bool before = selfTick < sinceTick;
    WriteOptionalGuest(remaining, before || elapsed > timeout ? std::uint32_t{0} : timeout - static_cast<std::uint32_t>(elapsed));
    return before || timeout <= elapsed;
}

bool APS5_VABI _ZNK3sce2np4Time22IsTimedoutSinceSecondsERKS1_lPl(const NpTime* self, const NpTime* since, std::int64_t timeout,
    std::int64_t* remaining) {
    const std::uint64_t selfTick = LoadTick(self, __func__);
    const std::uint64_t sinceTick = LoadTick(since, __func__);
    bool timedOut = true;
    std::uint64_t left = 0;
    if (timeout >= 0 && selfTick >= sinceTick) {
        const std::uint64_t elapsed = selfTick - sinceTick;
        const std::uint64_t limit = static_cast<std::uint64_t>(timeout) * 1000000;
        timedOut = limit <= elapsed;
        left = (elapsed <= limit ? limit - elapsed : 0) / 1000000;
    }
    WriteOptionalGuest(remaining, static_cast<std::int64_t>(left));
    return timedOut;
}

int APS5_VABI _ZNK3sce2np4Time13FormatRFC3339EPcmi(const NpTime* self, char* text, std::size_t size, int timeZoneMinutes) {
    return sceNpRtcFormatRFC3339(text, size, self, timeZoneMinutes);
}

NpTime* APS5_VABI _ZN3sce2np4TimeplERKS1_(NpTime* self, const NpTime* other) {
    RequireTimeAdd(sceRtcTickAddTicks(self, self, static_cast<std::int64_t>(LoadTick(other, __func__))), "sce::np::Time::operator+");
    return self;
}

NpTime* APS5_VABI _ZN3sce2np4TimeplERK10SceRtcTick(NpTime* self, const RtcTick* tick) {
    RequireTimeAdd(sceRtcTickAddTicks(self, self, static_cast<std::int64_t>(LoadTick(tick, __func__))), "sce::np::Time::operator+");
    return self;
}

bool APS5_VABI _ZN3sce2npeqERKNS0_4TimeES3_(const NpTime* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) == LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npeqERK10SceRtcTickRKNS0_4TimeE(const RtcTick* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) == LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npeqERKNS0_4TimeERK10SceRtcTick(const NpTime* lhs, const RtcTick* rhs) {
    return LoadTick(lhs, __func__) == LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npneERKNS0_4TimeES3_(const NpTime* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) != LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npneERK10SceRtcTickRKNS0_4TimeE(const RtcTick* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) != LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npneERKNS0_4TimeERK10SceRtcTick(const NpTime* lhs, const RtcTick* rhs) {
    return LoadTick(lhs, __func__) != LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npleERKNS0_4TimeES3_(const NpTime* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) <= LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npleERK10SceRtcTickRKNS0_4TimeE(const RtcTick* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) <= LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npleERKNS0_4TimeERK10SceRtcTick(const NpTime* lhs, const RtcTick* rhs) {
    return LoadTick(lhs, __func__) <= LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npgeERKNS0_4TimeES3_(const NpTime* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) >= LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npgeERK10SceRtcTickRKNS0_4TimeE(const RtcTick* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) >= LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npgeERKNS0_4TimeERK10SceRtcTick(const NpTime* lhs, const RtcTick* rhs) {
    return LoadTick(lhs, __func__) >= LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npltERKNS0_4TimeES3_(const NpTime* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) < LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npltERK10SceRtcTickRKNS0_4TimeE(const RtcTick* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) < LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npltERKNS0_4TimeERK10SceRtcTick(const NpTime* lhs, const RtcTick* rhs) {
    return LoadTick(lhs, __func__) < LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npgtERKNS0_4TimeES3_(const NpTime* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) > LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npgtERK10SceRtcTickRKNS0_4TimeE(const RtcTick* lhs, const NpTime* rhs) {
    return LoadTick(lhs, __func__) > LoadTick(rhs, __func__);
}

bool APS5_VABI _ZN3sce2npgtERKNS0_4TimeERK10SceRtcTick(const NpTime* lhs, const RtcTick* rhs) {
    return LoadTick(lhs, __func__) > LoadTick(rhs, __func__);
}

int APS5_VABI sceNpRtcFormatRFC3339(char* text, std::size_t size, const RtcTick* utc, int timeZoneMinutes) {
    if (size < NP_RFC3339_BUFFER_MIN) return NP_ERROR_BUFFER_TOO_SMALL;
    const int result = sceRtcFormatRFC3339(text, utc, timeZoneMinutes);
    if (result < 0) return result;
    const char terminator = 0;
    const bool written = GuestCopyOut_nid_no_patch(text + size - 1, &terminator, sizeof(terminator));
    return written ? 0 : RTC_ERROR_INVALID_POINTER;
}

int APS5_VABI sceNpUserGetUserIdList(int* users, std::size_t capacity, int* count) {
    if (capacity < NP_USER_ID_LIST_SIZE) return NP_ERROR_INVALID_ARGUMENT;
    UserServiceRegisteredUserIdList registered{};
    std::fill(std::begin(registered.user_id), std::end(registered.user_id), USER_ID_INVALID);
    const int result = sceUserServiceGetRegisteredUserIdList(&registered);
    if (result < 0) return result;
    std::array<int, std::size(registered.user_id)> ids{};
    int found = 0;
    for (const int user : registered.user_id)
        if (user != USER_ID_INVALID) ids[found++] = user;
    const bool copied = (found == 0 || GuestCopyOut_nid_no_patch(users, ids.data(), found * sizeof(int))) &&
        GuestCopyOut_nid_no_patch(count, &found, sizeof(found));
    if (!copied) return NP_ERROR_INVALID_ARGUMENT;
    return 0;
}

int APS5_VABI sceNpRtcParseRFC3339(RtcTick* utc, const char* text) {
    return sceRtcParseRFC3339(utc, text);
}

static std::uint64_t ClockUsec() {
    std::int64_t usec = 0;
    sceNpGetSystemClockUsec(&usec);

    return static_cast<std::uint64_t>(usec);
}

struct CalloutHostState {
    Pthread thread = nullptr;
    PthreadMutex mutex = nullptr;
    PthreadCond cond = nullptr;
    std::atomic<bool> stopping{false};
};

std::mutex g_calloutStatesMutex;
std::unordered_map<const NpCalloutContext*, std::shared_ptr<CalloutHostState>> g_calloutStates;

std::shared_ptr<CalloutHostState> FindCalloutHostState(const NpCalloutContext* context) {
    std::lock_guard lock(g_calloutStatesMutex);
    const auto it = g_calloutStates.find(context);
    return it != g_calloutStates.end() ? it->second : nullptr;
}

void RegisterCalloutHostState(const NpCalloutContext* context, const std::shared_ptr<CalloutHostState>& state) {
    std::lock_guard lock(g_calloutStatesMutex);
    g_calloutStates[context] = state;
}

std::shared_ptr<CalloutHostState> TakeCalloutHostState(const NpCalloutContext* context) {
    std::lock_guard lock(g_calloutStatesMutex);
    const auto it = g_calloutStates.find(context);
    if (it == g_calloutStates.end()) return nullptr;
    auto state = std::move(it->second);
    g_calloutStates.erase(it);
    return state;
}

void RemoveCalloutHostState(const NpCalloutContext* context, const std::shared_ptr<CalloutHostState>& state) {
    std::lock_guard lock(g_calloutStatesMutex);
    const auto it = g_calloutStates.find(context);
    if (it != g_calloutStates.end() && it->second == state) g_calloutStates.erase(it);
}

static void DestroyCalloutSyncObjects(NpCalloutContext* context, PthreadCond& cond, PthreadMutex& mutex) {
    if (cond != nullptr) {
        if (sceNpCondDestroy(&cond) == 0) {
            const PthreadCond clearedCond = nullptr;
            CopyOut(GuestFieldPtr<PthreadCond>(context, offsetof(NpCalloutContext, cond)), &clearedCond, sizeof(clearedCond));
        }
    }
    if (mutex != nullptr) {
        if (sceNpMutexDestroy(&mutex) == 0) {
            const PthreadMutex clearedMutex = nullptr;
            CopyOut(GuestFieldPtr<PthreadMutex>(context, offsetof(NpCalloutContext, mutex)), &clearedMutex, sizeof(clearedMutex));
        }
    }
}

struct CalloutInitGuard {
    NpCalloutContext* context = nullptr;
    PthreadMutex mutex = nullptr;
    PthreadCond cond = nullptr;
    std::shared_ptr<CalloutHostState> hostState;
    bool active = true;

    explicit CalloutInitGuard(NpCalloutContext* target) : context(target) {}

    void Release() {
        active = false;
    }

    ~CalloutInitGuard() {
        if (!active) return;
        if (hostState) {
            hostState->stopping.store(true, std::memory_order_release);
            if (hostState->thread != nullptr) {
                if (sceNpMutexLock(&hostState->mutex) == 0) {
                    MutexUnlockGuard unlock(&hostState->mutex);
                    const int stop = 1;
                    CopyOut(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, stopping)), &stop, sizeof(stop));
                    sceNpCondSignal(&hostState->cond);
                }
                sceNpJoinThread(hostState->thread, nullptr);
            }
            RemoveCalloutHostState(context, hostState);
            DestroyCalloutSyncObjects(context, hostState->cond, hostState->mutex);
            return;
        }
        DestroyCalloutSyncObjects(context, cond, mutex);
    }
};

static thread_local bool calloutContextEnded = false;

static void* APS5_VABI CalloutThread(void* arg) {
    calloutContextEnded = false;
    auto* context = static_cast<NpCalloutContext*>(arg);
    const auto hostState = FindCalloutHostState(context);
    if (!hostState) return nullptr;
    sceNpMutexLock(&hostState->mutex);

    for (;;) {
        if (hostState->stopping.load(std::memory_order_acquire)) break;
        const std::uint64_t now = ClockUsec();
        NpCallout* head = nullptr;
        if (!CopyIn(&head, GuestFieldPtr<NpCallout*>(context, offsetof(NpCalloutContext, pending)), sizeof(head))) {
            hostState->stopping.store(true, std::memory_order_release);
            break;
        }
        NpCallout headCopy{};
        bool hasHead = false;
        if (head != nullptr) {
            if (!CopyIn(&headCopy, head, sizeof(headCopy))) {
                hostState->stopping.store(true, std::memory_order_release);
                break;
            }
            hasHead = true;
            if (headCopy.deadline <= now) {
                if (!CopyOut(GuestFieldPtr<NpCallout*>(context, offsetof(NpCalloutContext, pending)), &headCopy.next, sizeof(headCopy.next))) {
                    hostState->stopping.store(true, std::memory_order_release);
                    break;
                }
                sceNpMutexUnlock(&hostState->mutex);

                headCopy.handler(headCopy.arg);
                if (calloutContextEnded || hostState->stopping.load(std::memory_order_acquire)) {
                    hostState->stopping.store(true, std::memory_order_release);
                    return nullptr;
                }
                sceNpMutexLock(&hostState->mutex);

                continue;
            }
        }
        int guestStopping = 0;
        if (hostState->stopping.load(std::memory_order_acquire) ||
            (CopyIn(&guestStopping, GuestFieldPtr<int>(context, offsetof(NpCalloutContext, stopping)), sizeof(guestStopping)) &&
                guestStopping > 0)) {
            hostState->stopping.store(true, std::memory_order_release);
            break;
        }
        const std::uint64_t wait = hasHead ? std::min(headCopy.deadline - now, NP_CALLOUT_MAX_WAIT) : 0;
        sceNpCondTimedwait(&hostState->cond, &hostState->mutex, static_cast<std::uint32_t>(wait));

        if (hostState->stopping.load(std::memory_order_acquire) ||
            (CopyIn(&guestStopping, GuestFieldPtr<int>(context, offsetof(NpCalloutContext, stopping)), sizeof(guestStopping)) &&
                guestStopping > 0)) {
            hostState->stopping.store(true, std::memory_order_release);
            break;
        }
    }
    hostState->stopping.store(true, std::memory_order_release);
    sceNpMutexUnlock(&hostState->mutex);

    return nullptr;
}

int APS5_VABI sceNpCalloutInitCtx(NpCalloutContext* context, const char* name, std::size_t stackSize, int priority,
    KernelCpumask affinity) {
    const int existingInitialized = LoadGuestOrFault<int>(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, initialized)), __func__);
    if (existingInitialized > 0) return NP_ERROR_ALREADY_INITIALIZED;
    RequireGuestWritable(context, sizeof(*context), __func__);
    auto* mutexPtr = GuestFieldPtr<PthreadMutex>(context, offsetof(NpCalloutContext, mutex));
    auto* condPtr = GuestFieldPtr<PthreadCond>(context, offsetof(NpCalloutContext, cond));
    auto* threadPtr = GuestFieldPtr<Pthread>(context, offsetof(NpCalloutContext, thread));
    const int stopping = 0;
    NpCallout* const pending = nullptr;
    StoreGuestOrFault(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, stopping)), &stopping, sizeof(stopping), __func__);
    StoreGuestOrFault(GuestFieldPtr<NpCallout*>(context, offsetof(NpCalloutContext, pending)), &pending, sizeof(pending), __func__);
    CalloutInitGuard guard{context};
    int result = sceNpMutexInit(&guard.mutex, name, 1);
    if (result < 0) return result;
    StoreGuestOrFault(mutexPtr, &guard.mutex, sizeof(guard.mutex), __func__);
    result = sceNpCondInit(&guard.cond, name, 0);
    if (result < 0) return result;
    StoreGuestOrFault(condPtr, &guard.cond, sizeof(guard.cond), __func__);
    auto hostState = std::make_shared<CalloutHostState>();
    hostState->mutex = guard.mutex;
    hostState->cond = guard.cond;
    guard.hostState = std::move(hostState);
    RegisterCalloutHostState(context, guard.hostState);
    Pthread createdThread = nullptr;
    result = sceNpCreateThread(&createdThread, CalloutThread, context, priority, stackSize, affinity, name);
    if (result < 0) return result;
    guard.hostState->thread = createdThread;
    StoreGuestOrFault(threadPtr, &createdThread, sizeof(createdThread), __func__);
    const int initialized = 1;
    StoreGuestOrFault(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, initialized)), &initialized, sizeof(initialized), __func__);
    guard.Release();
    return 0;
}

void APS5_VABI sceNpCalloutTermCtx(NpCalloutContext* context) {
    const int currentInitialized = LoadGuestOrFault<int>(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, initialized)), __func__);
    if (currentInitialized == 0) return;
    RequireGuestWritable(context, sizeof(*context), __func__);
    const int initialized = 0;
    const auto hostState = TakeCalloutHostState(context);
    if (!hostState) {
        StoreGuestOrFault(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, initialized)), &initialized, sizeof(initialized), __func__);
        return;
    }
    const Pthread thread = hostState->thread;
    if (scePthreadEqual(scePthreadSelf(), thread) != 0) {
        calloutContextEnded = true;
        hostState->stopping.store(true, std::memory_order_release);
        sceNpMutexLock(&hostState->mutex);
        sceNpMutexUnlock(&hostState->mutex);
        DestroyCalloutSyncObjects(context, hostState->cond, hostState->mutex);
        scePthreadDetach(thread);
        StoreGuestOrFault(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, initialized)), &initialized, sizeof(initialized), __func__);
        return;
    }
    hostState->stopping.store(true, std::memory_order_release);
    sceNpMutexLock(&hostState->mutex);
    {
        MutexUnlockGuard unlock(&hostState->mutex);
        const int stopping = 1;
        CopyOut(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, stopping)), &stopping, sizeof(stopping));
        sceNpCondSignal(&hostState->cond);
    }
    sceNpJoinThread(thread, nullptr);
    DestroyCalloutSyncObjects(context, hostState->cond, hostState->mutex);
    StoreGuestOrFault(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, initialized)), &initialized, sizeof(initialized), __func__);
}

int APS5_VABI sceNpCalloutStartOnCtx64(NpCalloutContext* context, NpCallout* callout, std::uint64_t usec,
    void (APS5_VABI *handler)(void* arg), void* arg) {
    const int initialized = LoadGuestOrFault<int>(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, initialized)), __func__);
    if (initialized == 0) return NP_ERROR_NOT_INITIALIZED;
    const auto hostState = FindCalloutHostState(context);
    if (!hostState || hostState->stopping.load(std::memory_order_acquire)) return NP_ERROR_NOT_INITIALIZED;
    RequireGuestWritable(context, sizeof(*context), __func__);
    RequireGuestReadable(callout, sizeof(*callout), __func__);
    RequireGuestWritable(callout, sizeof(*callout), __func__);
    const std::uint64_t now = ClockUsec();
    const std::uint64_t deadline = usec > UINT64_MAX - now ? UINT64_MAX : now + usec;
    auto* pendingPtr = GuestFieldPtr<NpCallout*>(context, offsetof(NpCalloutContext, pending));
    sceNpMutexLock(&hostState->mutex);
    MutexUnlockGuard unlock(&hostState->mutex);
    if (hostState->stopping.load(std::memory_order_acquire)) return NP_ERROR_NOT_INITIALIZED;
    NpCallout* head = nullptr;
    if (!CopyIn(&head, pendingPtr, sizeof(head))) GuestFault_nid_no_patch(__func__);
    for (NpCallout* entry = head; entry != nullptr;) {
        if (entry == callout) return NP_ERROR_ALREADY_QUEUED;
        const auto node = LoadGuestOrFault<NpCallout>(entry, __func__);
        entry = node.next;
    }
    NpCallout** link = pendingPtr;
    NpCallout* current = head;
    while (current != nullptr) {
        const auto node = LoadGuestOrFault<NpCallout>(current, __func__);
        if (deadline <= node.deadline) break;
        link = GuestFieldPtr<NpCallout*>(current, offsetof(NpCallout, next));
        current = node.next;
    }
    NpCallout localCallout{};
    localCallout.next = current;
    localCallout.deadline = deadline;
    localCallout.handler = handler;
    localCallout.arg = arg;
    StoreGuestOrFault(callout, &localCallout, sizeof(localCallout), __func__);
    StoreGuestOrFault(link, &callout, sizeof(callout), __func__);
    sceNpCondSignal(&hostState->cond);
    unlock.Release();
    return 0;
}

int APS5_VABI sceNpCalloutStartOnCtx(NpCalloutContext* context, NpCallout* callout, std::uint32_t usec,
    void (APS5_VABI *handler)(void* arg), void* arg) {
    return sceNpCalloutStartOnCtx64(context, callout, usec, handler, arg);
}

int APS5_VABI sceNpCalloutStopOnCtx(NpCalloutContext* context, NpCallout* callout, int* wasPending) {
    const int initialized = LoadGuestOrFault<int>(GuestFieldPtr<int>(context, offsetof(NpCalloutContext, initialized)), __func__);
    if (initialized == 0) return NP_ERROR_NOT_INITIALIZED;
    if (wasPending != nullptr && !Writable(wasPending, sizeof(*wasPending))) return NP_ERROR_INVALID_ARGUMENT;
    const auto hostState = FindCalloutHostState(context);
    if (!hostState || hostState->stopping.load(std::memory_order_acquire)) return NP_ERROR_NOT_INITIALIZED;
    RequireGuestWritable(context, sizeof(*context), __func__);
    auto* pendingPtr = GuestFieldPtr<NpCallout*>(context, offsetof(NpCalloutContext, pending));
    sceNpMutexLock(&hostState->mutex);
    MutexUnlockGuard unlock(&hostState->mutex);
    if (hostState->stopping.load(std::memory_order_acquire)) return NP_ERROR_NOT_INITIALIZED;
    int removed = 0;
    NpCallout** link = pendingPtr;
    NpCallout* current = nullptr;
    if (!CopyIn(&current, link, sizeof(current))) GuestFault_nid_no_patch(__func__);
    while (current != nullptr) {
        const auto node = LoadGuestOrFault<NpCallout>(current, __func__);
        if (current == callout) {
            StoreGuestOrFault(link, &node.next, sizeof(node.next), __func__);
            removed = 1;
            break;
        }
        link = GuestFieldPtr<NpCallout*>(current, offsetof(NpCallout, next));
        current = node.next;
    }
    unlock.Release();
    if (wasPending != nullptr && !CopyOut(wasPending, &removed, sizeof(removed))) return NP_ERROR_INVALID_ARGUMENT;
    return 0;
}

std::uint32_t APS5_VABI sceNpGetRandom(void) {
    std::lock_guard lock(g_randomMutex);
    return static_cast<std::uint32_t>(g_random());
}

int APS5_VABI sceNpUtilCmpAccountId(std::uint64_t left, std::uint64_t right) {
    return left != right ? 1 : 0;
}

int APS5_VABI sceNpCmpNpId(const void* npId1, const void* npId2) {
    if (!npId1 || !npId2) return NP_ERROR_NULL_ARGUMENT;
    NpIdFull leftId {};
    NpIdFull rightId {};
    const bool copied = GuestCopyIn_nid_no_patch(&leftId, npId1, sizeof(leftId)) && GuestCopyIn_nid_no_patch(&rightId, npId2, sizeof(rightId));
    if (!copied) return NP_ERROR_NULL_ARGUMENT;
    const auto* left = reinterpret_cast<const std::uint8_t*>(&leftId);
    const auto* right = reinterpret_cast<const std::uint8_t*>(&rightId);
    if (left[NP_ID_TERMINATOR_FLAG_OFFSET] != 1 || right[NP_ID_TERMINATOR_FLAG_OFFSET] != 1) return NP_ERROR_INVALID_NP_ID;
    if (std::strncmp(leftId.handle.data, rightId.handle.data, NP_ONLINE_ID_MAX) != 0) return NP_ERROR_ONLINE_ID_MISMATCH;
    if (NpIdWord(left, NP_ID_OPT_OFFSET) != NpIdWord(right, NP_ID_OPT_OFFSET)) return NP_ERROR_ONLINE_ID_MISMATCH;
    if (NpIdWord(left, NP_ID_PLATFORM_OFFSET) == NpIdWord(right, NP_ID_PLATFORM_OFFSET)) return 0;
    if (left[NP_ID_PLATFORM_OFFSET] == 0 || right[NP_ID_PLATFORM_OFFSET] == 0) return 0;
    return NP_ERROR_ONLINE_ID_MISMATCH;
}

bool APS5_VABI sceNpIntIsOnlineIdString(const char* text) {
    if (text == nullptr) return false;
    std::string copy;
    const ErrnoGuard guard;
    if (CopyGuestString_nid_no_patch(text, NP_ONLINE_ID_MAX + 1, copy) != 0) return false;
    return IsOnlineIdText(copy.c_str());
}

int APS5_VABI sceNpUtilGetNpLanguageCode(int language, char* code) {
    const NpLanguageCodes* codes = FindLanguageCodes(language);
    if (codes == nullptr || code == nullptr) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    char localCode[NP_LANGUAGE_CODE_SIZE]{};
    CopyText(localCode, codes->code, NP_LANGUAGE_CODE_SIZE);
    const bool copied = GuestCopyOut_nid_no_patch(code, localCode, NP_LANGUAGE_CODE_SIZE);
    if (!copied) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    return 0;
}

int APS5_VABI sceNpUtilGetNpLanguageCode2(int language, char* tag) {
    const NpLanguageCodes* codes = FindLanguageCodes(language);
    if (codes == nullptr || tag == nullptr) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    char localTag[NP_LANGUAGE_CODE2_SIZE]{};
    CopyText(localTag, codes->tag, NP_LANGUAGE_CODE2_SIZE);
    const bool copied = GuestCopyOut_nid_no_patch(tag, localTag, NP_LANGUAGE_CODE2_SIZE);
    if (!copied) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    return 0;
}

const char* APS5_VABI sceNpUtilGetNpLanguageCodeStr(int language) {
    const NpLanguageCodes* codes = FindLanguageCodes(language);
    return codes != nullptr ? codes->code : nullptr;
}

const char* APS5_VABI sceNpUtilGetNpLanguageCode2Str(int language) {
    const NpLanguageCodes* codes = FindLanguageCodes(language);
    return codes != nullptr ? codes->tag : nullptr;
}

std::uint32_t APS5_VABI sceNpDbgAssignDebugId(void) {
    std::uint32_t id = g_debugIds.fetch_add(1) + 1;
    if (id == 0) id = g_debugIds.fetch_add(1) + 1;
    return id;
}

int APS5_VABI sceNpUtilBuildTitleId(const NpTitleIdParts* parts, char* titleId, std::size_t size) {
    if (parts == nullptr || titleId == nullptr) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    if (size < NP_TITLE_ID_SIZE) return NP_UTIL_ERROR_BUFFER_TOO_SMALL;
    NpTitleIdParts localParts{};
    const int savedErrno = errno;
    const bool read = GuestCopyIn_nid_no_patch(&localParts, parts, sizeof(localParts));
    errno = savedErrno;
    if (!read) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    if (localParts.index > NP_TITLE_ID_INDEX_MAX) return NP_UTIL_ERROR_OUT_OF_RANGE;
    char localTitleId[NP_TITLE_ID_SIZE] = {};
    std::memcpy(localTitleId, localParts.id, sizeof(localParts.id));
    localTitleId[9] = '_';
    localTitleId[10] = static_cast<char>('0' + localParts.index / 10);
    localTitleId[11] = static_cast<char>('0' + localParts.index % 10);
    localTitleId[12] = '\0';
    const bool written = GuestCopyOut_nid_no_patch(titleId, localTitleId, sizeof(localTitleId));
    errno = savedErrno;
    if (!written) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    return 0;
}

void APS5_VABI sceNpDbgDumpBinary(const void* data, std::size_t size) {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (std::size_t line = 0; line < size; line += NP_DUMP_LINE_BYTES) {
        const std::size_t count = std::min(NP_DUMP_LINE_BYTES, size - line);
        std::uint8_t copied[NP_DUMP_LINE_BYTES]{};
        if (!CopyIn(copied, bytes + line, count)) break;
        for (std::size_t i = 0; i < NP_DUMP_LINE_BYTES; ++i) {
            if (i < count) {
                std::printf("%02x", copied[i]);
            } else {
                std::printf("  ");
            }
            if ((i & 1) != 0) std::putchar(' ');
        }
        std::putchar(' ');
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint8_t c = copied[i];
            std::putchar(c >= 0x20 && c <= 0x7E ? c : '.');
        }
        std::putchar('\n');
    }
    std::putchar('\n');
}

void APS5_VABI _ZN3sce2np9SemaphoreC1Ev(NpSemaphoreObject* self) {
    const NpSemaphoreObject local{&NpSemaphoreVtable[2], nullptr, 0};
    StoreGuestOrFault(self, &local, sizeof(local), __func__);
}

void APS5_VABI _ZN3sce2np9SemaphoreC2Ev(NpSemaphoreObject* self) {
    _ZN3sce2np9SemaphoreC1Ev(self);
}

void APS5_VABI _ZN3sce2np9SemaphoreD1Ev(NpSemaphoreObject* self) {
    const auto local = LoadGuestOrFault<NpSemaphoreObject>(self, __func__);
    const void* const* const vtable = &NpSemaphoreVtable[2];
    StoreGuestOrFault(GuestFieldPtr<const void* const*>(self, offsetof(NpSemaphoreObject, vtable)), &vtable, sizeof(vtable), __func__);
    if (local.state == NP_SEMAPHORE_OPENED) NotImplemented_nid_no_patch("sce::np::Semaphore: closing an opened semaphore (sceKernelCloseSema)");
    else if (local.state == NP_SEMAPHORE_CREATED) sceKernelDeleteSema(local.sema);
}

void APS5_VABI _ZN3sce2np9SemaphoreD2Ev(NpSemaphoreObject* self) {
    _ZN3sce2np9SemaphoreD1Ev(self);
}

void APS5_VABI _ZN3sce2np9SemaphoreD0Ev(NpSemaphoreObject* self) {
    auto local = LoadGuestOrFault<NpSemaphoreObject>(self, __func__);
    const void* const* const vtable = &NpSemaphoreVtable[2];
    StoreGuestOrFault(GuestFieldPtr<const void* const*>(self, offsetof(NpSemaphoreObject, vtable)), &vtable, sizeof(vtable), __func__);
    ReleaseSemaphore(&local);
    _ZN3sce2np6ObjectdlEPv(self);
}

bool APS5_VABI _ZNK3sce2np9Semaphore6IsInitEv(const NpSemaphoreObject* self) {
    return LoadGuestOrFault<NpSemaphoreObject>(self, __func__).state != 0;
}

int APS5_VABI _ZN3sce2np9Semaphore6CreateEiiPKc(NpSemaphoreObject* self, int initial, int maximum, const char* name) {
    auto local = LoadGuestOrFault<NpSemaphoreObject>(self, __func__);
    if (local.state != 0) return NP_ERROR_OBJECT_ALREADY_INITIALIZED;
    RequireGuestWritable(self, sizeof(*self), __func__);
    KernelSema sema = nullptr;
    const int result = sceNpCreateSema(&sema, 0, initial, maximum, name);
    if (result < 0) return result;
    local.sema = sema;
    local.state = NP_SEMAPHORE_CREATED;
    if (!CopyOut(self, &local, sizeof(local))) {
        sceNpDeleteSema(sema);
        GuestFault_nid_no_patch(__func__);
    }
    return 0;
}

int APS5_VABI _ZN3sce2np9Semaphore4OpenEPKc(NpSemaphoreObject* self, const char*) {
    if (LoadGuestOrFault<NpSemaphoreObject>(self, __func__).state != 0) return NP_ERROR_OBJECT_ALREADY_INITIALIZED;
    NotImplemented_nid_no_patch("sce::np::Semaphore::Open: opening a named semaphore (sceKernelOpenSema)");
    return 0;
}

void APS5_VABI _ZN3sce2np9Semaphore7DestroyEv(NpSemaphoreObject* self) {
    auto local = LoadGuestOrFault<NpSemaphoreObject>(self, __func__);
    RequireGuestWritable(self, sizeof(*self), __func__);
    ReleaseSemaphore(&local);
    const std::int32_t state = 0;
    StoreGuestOrFault(GuestFieldPtr<std::int32_t>(self, offsetof(NpSemaphoreObject, state)), &state, sizeof(state), __func__);
}

int APS5_VABI _ZN3sce2np9Semaphore4WaitEj(NpSemaphoreObject* self, std::uint32_t usec) {
    const auto local = LoadGuestOrFault<NpSemaphoreObject>(self, __func__);
    RequireSemaphoreInit(&local);
    KernelUseconds timeout = usec;
    return NpResult(sceNpWaitSema(local.sema, usec != 0 ? &timeout : nullptr));
}

int APS5_VABI _ZN3sce2np9Semaphore6SignalEv(NpSemaphoreObject* self) {
    const auto local = LoadGuestOrFault<NpSemaphoreObject>(self, __func__);
    RequireSemaphoreInit(&local);
    return NpResult(sceNpSignalSema(local.sema));
}
void APS5_VABI _ZN3sce2np5MutexC1Ev(NpMutexObject* self) {
    const NpMutexObject local{&NpMutexVtable[2], nullptr, false};
    StoreGuestOrFault(self, &local, sizeof(local), __func__);
}

void APS5_VABI _ZN3sce2np5MutexC2Ev(NpMutexObject* self) {
    _ZN3sce2np5MutexC1Ev(self);
}

void APS5_VABI _ZN3sce2np5Mutex4dtorEv(NpMutexObject* self) {
    const auto local = LoadGuestOrFault<NpMutexObject>(self, __func__);
    if (local.isInit) {
        RequireGuestWritable(self, sizeof(*self), __func__);
        scePthreadMutexDestroy(GuestFieldPtr<PthreadMutex>(self, offsetof(NpMutexObject, mutex)));
    }
}

void APS5_VABI _ZN3sce2np5MutexD1Ev(NpMutexObject* self) {
    const void* const* const vtable = &NpMutexVtable[2];
    StoreGuestOrFault(GuestFieldPtr<const void* const*>(self, offsetof(NpMutexObject, vtable)), &vtable, sizeof(vtable), __func__);
    _ZN3sce2np5Mutex4dtorEv(self);
}

void APS5_VABI _ZN3sce2np5MutexD2Ev(NpMutexObject* self) {
    _ZN3sce2np5MutexD1Ev(self);
}

void APS5_VABI _ZN3sce2np5MutexD0Ev(NpMutexObject* self) {
    const auto local = LoadGuestOrFault<NpMutexObject>(self, __func__);
    const void* const* const vtable = &NpMutexVtable[2];
    StoreGuestOrFault(GuestFieldPtr<const void* const*>(self, offsetof(NpMutexObject, vtable)), &vtable, sizeof(vtable), __func__);
    if (local.isInit) {
        RequireGuestWritable(self, sizeof(*self), __func__);
        sceNpMutexDestroy(GuestFieldPtr<PthreadMutex>(self, offsetof(NpMutexObject, mutex)));
    }
    _ZN3sce2np6ObjectdlEPv(self);
}

void APS5_VABI _ZN3sce2np5Mutex4ctorEv(NpMutexObject* self) {
    const bool isInit = false;
    StoreGuestOrFault(GuestFieldPtr<bool>(self, offsetof(NpMutexObject, isInit)), &isInit, sizeof(isInit), __func__);
}

int APS5_VABI _ZN3sce2np5Mutex4InitEPKcj(NpMutexObject* self, const char* name, std::uint32_t flags) {
    const auto local = LoadGuestOrFault<NpMutexObject>(self, __func__);
    if (local.isInit) return NP_ERROR_OBJECT_ALREADY_INITIALIZED;
    RequireGuestWritable(self, sizeof(*self), __func__);
    auto* mutexPtr = GuestFieldPtr<PthreadMutex>(self, offsetof(NpMutexObject, mutex));
    const int result = sceNpMutexInit(mutexPtr, name, flags & 1);
    if (result < 0) return result;
    const bool isInit = true;
    if (!CopyOut(GuestFieldPtr<bool>(self, offsetof(NpMutexObject, isInit)), &isInit, sizeof(isInit))) {
        sceNpMutexDestroy(mutexPtr);
        GuestFault_nid_no_patch(__func__);
    }
    return 0;
}

void APS5_VABI _ZN3sce2np5Mutex7DestroyEv(NpMutexObject* self) {
    const auto local = LoadGuestOrFault<NpMutexObject>(self, __func__);
    RequireGuestWritable(self, sizeof(*self), __func__);
    if (local.isInit) sceNpMutexDestroy(GuestFieldPtr<PthreadMutex>(self, offsetof(NpMutexObject, mutex)));
    const bool isInit = false;
    StoreGuestOrFault(GuestFieldPtr<bool>(self, offsetof(NpMutexObject, isInit)), &isInit, sizeof(isInit), __func__);
}

bool APS5_VABI _ZN3sce2np5Mutex7TryLockEv(NpMutexObject* self) {
    const auto local = LoadGuestOrFault<NpMutexObject>(self, __func__);
    RequireMutexInit(&local, "sce::np::Mutex::TryLock");
    const int result = sceNpMutexTryLock(GuestFieldPtr<PthreadMutex>(self, offsetof(NpMutexObject, mutex)));
    if (result == NP_ERROR_MUTEX_BUSY) return false;
    RequireMutexResult(result, "sce::np::Mutex::TryLock");
    return true;
}

void APS5_VABI _ZN3sce2np5Mutex4LockEv(NpMutexObject* self) {
    const auto local = LoadGuestOrFault<NpMutexObject>(self, __func__);
    RequireMutexInit(&local, "sce::np::Mutex::Lock");
    RequireMutexResult(sceNpMutexLock(GuestFieldPtr<PthreadMutex>(self, offsetof(NpMutexObject, mutex))), "sce::np::Mutex::Lock");
}

void APS5_VABI _ZN3sce2np5Mutex6UnlockEv(NpMutexObject* self) {
    const auto local = LoadGuestOrFault<NpMutexObject>(self, __func__);
    RequireMutexInit(&local, "sce::np::Mutex::Unlock");
    RequireMutexResult(sceNpMutexUnlock(GuestFieldPtr<PthreadMutex>(self, offsetof(NpMutexObject, mutex))), "sce::np::Mutex::Unlock");
}

void APS5_VABI _ZN3sce2np4CondC1Ev(NpCondObject* self) {
    const NpCondObject local{&NpCondVtable[2], nullptr, nullptr};
    StoreGuestOrFault(self, &local, sizeof(local), __func__);
}

void APS5_VABI _ZN3sce2np4CondC2Ev(NpCondObject* self) {
    _ZN3sce2np4CondC1Ev(self);
}

void APS5_VABI _ZN3sce2np4Cond4dtorEv(NpCondObject* self) {
    const auto local = LoadGuestOrFault<NpCondObject>(self, __func__);
    if (local.mutex != nullptr) {
        RequireGuestWritable(self, sizeof(*self), __func__);
        scePthreadCondDestroy(GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond)));
    }
}

void APS5_VABI _ZN3sce2np4CondD1Ev(NpCondObject* self) {
    const void* const* const vtable = &NpCondVtable[2];
    StoreGuestOrFault(GuestFieldPtr<const void* const*>(self, offsetof(NpCondObject, vtable)), &vtable, sizeof(vtable), __func__);
    _ZN3sce2np4Cond4dtorEv(self);
}

void APS5_VABI _ZN3sce2np4CondD2Ev(NpCondObject* self) {
    _ZN3sce2np4CondD1Ev(self);
}

void APS5_VABI _ZN3sce2np4CondD0Ev(NpCondObject* self) {
    const auto local = LoadGuestOrFault<NpCondObject>(self, __func__);
    const void* const* const vtable = &NpCondVtable[2];
    StoreGuestOrFault(GuestFieldPtr<const void* const*>(self, offsetof(NpCondObject, vtable)), &vtable, sizeof(vtable), __func__);
    if (local.mutex != nullptr) {
        RequireGuestWritable(self, sizeof(*self), __func__);
        sceNpCondDestroy(GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond)));
    }
    _ZN3sce2np6ObjectdlEPv(self);
}

void APS5_VABI _ZN3sce2np4Cond4ctorEv(NpCondObject* self) {
    const PthreadCond cond = nullptr;
    PthreadMutex* const mutex = nullptr;
    RequireGuestWritable(self, sizeof(*self), __func__);
    StoreGuestOrFault(GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond)), &cond, sizeof(cond), __func__);
    StoreGuestOrFault(GuestFieldPtr<PthreadMutex*>(self, offsetof(NpCondObject, mutex)), &mutex, sizeof(mutex), __func__);
}

bool APS5_VABI _ZNK3sce2np4Cond6IsInitEv(const NpCondObject* self) {
    return LoadGuestOrFault<NpCondObject>(self, __func__).mutex != nullptr;
}

int APS5_VABI _ZN3sce2np4Cond4InitEPKcPNS0_5MutexE(NpCondObject* self, const char* name, NpMutexObject* mutex) {
    const auto local = LoadGuestOrFault<NpCondObject>(self, __func__);
    if (local.mutex != nullptr) return NP_ERROR_OBJECT_ALREADY_INITIALIZED;
    RequireGuestWritable(self, sizeof(*self), __func__);
    auto* condPtr = GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond));
    const int result = sceNpCondInit(condPtr, name, 0);
    if (result < 0) return result;
    auto* mutexPtr = reinterpret_cast<PthreadMutex*>(reinterpret_cast<std::uintptr_t>(mutex) + offsetof(NpMutexObject, mutex));
    if (!CopyOut(GuestFieldPtr<PthreadMutex*>(self, offsetof(NpCondObject, mutex)), &mutexPtr, sizeof(mutexPtr))) {
        sceNpCondDestroy(condPtr);
        GuestFault_nid_no_patch(__func__);
    }
    return 0;
}

void APS5_VABI _ZN3sce2np4Cond7DestroyEv(NpCondObject* self) {
    const auto local = LoadGuestOrFault<NpCondObject>(self, __func__);
    RequireGuestWritable(self, sizeof(*self), __func__);
    if (local.mutex != nullptr) sceNpCondDestroy(GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond)));
    const PthreadCond cond = nullptr;
    PthreadMutex* const mutex = nullptr;
    StoreGuestOrFault(GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond)), &cond, sizeof(cond), __func__);
    StoreGuestOrFault(GuestFieldPtr<PthreadMutex*>(self, offsetof(NpCondObject, mutex)), &mutex, sizeof(mutex), __func__);
}

int APS5_VABI _ZN3sce2np4Cond4WaitEj(NpCondObject* self, std::uint32_t usec) {
    const auto local = LoadGuestOrFault<NpCondObject>(self, __func__);
    return std::min(sceNpCondTimedwait(GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond)), local.mutex, usec), 0);
}

int APS5_VABI _ZN3sce2np4Cond6SignalEv(NpCondObject* self) {
    RequireGuestReadable(self, sizeof(*self), __func__);
    return std::min(sceNpCondSignal(GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond))), 0);
}

int APS5_VABI _ZN3sce2np4Cond9SignalAllEv(NpCondObject* self) {
    RequireGuestReadable(self, sizeof(*self), __func__);
    return std::min(sceNpCondSignalAll(GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond))), 0);
}

int APS5_VABI _ZN3sce2np4Cond8SignalToEP7pthread(NpCondObject* self, Pthread thread) {
    RequireGuestReadable(self, sizeof(*self), __func__);
    return std::min(sceNpCondSignalTo(GuestFieldPtr<PthreadCond>(self, offsetof(NpCondObject, cond)), thread), 0);
}
void APS5_VABI _ZN3sce2np18MemoryStreamReaderC1EPKvm(NpMemoryStreamReader* self, const void* data, std::size_t size) {
    const NpMemoryStreamReader reader {&NpMemoryStreamReaderVtable[2], data, size, 0};
    StoreGuestOrFault(self, &reader, sizeof(reader), __func__);
}

void APS5_VABI _ZN3sce2np18MemoryStreamReaderC2EPKvm(NpMemoryStreamReader* self, const void* data, std::size_t size) {
    _ZN3sce2np18MemoryStreamReaderC1EPKvm(self, data, size);
}

void APS5_VABI _ZN3sce2np18MemoryStreamReaderD1Ev(NpMemoryStreamReader*) {}

void APS5_VABI _ZN3sce2np18MemoryStreamReaderD2Ev(NpMemoryStreamReader*) {}

void APS5_VABI _ZN3sce2np18MemoryStreamReaderD0Ev(NpMemoryStreamReader* self) {
    _ZdlPvm_nid_postfix(self, NP_MEMORY_STREAM_SIZE);
}

int APS5_VABI _ZN3sce2np18MemoryStreamReader4ReadEPNS0_6HandleEPvmPm(NpMemoryStreamReader* self, void*, void* out, std::size_t size, std::size_t* read) {
    NpMemoryStreamReader reader {};
    if (!CopyIn(&reader, self, sizeof(reader)) || !Writable(read, sizeof(*read))) return NP_ERROR_INVALID_ARGUMENT;
    std::size_t count = 0;
    if (reader.position < reader.size) {
        count = std::min(size, reader.size - reader.position);
        if (!Writable(self, sizeof(*self)) || !CopyGuestToGuest(out, static_cast<const std::uint8_t*>(reader.data) + reader.position, count)) return NP_ERROR_INVALID_ARGUMENT;
        reader.position += count;
        if (!CopyOut(self, &reader, sizeof(reader))) return NP_ERROR_INVALID_ARGUMENT;
    }
    if (!CopyOut(read, &count, sizeof(count))) return NP_ERROR_INVALID_ARGUMENT;
    return 0;
}

void APS5_VABI _ZN3sce2np18MemoryStreamWriterC1EPvm(NpMemoryStreamWriter* self, void* data, std::size_t size) {
    const NpMemoryStreamWriter writer {&NpMemoryStreamWriterVtable[2], data, size, 0};
    StoreGuestOrFault(self, &writer, sizeof(writer), __func__);
}

void APS5_VABI _ZN3sce2np18MemoryStreamWriterC2EPvm(NpMemoryStreamWriter* self, void* data, std::size_t size) {
    _ZN3sce2np18MemoryStreamWriterC1EPvm(self, data, size);
}

void APS5_VABI _ZN3sce2np18MemoryStreamWriterD1Ev(NpMemoryStreamWriter*) {}

void APS5_VABI _ZN3sce2np18MemoryStreamWriterD2Ev(NpMemoryStreamWriter*) {}

void APS5_VABI _ZN3sce2np18MemoryStreamWriterD0Ev(NpMemoryStreamWriter* self) {
    _ZdlPvm_nid_postfix(self, NP_MEMORY_STREAM_SIZE);
}

int APS5_VABI _ZN3sce2np18MemoryStreamWriter5WriteEPNS0_6HandleEPKvmPm(NpMemoryStreamWriter* self, void*, const void* data, std::size_t size, std::size_t* written) {
    NpMemoryStreamWriter writer {};
    if (!CopyIn(&writer, self, sizeof(writer)) || !Writable(self, sizeof(*self)) || (written != nullptr && !Writable(written, sizeof(*written)))) {
        return NP_ERROR_INVALID_ARGUMENT;
    }
    if (writer.data != nullptr) {
        const std::size_t room = writer.size == 0 ? 0 : writer.size - writer.position;
        if (room < size) return NP_ERROR_STREAM_BUFFER_TOO_SMALL;
        if (!CopyGuestToGuest(static_cast<std::uint8_t*>(writer.data) + writer.position, data, size)) return NP_ERROR_INVALID_ARGUMENT;
    }
    writer.position += size;
    if (!CopyOut(self, &writer, sizeof(writer))) return NP_ERROR_INVALID_ARGUMENT;
    if (written != nullptr && !CopyOut(written, &size, sizeof(size))) return NP_ERROR_INVALID_ARGUMENT;
    return 0;
}

void APS5_VABI _ZN3sce2np9NpTitleIdC1Ev(NpTitleIdObject* self) {
    const NpTitleIdObject object{&NpTitleIdVtable[2], {}};
    StoreObjectBytes(self, &object, sizeof(object), __func__);
}

void APS5_VABI _ZN3sce2np9NpTitleIdC2Ev(NpTitleIdObject* self) {
    _ZN3sce2np9NpTitleIdC1Ev(self);
}

void APS5_VABI _ZN3sce2np9NpTitleIdC1ERKS1_(NpTitleIdObject* self, const NpTitleIdObject* other) {
    const NpTitleIdObject object{&NpTitleIdVtable[2], LoadTitleId(GuestFieldPtr<const NpTitleId>(other, offsetof(NpTitleIdObject, titleId)), __func__)};
    StoreObjectBytes(self, &object, sizeof(object), __func__);
}

void APS5_VABI _ZN3sce2np9NpTitleIdC2ERKS1_(NpTitleIdObject* self, const NpTitleIdObject* other) {
    _ZN3sce2np9NpTitleIdC1ERKS1_(self, other);
}

void APS5_VABI _ZN3sce2np9NpTitleIdC1ERK12SceNpTitleId(NpTitleIdObject* self, const NpTitleId* titleId) {
    const NpTitleIdObject object{&NpTitleIdVtable[2], LoadTitleId(titleId, __func__)};
    StoreObjectBytes(self, &object, sizeof(object), __func__);
}

void APS5_VABI _ZN3sce2np9NpTitleIdC2ERK12SceNpTitleId(NpTitleIdObject* self, const NpTitleId* titleId) {
    _ZN3sce2np9NpTitleIdC1ERK12SceNpTitleId(self, titleId);
}

void APS5_VABI _ZN3sce2np9NpTitleIdD1Ev(NpTitleIdObject*) {}

void APS5_VABI _ZN3sce2np9NpTitleIdD2Ev(NpTitleIdObject*) {}

void APS5_VABI _ZN3sce2np9NpTitleIdD0Ev(NpTitleIdObject* self) {
    _ZN3sce2np6ObjectdlEPv(self);
}

NpTitleIdObject* APS5_VABI _ZN3sce2np9NpTitleIdaSERKS1_(NpTitleIdObject* self, const NpTitleIdObject* other) {
    const auto titleId = LoadTitleId(GuestFieldPtr<const NpTitleId>(other, offsetof(NpTitleIdObject, titleId)), __func__);
    StoreObjectBytes(GuestFieldPtr<NpTitleId>(self, offsetof(NpTitleIdObject, titleId)), &titleId, sizeof(titleId), __func__);
    return self;
}

void APS5_VABI _ZN3sce2np9NpTitleId5ClearEv(NpTitleIdObject* self) {
    const NpTitleId titleId{};
    StoreObjectBytes(GuestFieldPtr<NpTitleId>(self, offsetof(NpTitleIdObject, titleId)), &titleId, sizeof(titleId), __func__);
}

bool APS5_VABI _ZNK3sce2np9NpTitleId7IsEmptyEv(const NpTitleIdObject* self) {
    return LoadTitleId(GuestFieldPtr<const NpTitleId>(self, offsetof(NpTitleIdObject, titleId)), __func__).data[0] == '\0';
}

bool APS5_VABI _ZNK3sce2np9NpTitleId6EqualsEPKc(const NpTitleIdObject* self, const char* titleId) {
    const auto own = LoadTitleId(GuestFieldPtr<const NpTitleId>(self, offsetof(NpTitleIdObject, titleId)), __func__);
    char text[NP_TITLE_ID_LENGTH + 1]{};
    std::size_t length = 0;
    const bool copied = GuestTextLength(titleId, NP_TITLE_ID_LENGTH, length) && CopyIn(text, titleId, length);
    if (!copied) GuestFault_nid_no_patch(__func__);
    return SameTitleId(own.data, text);
}

bool APS5_VABI _ZNK3sce2np9NpTitleId6EqualsERKS1_(const NpTitleIdObject* self, const NpTitleIdObject* other) {
    return SameTitleId(LoadTitleId(GuestFieldPtr<const NpTitleId>(self, offsetof(NpTitleIdObject, titleId)), __func__).data,
        LoadTitleId(GuestFieldPtr<const NpTitleId>(other, offsetof(NpTitleIdObject, titleId)), __func__).data);
}

bool APS5_VABI _ZNK3sce2np9NpTitleId6EqualsERK12SceNpTitleId(const NpTitleIdObject* self, const NpTitleId* titleId) {
    return SameTitleId(LoadTitleId(GuestFieldPtr<const NpTitleId>(self, offsetof(NpTitleIdObject, titleId)), __func__).data,
        LoadTitleId(titleId, __func__).data);
}

int APS5_VABI _ZN3sce2np9NpTitleId20ConstructFromTitleIdEPS1_PKc(NpTitleIdObject* out, const char* text) {
    std::string copy;
    int error = 0;
    {
        const ErrnoGuard guard;
        error = CopyGuestString_nid_no_patch(text, NP_TITLE_ID_LENGTH + 1, copy);
    }
    if (error == 63) return NP_ERROR_TITLE_ID_INVALID;
    if (error != 0) return NP_ERROR_INVALID_ARGUMENT;
    return StoreTitleId(out, copy.c_str(), copy.size(), NP_TITLE_ID_CODE_LENGTH, __func__);
}

int APS5_VABI _ZN3sce2np9NpTitleId20ConstructFromTitleIdEPS1_PKcm(NpTitleIdObject* out, const char* text, std::size_t length) {
    return StoreTitleId(out, text, length, NP_TITLE_ID_CODE_LENGTH, __func__);
}

int APS5_VABI _ZN3sce2np9NpTitleId5ParseEPS1_PKc(NpTitleIdObject* out, const char* text) {
    std::string copy;
    int error = 0;
    {
        const ErrnoGuard guard;
        error = CopyGuestString_nid_no_patch(text, NP_TITLE_ID_LENGTH + 1, copy);
    }
    if (error == 63) return NP_ERROR_TITLE_ID_INVALID;
    if (error != 0) return NP_ERROR_INVALID_ARGUMENT;
    return StoreTitleId(out, copy.c_str(), copy.size(), NP_TITLE_ID_LENGTH, __func__);
}

int APS5_VABI _ZN3sce2np9NpTitleId5ParseEPS1_PKcm(NpTitleIdObject* out, const char* text, std::size_t length) {
    return StoreTitleId(out, text, length, NP_TITLE_ID_LENGTH, __func__);
}

int APS5_VABI _ZN3sce2np9NpTitleId5BuildERKS1_Pcm(const NpTitleIdObject* titleId, char* text, std::size_t size) {
    if (size <= NP_TITLE_ID_LENGTH) return NP_ERROR_TITLE_ID_BUFFER_TOO_SMALL;
    const auto own = LoadTitleId(GuestFieldPtr<const NpTitleId>(titleId, offsetof(NpTitleIdObject, titleId)), __func__);
    if (!ClearGuestBytes(text, size)) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    if (!CopyOut(text, own.data, NP_TITLE_ID_LENGTH + 1)) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    return 0;
}

bool APS5_VABI _ZN3sce2npeqERKNS0_9NpTitleIdES3_(const NpTitleIdObject* lhs, const NpTitleIdObject* rhs) {
    return SameTitleId(LoadTitleId(GuestFieldPtr<const NpTitleId>(lhs, offsetof(NpTitleIdObject, titleId)), __func__).data,
        LoadTitleId(GuestFieldPtr<const NpTitleId>(rhs, offsetof(NpTitleIdObject, titleId)), __func__).data);
}

bool APS5_VABI _ZN3sce2npeqERKNS0_9NpTitleIdERK12SceNpTitleId(const NpTitleIdObject* lhs, const NpTitleId* rhs) {
    return SameTitleId(LoadTitleId(GuestFieldPtr<const NpTitleId>(lhs, offsetof(NpTitleIdObject, titleId)), __func__).data,
        LoadTitleId(rhs, __func__).data);
}

bool APS5_VABI _ZN3sce2npneERKNS0_9NpTitleIdES3_(const NpTitleIdObject* lhs, const NpTitleIdObject* rhs) {
    return !SameTitleId(LoadTitleId(GuestFieldPtr<const NpTitleId>(lhs, offsetof(NpTitleIdObject, titleId)), __func__).data,
        LoadTitleId(GuestFieldPtr<const NpTitleId>(rhs, offsetof(NpTitleIdObject, titleId)), __func__).data);
}

bool APS5_VABI _ZN3sce2npneERK12SceNpTitleIdRKNS0_9NpTitleIdE(const NpTitleId* lhs, const NpTitleIdObject* rhs) {
    return !SameTitleId(LoadTitleId(lhs, __func__).data,
        LoadTitleId(GuestFieldPtr<const NpTitleId>(rhs, offsetof(NpTitleIdObject, titleId)), __func__).data);
}

bool APS5_VABI _ZN3sce2npneERKNS0_9NpTitleIdERK12SceNpTitleId(const NpTitleIdObject* lhs, const NpTitleId* rhs) {
    return !SameTitleId(LoadTitleId(GuestFieldPtr<const NpTitleId>(lhs, offsetof(NpTitleIdObject, titleId)), __func__).data,
        LoadTitleId(rhs, __func__).data);
}

void APS5_VABI _ZN3sce2np13NpTitleSecretC1Ev(NpTitleSecretObject* self) {
    const NpTitleSecretObject object{&NpTitleSecretVtable[2], {}};
    StoreObjectBytes(self, &object, sizeof(object), __func__);
}

void APS5_VABI _ZN3sce2np13NpTitleSecretC2Ev(NpTitleSecretObject* self) {
    _ZN3sce2np13NpTitleSecretC1Ev(self);
}

void APS5_VABI _ZN3sce2np13NpTitleSecretC1ERKS1_(NpTitleSecretObject* self, const NpTitleSecretObject* other) {
    const NpTitleSecretObject object{&NpTitleSecretVtable[2],
        LoadSecret(GuestFieldPtr<const NpTitleSecret>(other, offsetof(NpTitleSecretObject, secret)), __func__)};
    StoreObjectBytes(self, &object, sizeof(object), __func__);
}

void APS5_VABI _ZN3sce2np13NpTitleSecretC2ERKS1_(NpTitleSecretObject* self, const NpTitleSecretObject* other) {
    _ZN3sce2np13NpTitleSecretC1ERKS1_(self, other);
}

void APS5_VABI _ZN3sce2np13NpTitleSecretC1ERK16SceNpTitleSecret(NpTitleSecretObject* self, const NpTitleSecret* secret) {
    const NpTitleSecretObject object{&NpTitleSecretVtable[2], LoadSecret(secret, __func__)};
    StoreObjectBytes(self, &object, sizeof(object), __func__);
}

void APS5_VABI _ZN3sce2np13NpTitleSecretC2ERK16SceNpTitleSecret(NpTitleSecretObject* self, const NpTitleSecret* secret) {
    _ZN3sce2np13NpTitleSecretC1ERK16SceNpTitleSecret(self, secret);
}

void APS5_VABI _ZN3sce2np13NpTitleSecretC1EPKvm(NpTitleSecretObject* self, const void* data, std::size_t size) {
    const void* const* const vtable = &NpTitleSecretVtable[2];
    StoreObjectBytes(GuestFieldPtr<const void* const*>(self, offsetof(NpTitleSecretObject, vtable)), &vtable, sizeof(vtable), __func__);
    if (size != NP_TITLE_SECRET_SIZE) throw std::invalid_argument("sce::np::NpTitleSecret: the size is not 128");
    const auto secret = LoadSecret(data, __func__);
    StoreObjectBytes(GuestFieldPtr<NpTitleSecret>(self, offsetof(NpTitleSecretObject, secret)), &secret, sizeof(secret), __func__);
}

void APS5_VABI _ZN3sce2np13NpTitleSecretC2EPKvm(NpTitleSecretObject* self, const void* data, std::size_t size) {
    _ZN3sce2np13NpTitleSecretC1EPKvm(self, data, size);
}

void APS5_VABI _ZN3sce2np13NpTitleSecretD1Ev(NpTitleSecretObject*) {}

void APS5_VABI _ZN3sce2np13NpTitleSecretD2Ev(NpTitleSecretObject*) {}

void APS5_VABI _ZN3sce2np13NpTitleSecretD0Ev(NpTitleSecretObject* self) {
    _ZN3sce2np6ObjectdlEPv(self);
}

NpTitleSecretObject* APS5_VABI _ZN3sce2np13NpTitleSecretaSERKS1_(NpTitleSecretObject* self, const NpTitleSecretObject* other) {
    const auto secret = LoadSecret(GuestFieldPtr<const NpTitleSecret>(other, offsetof(NpTitleSecretObject, secret)), __func__);
    StoreObjectBytes(GuestFieldPtr<NpTitleSecret>(self, offsetof(NpTitleSecretObject, secret)), &secret, sizeof(secret), __func__);
    return self;
}

int APS5_VABI _ZN3sce2np13NpTitleSecret13SetSecretDataEPvm(NpTitleSecretObject* self, const void* data, std::size_t size) {
    if (size != NP_TITLE_SECRET_SIZE) return NP_ERROR_TITLE_ID_INVALID;
    const auto secret = LoadSecret(data, __func__);
    StoreObjectBytes(GuestFieldPtr<NpTitleSecret>(self, offsetof(NpTitleSecretObject, secret)), &secret, sizeof(secret), __func__);
    return 0;
}

bool APS5_VABI _ZNK3sce2np13NpTitleSecret7IsEmptyEv(const NpTitleSecretObject* self) {
    const NpTitleSecret empty {};
    const auto own = LoadSecret(GuestFieldPtr<const NpTitleSecret>(self, offsetof(NpTitleSecretObject, secret)), __func__);
    return SameTitleSecret(&own, empty.data);
}

bool APS5_VABI _ZNK3sce2np13NpTitleSecret6EqualsEPvm(const NpTitleSecretObject* self, const void* data, std::size_t size) {
    if (size != NP_TITLE_SECRET_SIZE) return false;
    const auto own = LoadSecret(GuestFieldPtr<const NpTitleSecret>(self, offsetof(NpTitleSecretObject, secret)), __func__);
    return SameTitleSecret(&own, LoadSecret(data, __func__).data);
}

bool APS5_VABI _ZNK3sce2np13NpTitleSecret6EqualsERKS1_(const NpTitleSecretObject* self, const NpTitleSecretObject* other) {
    const auto own = LoadSecret(GuestFieldPtr<const NpTitleSecret>(self, offsetof(NpTitleSecretObject, secret)), __func__);
    return SameTitleSecret(&own, LoadSecret(GuestFieldPtr<const NpTitleSecret>(other, offsetof(NpTitleSecretObject, secret)), __func__).data);
}

bool APS5_VABI _ZNK3sce2np13NpTitleSecret6EqualsERK16SceNpTitleSecret(const NpTitleSecretObject* self, const NpTitleSecret* secret) {
    const auto own = LoadSecret(GuestFieldPtr<const NpTitleSecret>(self, offsetof(NpTitleSecretObject, secret)), __func__);
    return SameTitleSecret(&own, LoadSecret(secret, __func__).data);
}

int APS5_VABI _ZN3sce2np13NpTitleSecret8ParseHexEPS1_PKcm(NpTitleSecretObject* out, const char* hex, std::size_t length) {
    return OnlyFailure(sceNpStrnParseHex(hex, length, GuestFieldPtr<std::uint8_t>(out, offsetof(NpTitleSecretObject, secret)), NP_TITLE_SECRET_SIZE));
}

int APS5_VABI _ZN3sce2np13NpTitleSecret8BuildHexERKS1_Pcmb(const NpTitleSecretObject* secret, char* hex, std::size_t size, bool uppercase) {
    return OnlyFailure(sceNpStrBuildHex(hex, size, GuestFieldPtr<const std::uint8_t>(secret, offsetof(NpTitleSecretObject, secret)), NP_TITLE_SECRET_SIZE, uppercase));
}

bool APS5_VABI _ZN3sce2npeqERKNS0_13NpTitleSecretES3_(const NpTitleSecretObject* lhs, const NpTitleSecretObject* rhs) {
    const auto left = LoadSecret(GuestFieldPtr<const NpTitleSecret>(lhs, offsetof(NpTitleSecretObject, secret)), __func__);
    return SameTitleSecret(&left, LoadSecret(GuestFieldPtr<const NpTitleSecret>(rhs, offsetof(NpTitleSecretObject, secret)), __func__).data);
}

bool APS5_VABI _ZN3sce2npeqERK16SceNpTitleSecretRKNS0_13NpTitleSecretE(const NpTitleSecret* lhs, const NpTitleSecretObject* rhs) {
    const auto left = LoadSecret(lhs, __func__);
    return SameTitleSecret(&left, LoadSecret(GuestFieldPtr<const NpTitleSecret>(rhs, offsetof(NpTitleSecretObject, secret)), __func__).data);
}

bool APS5_VABI _ZN3sce2npeqERKNS0_13NpTitleSecretERK16SceNpTitleSecret(const NpTitleSecretObject* lhs, const NpTitleSecret* rhs) {
    const auto left = LoadSecret(GuestFieldPtr<const NpTitleSecret>(lhs, offsetof(NpTitleSecretObject, secret)), __func__);
    return SameTitleSecret(&left, LoadSecret(rhs, __func__).data);
}

bool APS5_VABI _ZN3sce2npneERKNS0_13NpTitleSecretES3_(const NpTitleSecretObject* lhs, const NpTitleSecretObject* rhs) {
    const auto left = LoadSecret(GuestFieldPtr<const NpTitleSecret>(lhs, offsetof(NpTitleSecretObject, secret)), __func__);
    return !SameTitleSecret(&left, LoadSecret(GuestFieldPtr<const NpTitleSecret>(rhs, offsetof(NpTitleSecretObject, secret)), __func__).data);
}

bool APS5_VABI _ZN3sce2npneERK16SceNpTitleSecretRKNS0_13NpTitleSecretE(const NpTitleSecret* lhs, const NpTitleSecretObject* rhs) {
    const auto left = LoadSecret(lhs, __func__);
    return !SameTitleSecret(&left, LoadSecret(GuestFieldPtr<const NpTitleSecret>(rhs, offsetof(NpTitleSecretObject, secret)), __func__).data);
}

int APS5_VABI _ZN3sce2np12StreamReader4ReadEPNS0_6HandleEPNS0_9StreamCtxEPvmPm(NpStreamReader* self, void* handle, NpStreamCtx* ctx, void* out, std::size_t size, std::size_t* read) {
    int result = StreamRead(self, handle, out, size, read);
    if (result < 0) return result;
    std::size_t count = 0;
    if (ctx != nullptr && !CopyIn(&count, read, sizeof(count))) return NP_ERROR_INVALID_ARGUMENT;
    if (ctx != nullptr) result = StreamNotify(ctx, out, count);
    return result < 0 ? result : 0;
}

int APS5_VABI _ZN3sce2np12StreamReader7ReadAllEPNS0_6HandleEPvmPm(NpStreamReader* self, void* handle, void* out, std::size_t size, std::size_t* read) {
    return ReadAll(self, handle, nullptr, out, size, read);
}

int APS5_VABI _ZN3sce2np12StreamReader7ReadAllEPNS0_6HandleEPNS0_9StreamCtxEPvmPm(NpStreamReader* self, void* handle, NpStreamCtx* ctx, void* out, std::size_t size, std::size_t* read) {
    return ReadAll(self, handle, ctx, out, size, read);
}

int APS5_VABI _ZN3sce2np12StreamReader7SkipAllEPNS0_6HandleEPl(NpStreamReader* self, void* handle, std::int64_t* skipped) {
    return SkipAll(self, handle, nullptr, skipped);
}

int APS5_VABI _ZN3sce2np12StreamReader7SkipAllEPNS0_6HandleEPNS0_9StreamCtxEPl(NpStreamReader* self, void* handle, NpStreamCtx* ctx, std::int64_t* skipped) {
    return SkipAll(self, handle, ctx, skipped);
}

int APS5_VABI _ZN3sce2np12StreamReader8ReadDataEPNS0_6HandleEPvmPm(NpStreamReader* self, void* handle, void* out, std::size_t size, std::size_t* read) {
    return ReadData(self, handle, nullptr, out, size, read);
}

int APS5_VABI _ZN3sce2np12StreamReader8ReadDataEPNS0_6HandleEPNS0_9StreamCtxEPvmPm(NpStreamReader* self, void* handle, NpStreamCtx* ctx, void* out, std::size_t size, std::size_t* read) {
    return ReadData(self, handle, ctx, out, size, read);
}

int APS5_VABI _ZN3sce2np12StreamReader8SkipDataEPNS0_6HandleElPl(NpStreamReader* self, void* handle, std::int64_t size, std::int64_t* skipped) {
    return SkipData(self, handle, nullptr, size, skipped);
}

int APS5_VABI _ZN3sce2np12StreamReader8SkipDataEPNS0_6HandleEPNS0_9StreamCtxElPl(NpStreamReader* self, void* handle, NpStreamCtx* ctx, std::int64_t size, std::int64_t* skipped) {
    return SkipData(self, handle, ctx, size, skipped);
}

int APS5_VABI _ZN3sce2np12StreamWriter15WriteFilledDataEPNS0_6HandleEcl(NpStreamWriter* self, void* handle, char fill, std::int64_t size) {
    return WriteFilledData(self, handle, nullptr, fill, size);
}

int APS5_VABI _ZN3sce2np12StreamWriter15WriteFilledDataEPNS0_6HandleEPNS0_9StreamCtxEcl(NpStreamWriter* self, void* handle, NpStreamCtx* ctx, char fill, std::int64_t size) {
    return WriteFilledData(self, handle, ctx, fill, size);
}

int APS5_VABI _ZN3sce2np12StreamWriter5WriteEPNS0_6HandleEPNS0_9StreamCtxEPKvmPm(NpStreamWriter* self, void* handle, NpStreamCtx* ctx, const void* data, std::size_t size, std::size_t* written) {
    int result = StreamWrite(self, handle, data, size, written);
    if (result < 0) return result;
    std::size_t count = 0;
    if (ctx != nullptr && !CopyIn(&count, written, sizeof(count))) return NP_ERROR_INVALID_ARGUMENT;
    if (ctx != nullptr) result = StreamNotify(ctx, data, count);
    return result < 0 ? result : 0;
}

int APS5_VABI _ZN3sce2np12StreamWriter9WriteDataEPNS0_6HandleEPKvmPm(NpStreamWriter* self, void* handle, const void* data, std::size_t size, std::size_t* written) {
    return WriteData(self, handle, nullptr, data, size, written);
}

int APS5_VABI _ZN3sce2np12StreamWriter9WriteDataEPNS0_6HandleEPNS0_9StreamCtxEPKvmPm(NpStreamWriter* self, void* handle, NpStreamCtx* ctx, const void* data, std::size_t size, std::size_t* written) {
    return WriteData(self, handle, ctx, data, size, written);
}

void APS5_VABI _ZN3sce2np9RefObjectC1Ev(NpRefObject* self) {
    const NpRefObject local{&NpRefObjectVtable[2], 0};
    StoreGuestOrFault(self, &local, sizeof(local), __func__);
}

void APS5_VABI _ZN3sce2np9RefObjectC2Ev(NpRefObject* self) {
    _ZN3sce2np9RefObjectC1Ev(self);
}

void APS5_VABI _ZN3sce2np9RefObjectD1Ev(NpRefObject*) {}

void APS5_VABI _ZN3sce2np9RefObjectD2Ev(NpRefObject*) {}

void APS5_VABI _ZN3sce2np9RefObjectD0Ev(NpRefObject* self) {
    _ZN3sce2np6ObjectdlEPv(self);
}

int APS5_VABI _ZN3sce2np9RefObject6AddRefEv(NpRefObject* self) {
    RequireGuestReadable(self, sizeof(*self), __func__);
    RequireGuestWritable(self, sizeof(*self), __func__);
    return static_cast<int>(static_cast<std::uint32_t>(sceNpAtomicInc32(GuestFieldPtr<std::int32_t>(self, offsetof(NpRefObject, refCount)))) + 1);
}

int APS5_VABI _ZN3sce2np9RefObject7ReleaseEv(NpRefObject* self) {
    using Destroy = void(APS5_VABI*)(NpRefObject*);
    RequireGuestReadable(self, sizeof(*self), __func__);
    RequireGuestWritable(self, sizeof(*self), __func__);
    const int count = static_cast<int>(static_cast<std::uint32_t>(sceNpAtomicDec32(GuestFieldPtr<std::int32_t>(self, offsetof(NpRefObject, refCount)))) - 1);
    if (count == 0) {
        const void* const* vtable = nullptr;
        void* destroyPtr = nullptr;
        if (!CopyIn(&vtable, GuestFieldPtr<const void* const*>(self, offsetof(NpRefObject, vtable)), sizeof(vtable)) ||
            vtable == nullptr ||
            !CopyIn(&destroyPtr, GuestFieldPtr<const void*>(vtable, sizeof(void*)), sizeof(destroyPtr)) ||
            destroyPtr == nullptr) {
            GuestFault_nid_no_patch(__func__);
        }
        reinterpret_cast<Destroy>(destroyPtr)(self);
    }
    return count;
}

int APS5_VABI sceNpUtilParseTitleId(NpCommunicationId* parts, const char* titleId) {
    if (titleId == nullptr) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    std::string text;
    const int savedErrno = errno;
    const int textError = CopyGuestString_nid_no_patch(titleId, NP_TITLE_ID_SIZE, text);
    errno = savedErrno;
    if (textError == 63) return NP_UTIL_ERROR_OUT_OF_RANGE;
    if (textError != 0) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    const std::size_t length = text.size();
    if (length < 10 || length >= NP_TITLE_ID_SIZE || text[9] != '_') return NP_UTIL_ERROR_OUT_OF_RANGE;
    NpCommunicationId value{};
    std::memcpy(value.data, text.data(), sizeof(value.data));
    value.num = static_cast<std::uint8_t>(std::strtol(text.c_str() + 10, nullptr, 10));
    const bool copied = GuestCopyOut_nid_no_patch(parts, &value, sizeof(value));
    errno = savedErrno;
    if (!copied) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    return 0;
}

void APS5_VABI _ZN3sce2np8NpCommIdC1Ev(NpCommIdObject* self) {
    const NpCommIdObject object{&NpCommIdVtable[2], {}};
    StoreObjectBytes(self, &object, sizeof(object), __func__);
}

void APS5_VABI _ZN3sce2np8NpCommIdC2Ev(NpCommIdObject* self) {
    _ZN3sce2np8NpCommIdC1Ev(self);
}

void APS5_VABI _ZN3sce2np8NpCommIdC1ERKS1_(NpCommIdObject* self, const NpCommIdObject* other) {
    const NpCommIdObject object{&NpCommIdVtable[2], LoadCommId(GuestFieldPtr<const NpCommunicationId>(other, offsetof(NpCommIdObject, commId)), __func__)};
    StoreObjectBytes(self, &object, sizeof(object), __func__);
}

void APS5_VABI _ZN3sce2np8NpCommIdC2ERKS1_(NpCommIdObject* self, const NpCommIdObject* other) {
    _ZN3sce2np8NpCommIdC1ERKS1_(self, other);
}

void APS5_VABI _ZN3sce2np8NpCommIdC1ERK20SceNpCommunicationId(NpCommIdObject* self, const NpCommunicationId* commId) {
    const NpCommIdObject object{&NpCommIdVtable[2], LoadCommId(commId, __func__)};
    StoreObjectBytes(self, &object, sizeof(object), __func__);
}

void APS5_VABI _ZN3sce2np8NpCommIdC2ERK20SceNpCommunicationId(NpCommIdObject* self, const NpCommunicationId* commId) {
    _ZN3sce2np8NpCommIdC1ERK20SceNpCommunicationId(self, commId);
}

void APS5_VABI _ZN3sce2np8NpCommIdD1Ev(NpCommIdObject*) {}

void APS5_VABI _ZN3sce2np8NpCommIdD2Ev(NpCommIdObject*) {}

void APS5_VABI _ZN3sce2np8NpCommIdD0Ev(NpCommIdObject* self) {
    _ZN3sce2np6ObjectdlEPv(self);
}

void APS5_VABI _ZN3sce2np8NpCommId5ClearEv(NpCommIdObject* self) {
    const NpCommunicationId commId{};
    StoreObjectBytes(GuestFieldPtr<NpCommunicationId>(self, offsetof(NpCommIdObject, commId)), &commId, sizeof(commId), __func__);
}

bool APS5_VABI _ZNK3sce2np8NpCommId7IsEmptyEv(const NpCommIdObject* self) {
    const auto commId = LoadCommId(GuestFieldPtr<const NpCommunicationId>(self, offsetof(NpCommIdObject, commId)), __func__);
    return commId.data[0] == '\0' && commId.num == 0;
}

bool APS5_VABI _ZNK3sce2np8NpCommId6EqualsEPKc(const NpCommIdObject* self, const char* guestCommId) {
    std::string copy;
    {
        const ErrnoGuard guard;
        if (CopyGuestString_nid_no_patch(guestCommId, NP_TITLE_ID_LENGTH + 1, copy) != 0) return false;
    }
    const char* const commId = copy.c_str();
    if (copy.size() != NP_TITLE_ID_LENGTH || !IsCommIdText(commId)) return false;
    const auto num = static_cast<std::uint32_t>(std::strtol(commId + 10, nullptr, 10));
    const auto own = LoadCommId(GuestFieldPtr<const NpCommunicationId>(self, offsetof(NpCommIdObject, commId)), __func__);
    return own.num == num && std::strncmp(own.data, commId, sizeof(own.data)) == 0;
}

bool APS5_VABI _ZNK3sce2np8NpCommId6EqualsERKS1_(const NpCommIdObject* self, const NpCommIdObject* other) {
    return SameCommId(LoadCommId(GuestFieldPtr<const NpCommunicationId>(self, offsetof(NpCommIdObject, commId)), __func__),
        LoadCommId(GuestFieldPtr<const NpCommunicationId>(other, offsetof(NpCommIdObject, commId)), __func__));
}

bool APS5_VABI _ZNK3sce2np8NpCommId6EqualsERK20SceNpCommunicationId(const NpCommIdObject* self, const NpCommunicationId* commId) {
    return SameCommId(LoadCommId(GuestFieldPtr<const NpCommunicationId>(self, offsetof(NpCommIdObject, commId)), __func__),
        LoadCommId(commId, __func__));
}

int APS5_VABI _ZN3sce2np8NpCommId5ParseEPS1_PKc(NpCommIdObject* out, const char* text) {
    std::string copy;
    int error = 0;
    {
        const ErrnoGuard guard;
        error = CopyGuestString_nid_no_patch(text, NP_TITLE_ID_LENGTH + 1, copy);
    }
    if (error == 63) return NP_ERROR_TITLE_ID_INVALID;
    if (error != 0) return NP_ERROR_INVALID_ARGUMENT;
    if (copy.size() != NP_TITLE_ID_LENGTH || !IsCommIdText(copy.c_str())) return NP_ERROR_TITLE_ID_INVALID;
    return NpResult(sceNpUtilParseTitleId(GuestFieldPtr<NpCommunicationId>(out, offsetof(NpCommIdObject, commId)), copy.c_str()));
}

int APS5_VABI _ZN3sce2np8NpCommId5ParseEPS1_PKcm(NpCommIdObject* out, const char* text, std::size_t length) {
    if (length != NP_TITLE_ID_LENGTH) return NP_ERROR_TITLE_ID_INVALID;
    char copy[NP_TITLE_ID_LENGTH + 1]{};
    if (!CopyIn(copy, text, NP_TITLE_ID_LENGTH)) return NP_ERROR_INVALID_ARGUMENT;
    if (!IsCommIdText(copy)) return NP_ERROR_TITLE_ID_INVALID;
    return NpResult(sceNpUtilParseTitleId(GuestFieldPtr<NpCommunicationId>(out, offsetof(NpCommIdObject, commId)), copy));
}

int APS5_VABI _ZN3sce2np8NpCommId5BuildERKS1_Pcm(const NpCommIdObject* commId, char* text, std::size_t size) {
    if (!ClearGuestBytes(text, size)) return NP_ERROR_INVALID_ARGUMENT_UTIL;
    return NpResult(sceNpUtilBuildTitleId(GuestFieldPtr<const NpTitleIdParts>(commId, offsetof(NpCommIdObject, commId)), text, size));
}

bool APS5_VABI _ZN3sce2npeqERKNS0_8NpCommIdES3_(const NpCommIdObject* lhs, const NpCommIdObject* rhs) {
    return SameCommId(LoadCommId(GuestFieldPtr<const NpCommunicationId>(lhs, offsetof(NpCommIdObject, commId)), __func__),
        LoadCommId(GuestFieldPtr<const NpCommunicationId>(rhs, offsetof(NpCommIdObject, commId)), __func__));
}

bool APS5_VABI _ZN3sce2npeqERK20SceNpCommunicationIdRKNS0_8NpCommIdE(const NpCommunicationId* lhs, const NpCommIdObject* rhs) {
    return SameCommId(LoadCommId(lhs, __func__),
        LoadCommId(GuestFieldPtr<const NpCommunicationId>(rhs, offsetof(NpCommIdObject, commId)), __func__));
}

bool APS5_VABI _ZN3sce2npeqERKNS0_8NpCommIdERK20SceNpCommunicationId(const NpCommIdObject* lhs, const NpCommunicationId* rhs) {
    return SameCommId(LoadCommId(GuestFieldPtr<const NpCommunicationId>(lhs, offsetof(NpCommIdObject, commId)), __func__),
        LoadCommId(rhs, __func__));
}

bool APS5_VABI _ZN3sce2npneERKNS0_8NpCommIdES3_(const NpCommIdObject* lhs, const NpCommIdObject* rhs) {
    return !SameCommId(LoadCommId(GuestFieldPtr<const NpCommunicationId>(lhs, offsetof(NpCommIdObject, commId)), __func__),
        LoadCommId(GuestFieldPtr<const NpCommunicationId>(rhs, offsetof(NpCommIdObject, commId)), __func__));
}

bool APS5_VABI _ZN3sce2npneERK20SceNpCommunicationIdRKNS0_8NpCommIdE(const NpCommunicationId* lhs, const NpCommIdObject* rhs) {
    return !SameCommId(LoadCommId(lhs, __func__),
        LoadCommId(GuestFieldPtr<const NpCommunicationId>(rhs, offsetof(NpCommIdObject, commId)), __func__));
}

bool APS5_VABI _ZN3sce2npneERKNS0_8NpCommIdERK20SceNpCommunicationId(const NpCommIdObject* lhs, const NpCommunicationId* rhs) {
    return !SameCommId(LoadCommId(GuestFieldPtr<const NpCommunicationId>(lhs, offsetof(NpCommIdObject, commId)), __func__),
        LoadCommId(rhs, __func__));
}

void APS5_VABI _ZN3sce2np9EventFlagC1Ev(NpEventFlagObject* self) {
    const NpEventFlagObject local{&NpEventFlagVtable[2], nullptr, 0};
    StoreGuestOrFault(self, &local, sizeof(local), __func__);
}

void APS5_VABI _ZN3sce2np9EventFlagC2Ev(NpEventFlagObject* self) {
    _ZN3sce2np9EventFlagC1Ev(self);
}

void APS5_VABI _ZN3sce2np9EventFlag4dtorEv(NpEventFlagObject* self) {
    const auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    if (local.state == NP_EVENT_FLAG_OPENED) sceKernelCloseEventFlag(local.flag);
    else if (local.state == NP_EVENT_FLAG_CREATED) sceKernelDeleteEventFlag(local.flag);
}

void APS5_VABI _ZN3sce2np9EventFlagD1Ev(NpEventFlagObject* self) {
    const void* const* const vtable = &NpEventFlagVtable[2];
    StoreGuestOrFault(GuestFieldPtr<const void* const*>(self, offsetof(NpEventFlagObject, vtable)), &vtable, sizeof(vtable), __func__);
    _ZN3sce2np9EventFlag4dtorEv(self);
}

void APS5_VABI _ZN3sce2np9EventFlagD2Ev(NpEventFlagObject* self) {
    _ZN3sce2np9EventFlagD1Ev(self);
}

void APS5_VABI _ZN3sce2np9EventFlagD0Ev(NpEventFlagObject* self) {
    const auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    const void* const* const vtable = &NpEventFlagVtable[2];
    StoreGuestOrFault(GuestFieldPtr<const void* const*>(self, offsetof(NpEventFlagObject, vtable)), &vtable, sizeof(vtable), __func__);
    if (local.state == NP_EVENT_FLAG_OPENED) sceNpCloseEventFlag(local.flag);
    else if (local.state == NP_EVENT_FLAG_CREATED) sceNpDeleteEventFlag(local.flag);
    _ZN3sce2np6ObjectdlEPv(self);
}

void APS5_VABI _ZN3sce2np9EventFlag4ctorEv(NpEventFlagObject* self) {
    const std::int32_t state = 0;
    StoreGuestOrFault(GuestFieldPtr<std::int32_t>(self, offsetof(NpEventFlagObject, state)), &state, sizeof(state), __func__);
}

int APS5_VABI _ZN3sce2np9EventFlag6CreateEPKcj(NpEventFlagObject* self, const char* name, std::uint32_t attr) {
    auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    if (local.state != 0) return NP_ERROR_OBJECT_ALREADY_INITIALIZED;
    RequireGuestWritable(self, sizeof(*self), __func__);
    KernelEventFlag flag = nullptr;
    const int result = sceNpCreateEventFlag(&flag, name, attr, 0);
    if (result < 0) return result;
    local.flag = flag;
    local.state = NP_EVENT_FLAG_CREATED;
    if (!CopyOut(self, &local, sizeof(local))) {
        sceNpDeleteEventFlag(flag);
        GuestFault_nid_no_patch(__func__);
    }
    return 0;
}

int APS5_VABI _ZN3sce2np9EventFlag4OpenEPKc(NpEventFlagObject* self, const char* name) {
    auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    if (local.state != 0) return NP_ERROR_OBJECT_ALREADY_INITIALIZED;
    RequireGuestWritable(self, sizeof(*self), __func__);
    KernelEventFlag flag = nullptr;
    const int result = sceNpOpenEventFlag(&flag, name);
    if (result < 0) return result;
    local.flag = flag;
    local.state = NP_EVENT_FLAG_OPENED;
    if (!CopyOut(self, &local, sizeof(local))) {
        sceNpCloseEventFlag(flag);
        GuestFault_nid_no_patch(__func__);
    }
    return 0;
}

void APS5_VABI _ZN3sce2np9EventFlag7DestroyEv(NpEventFlagObject* self) {
    const auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    RequireGuestWritable(self, sizeof(*self), __func__);
    if (local.state == NP_EVENT_FLAG_OPENED) sceNpCloseEventFlag(local.flag);
    else if (local.state == NP_EVENT_FLAG_CREATED) sceNpDeleteEventFlag(local.flag);
    const std::int32_t state = 0;
    StoreGuestOrFault(GuestFieldPtr<std::int32_t>(self, offsetof(NpEventFlagObject, state)), &state, sizeof(state), __func__);
}

int APS5_VABI _ZN3sce2np9EventFlag3SetEm(NpEventFlagObject* self, std::uint64_t pattern) {
    const auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    RequireEventFlagInit(&local, "sce::np::EventFlag::Set: the event flag is not initialized");
    return NpResult(sceKernelSetEventFlag(local.flag, pattern));
}

int APS5_VABI _ZN3sce2np9EventFlag4PollEmjPm(NpEventFlagObject* self, std::uint64_t pattern, std::uint32_t mode, std::uint64_t* result) {
    const auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    RequireEventFlagInit(&local, "sce::np::EventFlag::Poll: the event flag is not initialized");
    return NpResult(sceNpPollEventFlag(local.flag, pattern, mode, result));
}

int APS5_VABI _ZN3sce2np9EventFlag4WaitEmjPmj(NpEventFlagObject* self, std::uint64_t pattern, std::uint32_t mode, std::uint64_t* result, std::uint32_t usec) {
    const auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    RequireEventFlagInit(&local, "sce::np::EventFlag::Wait: the event flag is not initialized");
    KernelUseconds timeout = usec;
    return sceNpWaitEventFlag(local.flag, pattern, mode, result, usec != 0 ? &timeout : nullptr);
}

int APS5_VABI _ZN3sce2np9EventFlag5ClearEm(NpEventFlagObject* self, std::uint64_t pattern) {
    const auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    RequireEventFlagInit(&local, "sce::np::EventFlag::Clear: the event flag is not initialized");
    return NpResult(sceKernelClearEventFlag(local.flag, pattern));
}

int APS5_VABI _ZN3sce2np9EventFlag6CancelEm(NpEventFlagObject* self, std::uint64_t pattern) {
    const auto local = LoadGuestOrFault<NpEventFlagObject>(self, __func__);
    RequireEventFlagInit(&local, "sce::np::EventFlag::Cancel: the event flag is not initialized");
    int waiting = 0;
    return sceNpCancelEventFlag(local.flag, pattern, &waiting);
}

}
