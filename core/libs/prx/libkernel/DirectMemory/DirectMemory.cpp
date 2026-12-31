#include "prx/libkernel/DirectMemory/DirectMemory.hpp"
#include "prx/libkernel/Pthread/include/Pthread.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <functional>
#include <memory>
#include <new>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

struct ScopedPreparedArenaRelease {
    void* handle = nullptr;
    ScopedPreparedArenaRelease() = default;
    ScopedPreparedArenaRelease(const void* pointer, std::size_t bytes)
        : handle(pointer != nullptr && bytes != 0 ? GuestArena::GuestArenaPrepareRelease_nid_no_patch(pointer, bytes) : nullptr) {}
    ~ScopedPreparedArenaRelease() noexcept {
        if (handle != nullptr) GuestArena::GuestArenaDestroyRelease_nid_no_patch(handle);
    }
    ScopedPreparedArenaRelease(const ScopedPreparedArenaRelease&) = delete;
    ScopedPreparedArenaRelease& operator=(const ScopedPreparedArenaRelease&) = delete;
    ScopedPreparedArenaRelease(ScopedPreparedArenaRelease&& other) noexcept
        : handle(std::exchange(other.handle, nullptr)) {}
    ScopedPreparedArenaRelease& operator=(ScopedPreparedArenaRelease&& other) noexcept {
        if (this != &other) {
            if (handle != nullptr) GuestArena::GuestArenaDestroyRelease_nid_no_patch(handle);
            handle = std::exchange(other.handle, nullptr);
        }
        return *this;
    }
    void Commit() noexcept {
        if (handle != nullptr) {
            GuestArena::GuestArenaCommitRelease_nid_no_patch(handle);
            handle = nullptr;
        }
    }
};

[[noreturn]] static void AbortCleanupFailure(const char* where, const void* addr, std::size_t len, const char* detail = nullptr) noexcept {
    if (detail != nullptr && detail[0] != '\0') {
        std::fprintf(stderr, "DirectMemory: %s failed for %p+0x%zx (%s)\n", where, addr, len, detail);
    } else {
        std::fprintf(stderr, "DirectMemory: %s failed for %p+0x%zx\n", where, addr, len);
    }
    std::abort();
}

}

#if defined(__linux__)
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#elif defined(__EMSCRIPTEN__)
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include "prx/libc/include/specifics/linux/ElfTypes.hpp"
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#else
#include <windows.h>
#include "prx/libc/include/WindowsDescriptor.hpp"

static constexpr int PROT_NONE = 0;
static constexpr int PROT_READ = 1;
static constexpr int PROT_WRITE = 2;
static constexpr int PROT_EXEC = 4;
static constexpr int MAP_PRIVATE = 0x02;
static constexpr int MAP_ANONYMOUS = 0x20;
static constexpr int MAP_FIXED = 0x10;
static void* const MAP_FAILED = reinterpret_cast<void*>(-1);

static DWORD WinProtFromPosix(int prot) {
    if (prot == PROT_NONE) return PAGE_NOACCESS;
    if ((prot & PROT_EXEC) && (prot & PROT_WRITE)) return PAGE_EXECUTE_READWRITE;
    if ((prot & PROT_EXEC) && (prot & PROT_READ)) return PAGE_EXECUTE_READ;
    if (prot & PROT_EXEC) return PAGE_EXECUTE;
    if (prot & PROT_WRITE) return PAGE_READWRITE;
    return PAGE_READONLY;
}

// Guest mappings share libc's guest address space arena so they stay inside the PS5 map area.
struct KernelArena {
    static KernelArena& Get() {
        static KernelArena arena;
        return arena;
    }
    bool Contains(const void* pointer, size_t len) const { return GuestArena::GuestArenaContains_nid_postfix(pointer, len); }
    bool Owns(const void* pointer, size_t len) const { return Contains(pointer, len) && !GuestArena::GuestArenaHostRegionOverlaps_nid_postfix(reinterpret_cast<std::uintptr_t>(pointer), len); }
    void* Allocate(size_t len, size_t alignment) { return GuestArena::GuestArenaAllocate_nid_postfix(len, alignment); }
    void MarkUsed(const void* pointer, size_t len) { GuestArena::GuestArenaMarkUsed_nid_postfix(pointer, len); }
    void Release(const void* pointer, size_t len) { GuestArena::GuestArenaRelease_nid_postfix(pointer, len); }
};

static void CommitArenaRange(void* addr, size_t len, DWORD winProt) {
    GuestArena::GuestArenaCommit_nid_postfix(addr, len, winProt, PS5_PAGE_SIZE);
}

static std::mutex g_pastEndLock;
static std::map<std::uintptr_t, std::uintptr_t> g_pastEnd;
static std::atomic<bool> g_pastEndUsed{false};

static void ErasePastEndLocked(std::uintptr_t start, std::uintptr_t end) {
    auto it = g_pastEnd.lower_bound(start);
    if (it != g_pastEnd.begin() && std::prev(it)->second > start) --it;
    while (it != g_pastEnd.end() && it->first < end) {
        const auto rangeStart = it->first;
        const auto rangeEnd = it->second;
        it = g_pastEnd.erase(it);
        if (rangeStart < start) g_pastEnd.emplace(rangeStart, start);
        if (rangeEnd > end) it = g_pastEnd.emplace(end, rangeEnd).first;
    }
}

static std::map<std::uintptr_t, std::uintptr_t>::node_type MakePastEndSplitNode() {
    std::map<std::uintptr_t, std::uintptr_t> tmp;
    return tmp.extract(tmp.emplace(0, 0).first);
}

static void ErasePastEndLockedNoexcept(std::uintptr_t start, std::uintptr_t end, std::map<std::uintptr_t, std::uintptr_t>::node_type& splitNode) noexcept {
    auto it = g_pastEnd.lower_bound(start);
    if (it != g_pastEnd.begin() && std::prev(it)->second > start) --it;
    while (it != g_pastEnd.end() && it->first < end) {
        const auto rangeStart = it->first;
        const auto rangeEnd = it->second;
        if (rangeStart < start && rangeEnd > end) {
            it->second = start;
            splitNode.key() = end;
            splitNode.mapped() = rangeEnd;
            g_pastEnd.insert(std::move(splitNode));
            break;
        }
        if (rangeStart < start) {
            it->second = start;
            ++it;
        } else if (rangeEnd > end) {
            auto node = g_pastEnd.extract(it++);
            node.key() = end;
            g_pastEnd.insert(std::move(node));
            break;
        } else {
            it = g_pastEnd.erase(it);
        }
    }
}

static void ErasePastEndNoexcept(std::uintptr_t start, std::uintptr_t end, std::map<std::uintptr_t, std::uintptr_t>::node_type& splitNode) noexcept {
    if (!g_pastEndUsed.load(std::memory_order_acquire)) return;
    std::lock_guard lock(g_pastEndLock);
    ErasePastEndLockedNoexcept(start, end, splitNode);
}

static void RecordPastEndNoexcept(std::uintptr_t start, std::uintptr_t end, std::map<std::uintptr_t, std::uintptr_t>::node_type& splitNode, std::map<std::uintptr_t, std::uintptr_t>::node_type& newNode) noexcept {
    if (start >= end) return;
    std::lock_guard lock(g_pastEndLock);
    if (g_pastEndUsed.load(std::memory_order_acquire)) {
        ErasePastEndLockedNoexcept(start, end, splitNode);
    }
    newNode.key() = start;
    newNode.mapped() = end;
    g_pastEnd.insert(std::move(newNode));
    g_pastEndUsed.store(true, std::memory_order_release);
}

static void ErasePastEnd(const void* addr, size_t len) {
    if (!g_pastEndUsed.load(std::memory_order_acquire)) return;
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    std::lock_guard lock(g_pastEndLock);
    ErasePastEndLocked(start, start + len);
}

static std::vector<std::pair<std::uintptr_t, std::uintptr_t>> OutsidePastEnd(std::uintptr_t start, std::uintptr_t end) {
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> pieces;
    if (!g_pastEndUsed.load(std::memory_order_acquire)) {
        pieces.emplace_back(start, end);
        return pieces;
    }
    std::lock_guard lock(g_pastEndLock);
    auto cursor = start;
    auto it = g_pastEnd.lower_bound(start);
    if (it != g_pastEnd.begin() && std::prev(it)->second > start) --it;
    for (; it != g_pastEnd.end() && it->first < end; ++it) {
        if (it->first > cursor) pieces.emplace_back(cursor, it->first);
        cursor = std::max(cursor, it->second);
    }
    if (cursor < end) pieces.emplace_back(cursor, end);
    return pieces;
}

void MarkFileMappingPastEnd(void* addr, size_t len) {
    GuestArena::GuestArenaReset_nid_postfix(addr, len);
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    std::lock_guard lock(g_pastEndLock);
    ErasePastEndLocked(start, start + len);
    g_pastEnd.emplace(start, start + len);
    g_pastEndUsed.store(true, std::memory_order_release);
}

bool FileMappingPastEnd(std::uintptr_t address) {
    if (!g_pastEndUsed.load(std::memory_order_acquire)) return false;
    std::lock_guard lock(g_pastEndLock);
    const auto it = g_pastEnd.upper_bound(address);
    return it != g_pastEnd.begin() && std::prev(it)->second > address;
}

static void* mmap_aligned(size_t len, int prot, size_t alignment, std::uintptr_t hint = 0) {
    void* result = GuestArena::GuestArenaAllocateFromHint_nid_postfix(hint, len, alignment);
    if (prot != PROT_NONE) {
        try {
            CommitArenaRange(result, len, WinProtFromPosix(prot));
        } catch (...) {
            try {
                GuestArena::GuestArenaReset_nid_postfix(result, len);
            } catch (const std::exception& error) {
                AbortCleanupFailure("mmap_aligned rollback reset", result, len, error.what());
            } catch (...) {
                AbortCleanupFailure("mmap_aligned rollback reset", result, len);
            }
            if (!GuestArena::GuestArenaReleaseExact_nid_no_patch(result, len)) {
                AbortCleanupFailure("mmap_aligned rollback arena release", result, len);
            }
            throw;
        }
    }
    return result;
}

static void* mmap(void* addr, size_t len, int prot, int flags, int, int) {
    DWORD winProt = WinProtFromPosix(prot);
    if (flags & MAP_FIXED) {
        auto& arena = KernelArena::Get();
        if (arena.Contains(addr, len)) {
            ScopedPreparedArenaRelease arenaRelease(addr, len);
            arena.MarkUsed(addr, len);
            if (prot != PROT_NONE) {
                try {
                    CommitArenaRange(addr, len, winProt);
                } catch (...) {
                    try {
                        GuestArena::GuestArenaReset_nid_postfix(addr, len);
                    } catch (const std::exception& error) {
                        AbortCleanupFailure("mmap rollback reset", addr, len, error.what());
                    } catch (...) {
                        AbortCleanupFailure("mmap rollback reset", addr, len);
                    }
                    arenaRelease.Commit();
                    throw;
                }
            }
            return addr;
        }
        void* result = VirtualAlloc(addr, len, MEM_RESERVE | MEM_COMMIT, winProt);
        if (!result) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualAlloc fixed failed");
        return result;
    }
    return mmap_aligned(len, prot, PS5_PAGE_SIZE);
}

static int munmap(void* addr, size_t len) {
    auto& arena = KernelArena::Get();
    const bool inArena = arena.Contains(addr, len);
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    auto pastEndSplit = MakePastEndSplitNode();
    ScopedPreparedArenaRelease arenaRelease(inArena ? addr : nullptr, inArena ? len : 0);
    if (inArena) GuestArena::GuestArenaReset_nid_postfix(addr, len);
    else if (!VirtualFree(addr, len, MEM_DECOMMIT)) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualFree decommit failed");
    ErasePastEndNoexcept(start, start + len, pastEndSplit);
    arenaRelease.Commit();
    return 0;
}

static int munmap_release(void* addr) {
    if (!VirtualFree(addr, 0, MEM_RELEASE))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualFree release failed");
    return 0;
}

static void CommitReservedPages(void* addr, size_t len) {
    auto cursor = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = cursor + len;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (VirtualQuery(reinterpret_cast<void*>(cursor), &memory, sizeof(memory)) != sizeof(memory))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualQuery failed");
        const auto regionEnd = std::min(end, reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize);
        if (memory.State == MEM_RESERVE && !VirtualAlloc(reinterpret_cast<void*>(cursor), regionEnd - cursor, MEM_COMMIT, PAGE_READWRITE))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualAlloc stack commit failed");
        cursor = regionEnd;
    }
}

static std::uintptr_t AboveStackGuard(std::uintptr_t start, std::uintptr_t end) {
    auto cursor = start;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (VirtualQuery(reinterpret_cast<void*>(cursor), &memory, sizeof(memory)) != sizeof(memory))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualQuery failed");
        if (memory.State != MEM_RESERVE && (memory.State != MEM_COMMIT || (memory.Protect & PAGE_GUARD) == 0)) break;
        cursor = std::min(end, reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize);
    }
    return cursor;
}

static bool AtStackReserveBottom(std::uintptr_t start, std::uintptr_t end) {
    MEMORY_BASIC_INFORMATION memory{};
    if (VirtualQuery(reinterpret_cast<void*>(start), &memory, sizeof(memory)) != sizeof(memory))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualQuery failed");
    return memory.State == MEM_RESERVE && reinterpret_cast<std::uintptr_t>(memory.AllocationBase) == start && reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize > end;
}

static int mprotect(void* addr, size_t len, int prot) {
    struct TrapFence {
        void* addr;
        size_t len;
        TrapFence(void* fencedAddr, size_t fencedLen) : addr(fencedAddr), len(fencedLen) { GuestWriteWatch::GuestWriteWatchBeginHostWrite_nid_postfix(addr, len); }
        ~TrapFence() { GuestWriteWatch::GuestWriteWatchEndHostWrite_nid_postfix(addr, len); }
    } const fence(addr, len);
    GuestArena::GuestArenaSetProtection_nid_postfix(reinterpret_cast<std::uintptr_t>(addr), len, WinProtFromPosix(prot));
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    for (const auto& [pieceStart, end] : OutsidePastEnd(start, start + len)) {
        auto* piece = reinterpret_cast<void*>(pieceStart);
        if (prot != PROT_NONE && KernelArena::Get().Owns(piece, end - pieceStart)) {
            CommitArenaRange(piece, end - pieceStart, WinProtFromPosix(prot));
            continue;
        }
        auto cursor = pieceStart;
        while (cursor < end) {
            MEMORY_BASIC_INFORMATION memory{};
            if (VirtualQuery(reinterpret_cast<void*>(cursor), &memory, sizeof(memory)) != sizeof(memory))
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualQuery failed");
            const auto regionEnd = std::min(end, reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize);
            if (memory.State == MEM_COMMIT) {
                DWORD old;
                if (!VirtualProtect(reinterpret_cast<void*>(cursor), regionEnd - cursor, WinProtFromPosix(prot), &old))
                    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualProtect failed");
            } else if (prot != PROT_NONE) {
                throw std::runtime_error("mprotect of uncommitted memory outside the guest arena");
            }
            cursor = regionEnd;
        }
    }
    return 0;
}
#endif

#if defined(__linux__)
static void MapUnmappedPages(void* addr, size_t len) {
    constexpr std::uintptr_t hostPage = 0x1000;
    auto cursor = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = cursor + len;
    const auto half = [&](std::size_t bytes) { return std::max<std::size_t>(hostPage, (bytes / 2) & ~(hostPage - 1)); };
    while (cursor < end) {
        auto* run = reinterpret_cast<void*>(cursor);
        auto bytes = static_cast<std::size_t>(end - cursor);
        if (::msync(run, hostPage, MS_ASYNC) == 0) {
            while (bytes > hostPage && ::msync(run, bytes, MS_ASYNC) != 0) bytes = half(bytes);
            cursor += bytes;
            continue;
        }
        void* mapped = MAP_FAILED;
        while ((mapped = ::mmap(run, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0)) == MAP_FAILED && errno == EEXIST && bytes > hostPage) bytes = half(bytes);
        if (mapped != run) {
            const int error = mapped == MAP_FAILED ? errno : EEXIST;
            if (mapped != MAP_FAILED) ::munmap(mapped, bytes);
            throw std::system_error(error, std::generic_category(), "cannot map the unmapped pages of a host stack");
        }
        cursor += bytes;
    }
}
#endif

void UnmapRegistered(GuestAllocations::Mutation& mutation, void* addr, size_t len);

namespace {

constexpr int GuestMapFixedFlag = 0x10;
constexpr int GuestMapNoOverwrite = 0x80;
constexpr int GuestMapNoCoalesce = 0x400000;
constexpr int GuestProtGpuWrite = 0x20;
constexpr int GuestProtGpuReadWrite = 0x30;
constexpr int GuestProtCpuExecute = 0x4;

bool RegistersGpu(int prot, bool zero) {
    return !zero && (prot & GuestProtGpuReadWrite) != 0;
}

#if defined(__linux__)
void* MapAtOrAbove(std::uintptr_t start, size_t len, int prot, size_t alignment) {
    constexpr std::uintptr_t UserLimit = 0x7fff00000000ull;
    for (int attempt = 0; attempt < 8; ++attempt) {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> used;
        std::ifstream maps("/proc/self/maps");
        std::string line;
        while (std::getline(maps, line)) {
            std::istringstream fields(line);
            std::uintptr_t begin = 0, end = 0;
            char dash = 0;
            if (fields >> std::hex >> begin >> dash >> end) used.emplace_back(begin, end);
        }
        std::sort(used.begin(), used.end());
        auto candidate = (start + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
        for (const auto& [begin, end] : used) {
            if (end <= candidate) continue;
            if (begin >= candidate + len) break;
            candidate = (end + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
        }
        if (candidate + len > UserLimit || candidate + len < candidate) throw std::runtime_error("No free range above the mapping address hint");
        void* result = mmap(reinterpret_cast<void*>(candidate), len, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (result != MAP_FAILED) return result;
        if (errno != EEXIST) throw std::system_error(errno, std::generic_category(), "Hinted mmap failed");
    }
    throw std::runtime_error("Hinted mmap kept racing with other mappings");
}
#elif defined(__APPLE__)
void* MapAtOrAbove(std::uintptr_t start, size_t len, int prot, size_t alignment) {
    auto address = static_cast<mach_vm_address_t>(start);
    const auto result = mach_vm_map(mach_task_self(), &address, len, alignment - 1, VM_FLAGS_ANYWHERE, MEMORY_OBJECT_NULL, 0, FALSE, prot, VM_PROT_ALL, VM_INHERIT_DEFAULT);
    if (result != KERN_SUCCESS) throw std::runtime_error(std::string("Hinted mach_vm_map failed: ") + mach_error_string(result));
    if (address < start) {
        mach_vm_deallocate(mach_task_self(), address, len);
        throw std::runtime_error("No free range above the mapping address hint");
    }
    return reinterpret_cast<void*>(address);
}

void* MapFixedNoReplace(void* addr, size_t len, int prot) {
    auto address = reinterpret_cast<mach_vm_address_t>(addr);
    const auto result = mach_vm_map(mach_task_self(), &address, len, 0, VM_FLAGS_FIXED, MEMORY_OBJECT_NULL, 0, FALSE, prot, VM_PROT_ALL, VM_INHERIT_DEFAULT);
    if (result == KERN_NO_SPACE) {
        errno = EEXIST;
        return MAP_FAILED;
    }
    if (result != KERN_SUCCESS) {
        errno = ENOMEM;
        return MAP_FAILED;
    }
    return reinterpret_cast<void*>(address);
}
#endif

void ValidateLength(size_t len) {
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Memory length must be a positive multiple of the guest page size");
    }
}

size_t ValidateAlignment(size_t alignment) {
    if (alignment == 0) return PS5_PAGE_SIZE;
    if (alignment < PS5_PAGE_SIZE || (alignment & (alignment - 1)) != 0) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Memory alignment must be a power of two no smaller than the guest page size");
    }
    return alignment;
}

void ValidateRange(const void* addr, size_t len, size_t alignment) {
    ValidateLength(len);
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    if (!addr || (start & (alignment - 1)) != 0 || len > std::numeric_limits<std::uintptr_t>::max() - start) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Invalid memory address, alignment or range");
    }
}

int LinuxProtFromSce(int prot) {
    if ((prot & ~0x3F7) != 0) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Unsupported memory protection bits: " + std::to_string(prot));
    }
    int result = PROT_NONE;
    if (prot & 0x113) result |= PROT_READ;
    if (prot & 0x222) result |= PROT_READ | PROT_WRITE;
    if (prot & 4) result |= PROT_READ | PROT_EXEC;
    return result;
}

bool TraceEnabled() {
    static const bool enabled = std::getenv("APS5_TRACE_MEMORY") != nullptr;
    return enabled;
}

void Trace(const char* format, ...) {
    if (!TraceEnabled()) return;
    va_list args;
    va_start(args, format);
#ifdef _WIN32
    _lock_file(stderr);
#else
    flockfile(stderr);
#endif
    std::fprintf(stderr, "[memory] ");
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
#ifdef _WIN32
    _unlock_file(stderr);
#else
    funlockfile(stderr);
#endif
    va_end(args);
}

#if defined(__linux__)
int PhysicalFile() {
    static const int file = [] {
        const int created = memfd_create("direct memory", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        if (created < 0) throw std::system_error(errno, std::generic_category(), "create direct memory backing");
        if (ftruncate(created, static_cast<off_t>(DIRECT_MEMORY_SIZE)) != 0 || fcntl(created, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW) != 0) {
            const int error = errno;
            ::close(created);
            throw std::system_error(error, std::generic_category(), "size direct memory backing");
        }
        return created;
    }();
    return file;
}

std::byte* PhysicalView() {
    static std::byte* const view = []() -> std::byte* {
        const int previousErrno = errno;
        void* mapped = ::mmap(nullptr, DIRECT_MEMORY_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, PhysicalFile(), 0);
        if (mapped == MAP_FAILED) {
            errno = previousErrno;
            return nullptr;
        }
        ::madvise(mapped, DIRECT_MEMORY_SIZE, MADV_DONTDUMP);
        return static_cast<std::byte*>(mapped);
    }();
    return view;
}

void ZeroPhysicalRun(std::uint64_t offset, std::size_t bytes) {
    if (auto* view = PhysicalView()) {
        std::memset(view + offset, 0, bytes);
        return;
    }
    void* mapped = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, PhysicalFile(), static_cast<off_t>(offset));
    if (mapped == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "map reused direct memory");
    std::memset(mapped, 0, bytes);
    ::munmap(mapped, bytes);
}

std::vector<bool>& PhysicalUsed();

void ZeroReusedPhysical(std::uint64_t start, std::size_t bytes) {
    const auto first = start / PS5_PAGE_SIZE;
    const auto count = bytes / PS5_PAGE_SIZE;
    for (std::size_t page = 0; page < count;) {
        if (!PhysicalUsed()[first + page]) {
            PhysicalUsed()[first + page] = true;
            ++page;
            continue;
        }
        std::size_t run = 0;
        while (page + run < count && PhysicalUsed()[first + page + run]) ++run;
        ZeroPhysicalRun((first + page) * PS5_PAGE_SIZE, run * PS5_PAGE_SIZE);
        page += run;
    }
}
#endif

#ifdef _WIN32
bool SectionPoolEnabled() {
    static const bool enabled = std::getenv("APS5_NO_DIRECT_MEMORY_SECTION_POOL") == nullptr;
    return enabled;
}

class SectionPool {
public:
    static SectionPool& Get() {
        static auto* pool = new SectionPool;
        return *pool;
    }

    HANDLE Take(std::size_t bytes) {
        std::lock_guard lock(mutex);
        const auto found = sections.find(bytes);
        if (found == sections.end() || found->second.empty()) return nullptr;
        const auto section = found->second.back();
        found->second.pop_back();
        --count;
        pooledBytes -= bytes;
        return section;
    }

    bool Keep(HANDLE section, std::size_t bytes) noexcept {
        if (bytes > MaxSectionBytes) return false;
        std::lock_guard lock(mutex);
        if (count == MaxSections || bytes > MaxPooledBytes - pooledBytes) return false;
        try {
            sections[bytes].push_back(section);
        } catch (const std::bad_alloc&) {
            return false;
        }
        ++count;
        pooledBytes += bytes;
        return true;
    }

private:
    static constexpr std::size_t MaxSections = 256;
    static constexpr std::size_t MaxSectionBytes = 16u << 20;
    static constexpr std::size_t MaxPooledBytes = 256u << 20;
    std::mutex mutex;
    std::map<std::size_t, std::vector<HANDLE>> sections;
    std::size_t count = 0;
    std::size_t pooledBytes = 0;
};
#endif

class PhysicalBacking {
public:
    PhysicalBacking(std::size_t bytes, std::uint64_t start) : bytes(bytes) {
#if defined(__EMSCRIPTEN__)
        static_cast<void>(start);
#elif defined(_WIN32)
        static_cast<void>(start);
        const auto size = static_cast<std::uint64_t>(bytes);
        if (SectionPoolEnabled()) section = SectionPool::Get().Take(bytes);
        if (!section) section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE | SEC_RESERVE, static_cast<DWORD>(size >> 32), static_cast<DWORD>(size), nullptr);
        if (!section) {
            const auto error = static_cast<int>(GetLastError());
            char message[96];
            std::snprintf(message, sizeof(message), "create direct memory backing of 0x%llx bytes (%llu MiB)", static_cast<unsigned long long>(size), static_cast<unsigned long long>((size + 0xFFFFF) >> 20));
            throw std::system_error(error, std::system_category(), message);
        }
#elif defined(__APPLE__)
        static_cast<void>(start);
        memory_object_size_t size = bytes;
        const auto result = mach_make_memory_entry_64(mach_task_self(), &size, 0, MAP_MEM_NAMED_CREATE | VM_PROT_ALL, &entry, MACH_PORT_NULL);
        if (result != KERN_SUCCESS) throw std::runtime_error(std::string("create direct memory backing: ") + mach_error_string(result));
#else
        file = PhysicalFile();
        fileOffset = start;
        ZeroReusedPhysical(start, bytes);
#endif
    }

#if defined(__linux__)
    int File() const { return file; }
    void* HostWriteData(std::uint64_t offset, std::size_t length) {
        if (offset > bytes || length > bytes - offset) return nullptr;
        if (hostWriteView == nullptr) {
            auto* mapped = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, file, static_cast<off_t>(fileOffset));
            if (mapped == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "Direct memory write view mmap failed");
            hostWriteView = mapped;
        }
        return static_cast<std::byte*>(hostWriteView) + offset;
    }
    std::uint64_t FileOffset() const { return fileOffset; }
#endif

    ~PhysicalBacking() {
#if defined(__EMSCRIPTEN__)
#elif defined(_WIN32)
        if (!SectionPoolEnabled()) {
            GuestArena::GuestArenaForgetSection_nid_postfix(section);
            CloseHandle(section);
        } else if (!GuestArena::GuestArenaForgetReusableSection_nid_no_patch(section) || !SectionPool::Get().Keep(section, bytes)) {
            CloseHandle(section);
        }
#elif defined(__APPLE__)
        mach_port_deallocate(mach_task_self(), entry);
#else
        if (hostWriteView != nullptr) ::munmap(hostWriteView, bytes);
#endif
    }

    PhysicalBacking(const PhysicalBacking&) = delete;
    PhysicalBacking& operator=(const PhysicalBacking&) = delete;

    void Map(std::uintptr_t address, std::size_t bytes, std::uint64_t offset, int protection, bool* mutated = nullptr) const {
        if (mutated != nullptr) *mutated = false;
#if defined(__EMSCRIPTEN__)
        static_cast<void>(offset);
        static_cast<void>(protection);
        GuestArena::GuestArenaCommit_nid_postfix(reinterpret_cast<void*>(address), bytes, 0x04, PS5_PAGE_SIZE);
        if (mutated != nullptr) *mutated = true;
#elif defined(_WIN32)
        GuestArena::GuestArenaMapDirectChecked_nid_no_patch(reinterpret_cast<void*>(address), bytes, section, offset, WinProtFromPosix(protection), mutated);
#elif defined(__APPLE__)
        auto target = static_cast<mach_vm_address_t>(address);
        const auto result = mach_vm_map(mach_task_self(), &target, bytes, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, entry, offset, FALSE, protection, VM_PROT_ALL, VM_INHERIT_SHARE);
        if (result != KERN_SUCCESS) throw std::runtime_error(std::string("map direct memory backing: ") + mach_error_string(result));
        if (mutated != nullptr) *mutated = true;
#else
        if (::mmap(reinterpret_cast<void*>(address), bytes, protection, MAP_SHARED | MAP_FIXED, file, static_cast<off_t>(fileOffset + offset)) == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "map direct memory backing");
        if (mutated != nullptr) *mutated = true;
#endif
    }

private:
    std::size_t bytes;
#if defined(__EMSCRIPTEN__)
#elif defined(_WIN32)
    HANDLE section = nullptr;
#elif defined(__APPLE__)
    mach_port_t entry = MACH_PORT_NULL;
#else
    int file = -1;
    void* hostWriteView = nullptr;
    std::uint64_t fileOffset = 0;
#endif
};

struct PhysicalPage {
    std::shared_ptr<PhysicalBacking> backing;
    std::uint64_t offset;
};

struct PhysicalBlock {
    std::uint64_t end;
    std::uint64_t base;
    std::shared_ptr<PhysicalBacking> backing;
};

struct DirectMapping {
    std::uintptr_t end;
    std::uint64_t phys;
    int nativeProtection;
    std::shared_ptr<PhysicalBacking> backing;
};

struct PhysicalSpan {
    std::uint64_t end;
    std::vector<std::uintptr_t> bases;
};

struct ProtectedRange {
    std::uintptr_t end;
    int prot;
    std::uint64_t map = 0;
    bool nativeUnknown = false;
};

struct ProtectionNode {
    std::map<std::uintptr_t, ProtectedRange>::node_type protection;
    std::map<std::uintptr_t, std::uintptr_t>::node_type shared;
};

struct ProtectionLimit {
    std::uint64_t end;
    int prot;
};

struct ReservationRange {
    std::uintptr_t end;
    std::uint64_t mappingSerial;
    std::uint64_t id;
};

using ReservationRanges = std::map<std::uintptr_t, ReservationRange>;

struct DirectMemoryState {
#if defined(__linux__)
    std::vector<bool> physicalUsed = std::vector<bool>(DIRECT_MEMORY_SIZE / PS5_PAGE_SIZE);
#endif
    std::map<std::uint64_t, PhysicalSpan> physicalSpans;
    std::mutex directLock;
    std::map<std::uint64_t, PhysicalBlock> physBlocks;
    std::map<std::uint64_t, PhysicalPage> physPages;
    std::map<std::uintptr_t, DirectMapping> directMappings;
    std::map<std::uint64_t, std::uint64_t> releaseClaims;
    std::map<std::uint64_t, ProtectionLimit> protectionLimits;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> mapHolds;
#ifdef _WIN32
    std::condition_variable mapHoldEnded;
#endif
    std::mutex protectionLock;
    std::map<std::uintptr_t, ProtectedRange> protections;
    std::map<std::uintptr_t, std::uintptr_t> sharedMappings;
    std::atomic<std::size_t> sharedMappingCount{0};

    bool gpuMapped = false;
    std::uint64_t lastMap = 0;
    std::mutex reservationLock;
    ReservationRanges reservations;
    ReservationRanges poolCommits;
    std::uint64_t lastReservationId = 0;
};

DirectMemoryState& MemoryState() {
    static auto* state = new DirectMemoryState;
    return *state;
}

#if defined(__linux__)
std::vector<bool>& PhysicalUsed() { return MemoryState().physicalUsed; }
#endif

auto& g_directLock = MemoryState().directLock;
auto& g_physBlocks = MemoryState().physBlocks;
auto& g_physPages = MemoryState().physPages;
auto& g_directMappings = MemoryState().directMappings;
auto& g_releaseClaims = MemoryState().releaseClaims;
auto& g_protectionLimits = MemoryState().protectionLimits;
auto& g_mapHolds = MemoryState().mapHolds;
auto& g_physicalSpans = MemoryState().physicalSpans;
auto& g_protectionLock = MemoryState().protectionLock;
auto& g_protections = MemoryState().protections;
auto& g_sharedMappings = MemoryState().sharedMappings;
auto& g_sharedMappingCount = MemoryState().sharedMappingCount;

auto& g_gpuMapped = MemoryState().gpuMapped;
auto& g_reservationLock = MemoryState().reservationLock;
auto& g_reservations = MemoryState().reservations;
auto& g_poolCommits = MemoryState().poolCommits;

void SplitProtectionLimit(std::uint64_t at) {
    auto limit = g_protectionLimits.upper_bound(at);
    if (limit == g_protectionLimits.begin()) return;
    --limit;
    if (limit->first == at || limit->second.end <= at) return;
    g_protectionLimits.emplace_hint(std::next(limit), at, ProtectionLimit{limit->second.end, limit->second.prot});
    limit->second.end = at;
}

void EraseProtectionLimits(std::uint64_t first, std::uint64_t last) {
    SplitProtectionLimit(first);
    SplitProtectionLimit(last);
    g_protectionLimits.erase(g_protectionLimits.lower_bound(first), g_protectionLimits.lower_bound(last));
}

void SplitPhysicalSpan(std::uint64_t at) {
    auto span = g_physicalSpans.upper_bound(at);
    if (span == g_physicalSpans.begin()) return;
    --span;
    if (span->first == at || span->second.end <= at) return;
    g_physicalSpans.emplace_hint(std::next(span), at, PhysicalSpan{span->second.end, span->second.bases});
    span->second.end = at;
}

std::map<std::uintptr_t, DirectMapping>::iterator RemoveMapping(std::map<std::uintptr_t, DirectMapping>::iterator mapping);

std::map<std::uintptr_t, DirectMapping>::iterator InsertMapping(std::uintptr_t base, DirectMapping mapping) {
    const auto [inserted, added] = g_directMappings.emplace(base, std::move(mapping));
    if (!added) throw std::runtime_error("direct mapping inserted over a live one");
    const auto first = inserted->second.phys;
    const auto last = first + (inserted->second.end - base);
    try {
        SplitPhysicalSpan(first);
        SplitPhysicalSpan(last);
        auto span = g_physicalSpans.lower_bound(first);
        for (auto cursor = first; cursor < last; ++span) {
            if (span == g_physicalSpans.end() || span->first > cursor) span = g_physicalSpans.emplace_hint(span, cursor, PhysicalSpan{span == g_physicalSpans.end() ? last : std::min(last, span->first), {}});
            auto& bases = span->second.bases;
            bases.insert(std::upper_bound(bases.begin(), bases.end(), base), base);
            cursor = span->second.end;
        }
    } catch (...) {
        RemoveMapping(inserted);
        throw;
    }
    return inserted;
}

void ForgetSpans(std::uintptr_t base, std::uint64_t first, std::uint64_t last) {
    for (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.end() && span->first < last;) {
        auto& bases = span->second.bases;
        std::erase(bases, base);
        span = bases.empty() ? g_physicalSpans.erase(span) : std::next(span);
    }
    for (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.end() && span->first <= last;) {
        if (span != g_physicalSpans.begin()) {
            const auto before = std::prev(span);
            if (before->second.end == span->first && before->second.bases == span->second.bases) {
                before->second.end = span->second.end;
                span = g_physicalSpans.erase(span);
                continue;
            }
        }
        ++span;
    }
}

std::map<std::uintptr_t, DirectMapping>::iterator RemoveMapping(std::map<std::uintptr_t, DirectMapping>::iterator mapping) {
    ForgetSpans(mapping->first, mapping->second.phys, mapping->second.phys + (mapping->second.end - mapping->first));
    return g_directMappings.erase(mapping);
}

std::vector<std::uintptr_t> MappingsSharingPhys(std::uint64_t first, std::uint64_t last) {
    std::vector<std::uintptr_t> bases;
    for (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.end() && span->first < last; ++span) bases.insert(bases.end(), span->second.bases.begin(), span->second.bases.end());
    if (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.begin() && (--span)->second.end > first) bases.insert(bases.end(), span->second.bases.begin(), span->second.bases.end());
    std::sort(bases.begin(), bases.end());
    bases.erase(std::unique(bases.begin(), bases.end()), bases.end());
    return bases;
}

void EraseMappings(std::uintptr_t start, std::uintptr_t end) {
    auto it = g_directMappings.lower_bound(start);
    if (it != g_directMappings.begin() && std::prev(it)->second.end > start) --it;
    if (it == g_directMappings.end() || it->first >= end) return;
    const auto headPhys = it->second.phys + (start - it->first);
    if (it->first < start) SplitPhysicalSpan(headPhys);
    const auto& [lastBase, last] = *std::prev(g_directMappings.lower_bound(end));
    if (last.end > end) InsertMapping(end, DirectMapping{last.end, last.phys + end - lastBase, last.nativeProtection, last.backing});
    if (it->first < start) {
        ForgetSpans(it->first, headPhys, it->second.phys + (it->second.end - it->first));
        it->second.end = start;
        ++it;
    }
    while (it != g_directMappings.end() && it->first < end) it = RemoveMapping(it);
}

void SplitPhysicalBlock(std::uint64_t at) {
    auto block = g_physBlocks.upper_bound(at);
    if (block == g_physBlocks.begin()) return;
    --block;
    if (block->first == at || block->second.end <= at) return;
    g_physBlocks.emplace_hint(std::next(block), at, PhysicalBlock{block->second.end, block->second.base, block->second.backing});
    block->second.end = at;
}

void ErasePhysMappings(std::uint64_t first, std::uint64_t last) {
    for (const auto base : MappingsSharingPhys(first, last)) {
        const auto it = g_directMappings.find(base);
        if (it == g_directMappings.end()) continue;
        const auto mapping = it->second;
        const auto mappingLast = mapping.phys + (mapping.end - base);
        if (mapping.phys >= last || mappingLast <= first) continue;
        RemoveMapping(it);
        if (mapping.phys < first) {
            const auto keep = first - mapping.phys;
            InsertMapping(base, DirectMapping{base + keep, mapping.phys, mapping.nativeProtection, mapping.backing});
        }
        if (mappingLast > last) {
            const auto skip = last - mapping.phys;
            InsertMapping(base + skip, DirectMapping{mapping.end, last, mapping.nativeProtection, mapping.backing});
        }
    }
}

std::optional<std::uint64_t> FirstUnallocatedPage(std::uint64_t phys, std::size_t len) {
    const auto last = phys + len;
    auto it = g_physBlocks.upper_bound(phys);
    if (it != g_physBlocks.begin()) --it;
    for (auto cursor = phys; cursor < last;) {
        if (it == g_physBlocks.end() || it->first > cursor || it->second.end <= cursor) return cursor;
        cursor = std::min(last, it->second.end);
        ++it;
    }
    return std::nullopt;
}

void ValidatePhysicalRange(std::uint64_t phys, std::size_t len) {
    const auto missing = FirstUnallocatedPage(phys, len);
    if (!missing) return;
    char message[160];
    std::snprintf(message, sizeof(message), "direct memory range 0x%llx+0x%zx references unallocated physical page 0x%llx", static_cast<unsigned long long>(phys), len, static_cast<unsigned long long>(*missing));
    throw std::invalid_argument(message);
}

bool ReleasingLocked(std::uint64_t first, std::uint64_t last, std::uint64_t* claimEnd = nullptr) {
    auto claim = g_releaseClaims.lower_bound(last);
    if (claim == g_releaseClaims.begin()) return false;
    --claim;
    if (claim->second <= first) return false;
    if (claimEnd) *claimEnd = claim->second;
    return true;
}

bool MapHeldLocked(std::uint64_t first, std::uint64_t last) {
    return std::any_of(g_mapHolds.begin(), g_mapHolds.end(), [&](const auto& hold) { return hold.first < last && first < hold.second; });
}

class DirectMapHold {
public:
    DirectMapHold(std::uint64_t first, std::uint64_t last) : first(first), last(last) {
        std::unique_lock lock(g_directLock);
#ifdef _WIN32
        MemoryState().mapHoldEnded.wait(lock, [&] { return !MapHeldLocked(first, last); });
#endif
        if (FirstUnallocatedPage(first, last - first) || ReleasingLocked(first, last)) return;
        g_mapHolds.emplace_back(first, last);
        held = true;
    }

    ~DirectMapHold() {
        if (!held) return;
        {
            std::lock_guard lock(g_directLock);
            g_mapHolds.erase(std::find(g_mapHolds.begin(), g_mapHolds.end(), std::pair{first, last}));
        }
#ifdef _WIN32
        MemoryState().mapHoldEnded.notify_all();
#endif
        DirectMemoryWakeReleaseClaims();
    }

    DirectMapHold(const DirectMapHold&) = delete;
    DirectMapHold& operator=(const DirectMapHold&) = delete;

    explicit operator bool() const { return held; }

private:
    std::uint64_t first;
    std::uint64_t last;
    bool held = false;
};

void RequireNotReleasing(std::uint64_t phys, std::size_t len) {
    if (!ReleasingLocked(phys, phys + len)) return;
    char message[160];
    std::snprintf(message, sizeof(message), "direct memory range 0x%llx+0x%zx is being released", static_cast<unsigned long long>(phys), len);
    throw std::invalid_argument(message);
}

#if defined(__linux__) || defined(__APPLE__)
class ScopedWriteWatchReplace {
public:
    ScopedWriteWatchReplace() : guard(GuestWriteWatch::GuestWriteWatchBeginReplace_nid_no_patch()) {}
    ~ScopedWriteWatchReplace() noexcept {
        if (guard != nullptr) GuestWriteWatch::GuestWriteWatchEndReplace_nid_no_patch(guard);
    }
    ScopedWriteWatchReplace(const ScopedWriteWatchReplace&) = delete;
    ScopedWriteWatchReplace& operator=(const ScopedWriteWatchReplace&) = delete;
    bool Discard(const void* pointer, std::size_t bytes, int newProtection) {
        return GuestWriteWatch::GuestWriteWatchDiscardReplacing_nid_no_patch(guard, pointer, bytes, newProtection);
    }
    void Release() noexcept {
        if (guard != nullptr) {
            GuestWriteWatch::GuestWriteWatchEndReplace_nid_no_patch(guard);
            guard = nullptr;
        }
    }
    void* Raw() const noexcept { return guard; }

private:
    void* guard = nullptr;
};

class ScopedPreparedWriteWatchDiscard {
public:
    ScopedPreparedWriteWatchDiscard() = default;
    ScopedPreparedWriteWatchDiscard(const void* pointer, std::size_t bytes)
        : prepared(bytes != 0 ? GuestWriteWatch::GuestWriteWatchPrepareDiscard_nid_no_patch(pointer, bytes) : nullptr) {}
    ~ScopedPreparedWriteWatchDiscard() noexcept { Reset(); }
    ScopedPreparedWriteWatchDiscard(ScopedPreparedWriteWatchDiscard&& other) noexcept
        : prepared(std::exchange(other.prepared, nullptr)) {}
    ScopedPreparedWriteWatchDiscard& operator=(ScopedPreparedWriteWatchDiscard&& other) noexcept {
        if (this != &other) {
            Reset();
            prepared = std::exchange(other.prepared, nullptr);
        }
        return *this;
    }
    ScopedPreparedWriteWatchDiscard(const ScopedPreparedWriteWatchDiscard&) = delete;
    ScopedPreparedWriteWatchDiscard& operator=(const ScopedPreparedWriteWatchDiscard&) = delete;

    bool Commit(const void* pointer, std::size_t bytes, int newProtection = -1, ScopedWriteWatchReplace* replaceGuard = nullptr) noexcept {
        void* handle = std::exchange(prepared, nullptr);
        const bool result = GuestWriteWatch::GuestWriteWatchCommitDiscard_nid_no_patch(
            handle, replaceGuard != nullptr ? replaceGuard->Raw() : nullptr, pointer, bytes, newProtection);
        if (handle != nullptr) GuestWriteWatch::GuestWriteWatchDestroyPreparedDiscard_nid_no_patch(handle);
        return result;
    }

    void Reset() noexcept {
        if (prepared != nullptr) {
            GuestWriteWatch::GuestWriteWatchDestroyPreparedDiscard_nid_no_patch(prepared);
            prepared = nullptr;
        }
    }

private:
    void* prepared = nullptr;
};

class ScopedPreparedWriteWatchDiscardBatch {
public:
    ScopedPreparedWriteWatchDiscardBatch() = default;
    ScopedPreparedWriteWatchDiscardBatch(const std::uintptr_t* starts, const std::uintptr_t* ends, std::size_t count, bool forUnmap = true)
        : prepared(count != 0 ? GuestWriteWatch::GuestWriteWatchPrepareDiscardRanges_nid_no_patch(starts, ends, count, forUnmap) : nullptr) {}
    ~ScopedPreparedWriteWatchDiscardBatch() noexcept { Reset(); }
    ScopedPreparedWriteWatchDiscardBatch(ScopedPreparedWriteWatchDiscardBatch&& other) noexcept
        : prepared(std::exchange(other.prepared, nullptr)) {}
    ScopedPreparedWriteWatchDiscardBatch& operator=(ScopedPreparedWriteWatchDiscardBatch&& other) noexcept {
        if (this != &other) {
            Reset();
            prepared = std::exchange(other.prepared, nullptr);
        }
        return *this;
    }
    ScopedPreparedWriteWatchDiscardBatch(const ScopedPreparedWriteWatchDiscardBatch&) = delete;
    ScopedPreparedWriteWatchDiscardBatch& operator=(const ScopedPreparedWriteWatchDiscardBatch&) = delete;

    bool Commit(const void* pointer, std::size_t bytes, int newProtection = -1, ScopedWriteWatchReplace* replaceGuard = nullptr) noexcept {
        return GuestWriteWatch::GuestWriteWatchCommitDiscardRange_nid_no_patch(
            prepared, replaceGuard != nullptr ? replaceGuard->Raw() : nullptr, pointer, bytes, newProtection);
    }

    void Reset() noexcept {
        if (prepared != nullptr) {
            GuestWriteWatch::GuestWriteWatchDestroyPreparedDiscardRanges_nid_no_patch(prepared);
            prepared = nullptr;
        }
    }

private:
    void* prepared = nullptr;
};

struct WatchedPhysicalRun {
    std::uintptr_t vaddr;
    std::size_t bytes;
    std::uint64_t phys;
    std::shared_ptr<PhysicalBacking> backing;
};

void WatchMappingRuns(std::uintptr_t address, std::size_t len, int nativeProtection, const std::vector<WatchedPhysicalRun>& runs, ScopedWriteWatchReplace* replaceGuard = nullptr, ScopedPreparedWriteWatchDiscard* preparedDiscard = nullptr) {
    if (preparedDiscard != nullptr) preparedDiscard->Commit(reinterpret_cast<const void*>(address), len, nativeProtection, replaceGuard);
    else if (replaceGuard != nullptr) replaceGuard->Discard(reinterpret_cast<const void*>(address), len, nativeProtection);
    else GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(reinterpret_cast<const void*>(address), len, nativeProtection);
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(reinterpret_cast<const void*>(address), len);
    const auto end = address + len;
    const auto aliasPiece = [&](const WatchedPhysicalRun& run, std::uintptr_t pieceBase, std::uintptr_t pieceEnd, std::uint64_t piecePhys) {
        if (pieceBase >= pieceEnd) return;
        const auto addedPhys = run.phys;
        const auto addedPhysEnd = addedPhys + run.bytes;
        const auto first = std::max(addedPhys, piecePhys);
        const auto last = std::min(addedPhysEnd, piecePhys + (pieceEnd - pieceBase));
        if (first >= last) return;
        const auto* addedAt = reinterpret_cast<const void*>(run.vaddr + (first - addedPhys));
        const auto* otherAt = reinterpret_cast<const void*>(pieceBase + (first - piecePhys));
        if (GuestWriteWatch::GuestWriteWatchAlias_nid_postfix(addedAt, otherAt, last - first)) return;
        if (replaceGuard != nullptr) replaceGuard->Discard(addedAt, last - first, nativeProtection);
        else GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(addedAt, last - first, nativeProtection);
        if (GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(otherAt, last - first)) {
            GuestAllocations::GuestAllocationsInvalidate_nid_postfix(reinterpret_cast<std::uintptr_t>(otherAt), last - first);
        }
    };
    for (const auto& run : runs) {
        const auto addedPhys = run.phys;
        const auto addedPhysEnd = addedPhys + run.bytes;
        for (const auto base : MappingsSharingPhys(addedPhys, addedPhysEnd)) {
            const auto& other = g_directMappings.at(base);
            if (other.backing != run.backing) continue;
            if (base < address) aliasPiece(run, base, std::min(other.end, address), other.phys);
            if (other.end > end) {
                const auto rightBase = std::max(base, end);
                aliasPiece(run, rightBase, other.end, other.phys + (rightBase - base));
            }
        }
    }
}
#endif

#if defined(__linux__)
struct FlexibleDescriptor {
    explicit FlexibleDescriptor(int file) : file(file) {}
    FlexibleDescriptor(const FlexibleDescriptor&) = delete;
    FlexibleDescriptor& operator=(const FlexibleDescriptor&) = delete;
    ~FlexibleDescriptor() { ::close(file); }
    int file;
};

struct FlexibleFile {
    std::uintptr_t end = 0;
    std::uint64_t offset = 0;
    std::shared_ptr<FlexibleDescriptor> descriptor;
};

std::mutex g_flexibleFilesLock;
std::map<std::uintptr_t, FlexibleFile> g_flexibleFiles;
thread_local bool t_mapFlexible = false;

class StagedFlexibleFilesErase {
public:
    StagedFlexibleFilesErase(std::uintptr_t start, std::uintptr_t end) : lock(g_flexibleFilesLock) {
        auto it = g_flexibleFiles.upper_bound(start);
        if (it != g_flexibleFiles.begin() && std::prev(it)->second.end > start) --it;
        for (; it != g_flexibleFiles.end() && it->first < end; ++it) {
            const auto rangeStart = it->first;
            const auto& entry = it->second;
            eraseList.push_back(it);
            const auto cutStart = std::max(start, rangeStart);
            const auto cutEnd = std::min(end, entry.end);
            if (rangeStart < cutStart) stagedSplits.emplace(rangeStart, FlexibleFile{cutStart, entry.offset, entry.descriptor});
            if (cutEnd < entry.end) stagedSplits.emplace(cutEnd, FlexibleFile{entry.end, entry.offset + (cutEnd - rangeStart), entry.descriptor});
            punches.push_back(Punch{entry.descriptor, entry.offset + (cutStart - rangeStart), cutEnd - cutStart, cutStart});
        }
    }

    void Commit() noexcept {
        if (committed) return;
        committed = true;
        for (const auto& it : eraseList) g_flexibleFiles.erase(it);
        g_flexibleFiles.merge(stagedSplits);
        for (const auto& punch : punches) {
            if (fallocate(punch.descriptor->file, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, static_cast<off_t>(punch.offset), static_cast<off_t>(punch.length)) != 0) {
                static std::atomic<std::uint64_t> failures{0};
                const auto count = failures.fetch_add(1, std::memory_order_relaxed) + 1;
                if (count <= 5 || (count & (count - 1)) == 0) std::fprintf(stderr, "[memory] flexible memory 0x%llx+0x%llx keeps its backing pages until its file closes: fallocate failed (%s); %llu such releases\n", static_cast<unsigned long long>(punch.cutStart), static_cast<unsigned long long>(punch.length), std::strerror(errno), static_cast<unsigned long long>(count));
            }
        }
        lock.unlock();
    }

    void ReleaseLock() noexcept {
        if (lock.owns_lock()) lock.unlock();
    }

private:
    struct Punch {
        std::shared_ptr<FlexibleDescriptor> descriptor;
        std::uint64_t offset;
        std::uintptr_t length;
        std::uintptr_t cutStart;
    };

    std::unique_lock<std::mutex> lock;
    std::vector<std::map<std::uintptr_t, FlexibleFile>::iterator> eraseList;
    std::map<std::uintptr_t, FlexibleFile> stagedSplits;
    std::vector<Punch> punches;
    bool committed = false;
};

void ForgetFlexibleFiles(std::uintptr_t start, std::uintptr_t end) {
    StagedFlexibleFilesErase staged(start, end);
    staged.Commit();
}

std::map<std::uintptr_t, FlexibleFile>::node_type MakeFlexibleFileSplitNode() {
    std::map<std::uintptr_t, FlexibleFile> tmp;
    return tmp.extract(tmp.emplace(0, FlexibleFile{0, 0, nullptr}).first);
}

void ForgetFlexibleFilesNoexcept(std::uintptr_t start, std::uintptr_t end, std::map<std::uintptr_t, FlexibleFile>::node_type& splitNode) noexcept {
    std::lock_guard lock(g_flexibleFilesLock);
    auto it = g_flexibleFiles.upper_bound(start);
    if (it != g_flexibleFiles.begin() && std::prev(it)->second.end > start) --it;
    while (it != g_flexibleFiles.end() && it->first < end) {
        const auto rangeStart = it->first;
        const auto entryEnd = it->second.end;
        const auto entryOffset = it->second.offset;
        auto descriptor = it->second.descriptor;
        const auto cutStart = std::max(start, rangeStart);
        const auto cutEnd = std::min(end, entryEnd);
        const auto punchOffset = entryOffset + (cutStart - rangeStart);
        const auto punchLength = cutEnd - cutStart;
        if (rangeStart < cutStart && cutEnd < entryEnd) {
            it->second.end = cutStart;
            splitNode.key() = cutEnd;
            splitNode.mapped() = FlexibleFile{entryEnd, entryOffset + (cutEnd - rangeStart), descriptor};
            g_flexibleFiles.insert(std::move(splitNode));
            if (fallocate(descriptor->file, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, static_cast<off_t>(punchOffset), static_cast<off_t>(punchLength)) != 0) {
                static std::atomic<std::uint64_t> failures{0};
                const auto count = failures.fetch_add(1, std::memory_order_relaxed) + 1;
                if (count <= 5 || (count & (count - 1)) == 0) std::fprintf(stderr, "[memory] flexible memory 0x%llx+0x%llx keeps its backing pages until its file closes: fallocate failed (%s); %llu such releases\n", static_cast<unsigned long long>(cutStart), static_cast<unsigned long long>(punchLength), std::strerror(errno), static_cast<unsigned long long>(count));
            }
            break;
        }
        if (rangeStart < cutStart) {
            it->second.end = cutStart;
            ++it;
        } else if (cutEnd < entryEnd) {
            auto node = g_flexibleFiles.extract(it++);
            node.key() = cutEnd;
            node.mapped().offset = entryOffset + (cutEnd - rangeStart);
            g_flexibleFiles.insert(std::move(node));
        } else {
            it = g_flexibleFiles.erase(it);
        }
        if (fallocate(descriptor->file, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, static_cast<off_t>(punchOffset), static_cast<off_t>(punchLength)) != 0) {
            static std::atomic<std::uint64_t> failures{0};
            const auto count = failures.fetch_add(1, std::memory_order_relaxed) + 1;
            if (count <= 5 || (count & (count - 1)) == 0) std::fprintf(stderr, "[memory] flexible memory 0x%llx+0x%llx keeps its backing pages until its file closes: fallocate failed (%s); %llu such releases\n", static_cast<unsigned long long>(cutStart), static_cast<unsigned long long>(punchLength), std::strerror(errno), static_cast<unsigned long long>(count));
        }
    }
}

void RegisterSharedBacking();

void BackFlexibleMapping(void* mapped, size_t len, int prot) {
    constexpr std::size_t ChunkBytes = std::size_t{64} << 20u;
    constexpr std::size_t HugePageBytes = std::size_t{2} << 20u;
    const auto start = reinterpret_cast<std::uintptr_t>(mapped);
    const auto stayAnonymous = [&](const char* step, int error) {
        ForgetFlexibleFiles(start, start + len);
        static std::atomic<std::uint64_t> fallbacks{0};
        const auto count = fallbacks.fetch_add(1, std::memory_order_relaxed) + 1;
        if (count <= 5 || (count & (count - 1)) == 0) std::fprintf(stderr, "[memory] flexible memory %p+0x%zx stays anonymous: %s failed (%s); %llu such maps\n", mapped, len, step, std::strerror(error), static_cast<unsigned long long>(count));
    };
    const int file = memfd_create("flexible memory", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (file < 0) return stayAnonymous("memfd_create", errno);
    const std::uint64_t lead = start % HugePageBytes;
    const auto fileBytes = (lead + len + ChunkBytes - 1) / ChunkBytes * ChunkBytes;
    const char* step = nullptr;
    void* view = MAP_FAILED;
    if (ftruncate(file, static_cast<off_t>(fileBytes)) != 0) step = "ftruncate";
    else if (fcntl(file, F_ADD_SEALS, F_SEAL_SHRINK) != 0) step = "seal";
    else if ((view = ::mmap(nullptr, len, LinuxProtFromSce(prot), MAP_SHARED, file, static_cast<off_t>(lead))) == MAP_FAILED) step = "mmap";
    else if (::mremap(view, len, len, MREMAP_MAYMOVE | MREMAP_FIXED, mapped) == MAP_FAILED) step = "mremap";
    if (step != nullptr) {
        const int error = errno;
        if (view != MAP_FAILED) ::munmap(view, len);
        ::close(file);
        return stayAnonymous(step, error);
    }
    ::madvise(mapped, len, MADV_HUGEPAGE);
    GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(mapped, len);
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(mapped, len);
    ForgetFlexibleFiles(start, start + len);
    std::lock_guard lock(g_flexibleFilesLock);
    g_flexibleFiles[start] = FlexibleFile{start + len, lead, std::make_shared<FlexibleDescriptor>(file)};
    Trace("flexible backing %p+0x%zx", mapped, len);
    RegisterSharedBacking();
}

bool FlexibleBacking(std::uintptr_t address, std::size_t bytes, int* file, std::uint64_t* offset) {
    std::lock_guard lock(g_flexibleFilesLock);
    auto it = g_flexibleFiles.upper_bound(address);
    if (it == g_flexibleFiles.begin()) return false;
    --it;
    if (bytes == 0 || address < it->first || address >= it->second.end || bytes > it->second.end - address) return false;
    const int duplicate = fcntl(it->second.descriptor->file, F_DUPFD_CLOEXEC, 0);
    if (duplicate < 0) throw std::system_error(errno, std::generic_category(), "duplicate a flexible memory backing");
    *file = duplicate;
    *offset = it->second.offset + (address - it->first);
    return true;
}
#endif

#if defined(__linux__)
bool SharedBacking(std::uintptr_t address, std::size_t bytes, int* file, std::uint64_t* offset) {
    if (FlexibleBacking(address, bytes, file, offset)) return true;
    std::lock_guard lock(g_directLock);
    const auto next = g_directMappings.upper_bound(address);
    if (bytes == 0 || bytes > std::numeric_limits<std::uintptr_t>::max() - address || next == g_directMappings.begin()) return false;
    auto it = std::prev(next);
    if (address >= it->second.end) return false;
    const auto backing = it->second.backing;
    const auto phys = it->second.phys + (address - it->first);
    const auto page = g_physPages.find(phys - phys % PS5_PAGE_SIZE);
    if (page == g_physPages.end() || page->second.backing != backing) return false;
    const auto end = address + bytes;
    for (auto covered = it->second.end; covered < end;) {
        const auto following = std::next(it);
        if (following == g_directMappings.end() || following->first != covered || following->second.backing != backing || following->second.phys != it->second.phys + (it->second.end - it->first)) return false;
        it = following;
        covered = it->second.end;
    }
    const int duplicate = fcntl(backing->File(), F_DUPFD_CLOEXEC, 0);
    if (duplicate < 0) throw std::system_error(errno, std::generic_category(), "duplicate direct memory backing");
    *file = duplicate;
    *offset = backing->FileOffset() + page->second.offset + phys % PS5_PAGE_SIZE;
    return true;
}

bool SharedBackingRuns(std::uintptr_t address, std::size_t bytes, int* file, GuestArena::SharedBackingRun* runs, std::size_t capacity, std::size_t* count) {
    *count = 0;
    if (std::uint64_t flexibleOffset = 0; capacity != 0 && FlexibleBacking(address, bytes, file, &flexibleOffset)) {
        runs[0] = GuestArena::SharedBackingRun{flexibleOffset, bytes};
        *count = 1;
        return true;
    }
    std::lock_guard lock(g_directLock);
    const auto next = g_directMappings.upper_bound(address);
    if (bytes == 0 || bytes > std::numeric_limits<std::uintptr_t>::max() - address || next == g_directMappings.begin()) return false;
    auto it = std::prev(next);
    if (address >= it->second.end) return false;
    const int backingFile = it->second.backing->File();
    const auto end = address + bytes;
    std::size_t filled = 0;
    for (auto cursor = address; cursor < end;) {
        if (it == g_directMappings.end() || it->first > cursor || it->second.backing->File() != backingFile) return false;
        const auto phys = it->second.phys + (cursor - it->first);
        const auto page = g_physPages.find(phys - phys % PS5_PAGE_SIZE);
        if (page == g_physPages.end() || page->second.backing != it->second.backing) return false;
        const auto stop = std::min(end, static_cast<std::uintptr_t>(it->second.end));
        const auto offset = it->second.backing->FileOffset() + page->second.offset + phys % PS5_PAGE_SIZE;
        if (filled != 0 && runs[filled - 1].offset + runs[filled - 1].bytes == offset) {
            runs[filled - 1].bytes += stop - cursor;
        } else {
            if (filled == capacity) return false;
            runs[filled++] = GuestArena::SharedBackingRun{offset, static_cast<std::size_t>(stop - cursor)};
        }
        cursor = stop;
        ++it;
    }
    const int duplicate = fcntl(backingFile, F_DUPFD_CLOEXEC, 0);
    if (duplicate < 0) throw std::system_error(errno, std::generic_category(), "duplicate direct memory backing");
    *file = duplicate;
    *count = filled;
    return true;
}

bool WriteSharedBacking(std::uintptr_t address, const void* source, std::size_t bytes) {
    if (bytes == 0 || bytes > std::numeric_limits<std::uintptr_t>::max() - address) return false;
    std::lock_guard lock(g_directLock);
    const auto next = g_directMappings.upper_bound(address);
    if (next == g_directMappings.begin()) return false;
    struct WriteSpan {
        void* destination;
        std::size_t bytes;
    };
    std::vector<WriteSpan> spans;
    const auto end = address + bytes;
    auto it = std::prev(next);
    for (auto cursor = address; cursor < end; ++it) {
        if (it == g_directMappings.end() || it->first > cursor || cursor >= it->second.end) return false;
        const auto physical = it->second.phys + (cursor - it->first);
        const auto page = g_physPages.find(physical - physical % PS5_PAGE_SIZE);
        if (page == g_physPages.end() || page->second.backing != it->second.backing) return false;
        const auto offset = page->second.offset + physical % PS5_PAGE_SIZE;
        const auto length = std::min(end, it->second.end) - cursor;
        auto* destination = it->second.backing->HostWriteData(offset, length);
        if (destination == nullptr) return false;
        spans.push_back({destination, length});
        cursor += length;
    }
    auto* input = static_cast<const std::byte*>(source);
    for (const auto& span : spans) {
        std::memcpy(span.destination, input, span.bytes);
        input += span.bytes;
    }
    return true;
}

bool FlexibleHostFallback(std::uintptr_t address, std::size_t bytes) {
    std::lock_guard lock(g_flexibleFilesLock);
    auto it = g_flexibleFiles.upper_bound(address);
    if (it == g_flexibleFiles.begin()) return false;
    --it;
    return bytes != 0 && address >= it->first && address < it->second.end && bytes <= it->second.end - address;
}

void RegisterSharedBacking() {
    static std::once_flag registered;
    std::call_once(registered, [] {
        GuestArena::GuestArenaSetSharedBacking_nid_postfix(&SharedBacking);
        GuestArena::GuestArenaSetSharedBackingRuns_nid_postfix(&SharedBackingRuns);
        GuestArena::GuestArenaSetSharedBackingWriter_nid_no_patch(&WriteSharedBacking);
        GuestArena::GuestArenaSetSharedBackingHostFallback_nid_no_patch(&FlexibleHostFallback);
    });
}
#endif

class StagedDirectIndex {
public:
    StagedDirectIndex(std::uintptr_t eraseStart, std::uintptr_t eraseEnd, const std::vector<std::pair<std::uintptr_t, DirectMapping>>& additions) {
        std::vector<std::pair<std::uint64_t, std::uint64_t>> physIntervals;
        auto it = g_directMappings.lower_bound(eraseStart);
        if (it != g_directMappings.begin() && std::prev(it)->second.end > eraseStart) --it;
        for (; it != g_directMappings.end() && it->first < eraseEnd; ++it) {
            eraseDirect.push_back(it);
            const auto base = it->first;
            const auto& mapping = it->second;
            physIntervals.emplace_back(mapping.phys, mapping.phys + (mapping.end - base));
            if (base < eraseStart) {
                stagedDirect.emplace(base, DirectMapping{eraseStart, mapping.phys, mapping.nativeProtection, mapping.backing});
            }
            if (mapping.end > eraseEnd) {
                stagedDirect.emplace(eraseEnd, DirectMapping{mapping.end, mapping.phys + (eraseEnd - base), mapping.nativeProtection, mapping.backing});
            }
        }
        for (const auto& [base, mapping] : additions) {
            stagedDirect.emplace(base, mapping);
            physIntervals.emplace_back(mapping.phys, mapping.phys + (mapping.end - base));
        }
        if (physIntervals.empty()) return;
        std::sort(physIntervals.begin(), physIntervals.end());
        std::vector<std::pair<std::uint64_t, std::uint64_t>> mergedPhys;
        for (const auto& interval : physIntervals) {
            if (!mergedPhys.empty() && interval.first <= mergedPhys.back().second) {
                mergedPhys.back().second = std::max(mergedPhys.back().second, interval.second);
            } else {
                mergedPhys.push_back(interval);
            }
        }
        for (const auto& [pStart, pEnd] : mergedPhys) {
            auto span = g_physicalSpans.lower_bound(pStart);
            if (span != g_physicalSpans.begin() && std::prev(span)->second.end >= pStart) --span;
            while (span != g_physicalSpans.end() && span->first <= pEnd) {
                if (stagedSpans.find(span->first) == stagedSpans.end()) {
                    eraseSpans.push_back(span);
                    stagedSpans.emplace(span->first, span->second);
                }
                ++span;
            }
        }
        const auto splitLocal = [&](std::uint64_t at) {
            auto span = stagedSpans.upper_bound(at);
            if (span == stagedSpans.begin()) return;
            --span;
            if (span->first == at || span->second.end <= at) return;
            stagedSpans.emplace_hint(std::next(span), at, PhysicalSpan{span->second.end, span->second.bases});
            span->second.end = at;
        };
        const auto removeLocal = [&](std::uintptr_t base, std::uint64_t first, std::uint64_t last) {
            for (auto span = stagedSpans.lower_bound(first); span != stagedSpans.end() && span->first < last;) {
                auto& bases = span->second.bases;
                const auto pos = std::lower_bound(bases.begin(), bases.end(), base);
                if (pos != bases.end() && *pos == base) bases.erase(pos);
                span = bases.empty() ? stagedSpans.erase(span) : std::next(span);
            }
        };
        const auto insertLocal = [&](std::uintptr_t base, std::uint64_t first, std::uint64_t last) {
            splitLocal(first);
            splitLocal(last);
            auto span = stagedSpans.lower_bound(first);
            for (auto cursor = first; cursor < last; ++span) {
                if (span == stagedSpans.end() || span->first > cursor) {
                    span = stagedSpans.emplace_hint(span, cursor, PhysicalSpan{span == stagedSpans.end() ? last : std::min(last, span->first), {}});
                }
                auto& bases = span->second.bases;
                bases.insert(std::upper_bound(bases.begin(), bases.end(), base), base);
                cursor = span->second.end;
            }
        };
        for (const auto& directIt : eraseDirect) {
            const auto base = directIt->first;
            const auto& mapping = directIt->second;
            removeLocal(base, mapping.phys, mapping.phys + (mapping.end - base));
        }
        for (const auto& [base, mapping] : stagedDirect) {
            insertLocal(base, mapping.phys, mapping.phys + (mapping.end - base));
        }
        for (auto span = stagedSpans.begin(); span != stagedSpans.end();) {
            if (span != stagedSpans.begin()) {
                const auto before = std::prev(span);
                if (before->second.end == span->first && before->second.bases == span->second.bases) {
                    before->second.end = span->second.end;
                    span = stagedSpans.erase(span);
                    continue;
                }
            }
            ++span;
        }
    }

    void Commit() noexcept {
        for (const auto& it : eraseDirect) g_directMappings.erase(it);
        g_directMappings.merge(stagedDirect);
        for (const auto& it : eraseSpans) g_physicalSpans.erase(it);
        g_physicalSpans.merge(stagedSpans);
    }

private:
    std::vector<std::map<std::uintptr_t, DirectMapping>::iterator> eraseDirect;
    std::map<std::uintptr_t, DirectMapping> stagedDirect;
    std::vector<std::map<std::uint64_t, PhysicalSpan>::iterator> eraseSpans;
    std::map<std::uint64_t, PhysicalSpan> stagedSpans;
};

struct DirectIndexEraseScratch {
    std::vector<std::map<std::uintptr_t, DirectMapping>::node_type> directSplitNodes;
    std::vector<std::map<std::uint64_t, PhysicalSpan>::node_type> spanSplitNodes;

    explicit DirectIndexEraseScratch(const std::vector<std::pair<std::uintptr_t, std::uintptr_t>>& pieces, bool allowPrefixCut = false) {
        if (pieces.empty()) return;
        std::size_t directSplitCount = 0;
        std::size_t spanSplitCount = 0;
        std::size_t maxBases = 0;
        const auto rangeStart = pieces.front().first;
        const auto rangeEnd = pieces.back().second;
        auto it = g_directMappings.lower_bound(rangeStart);
        if (it != g_directMappings.begin() && std::prev(it)->second.end > rangeStart) --it;
        std::size_t pieceIndex = 0;
        for (; it != g_directMappings.end() && it->first < rangeEnd; ++it) {
            const auto base = it->first;
            const auto mappingEnd = it->second.end;
            while (pieceIndex < pieces.size() && pieces[pieceIndex].second <= base) ++pieceIndex;
            std::size_t cur = pieceIndex;
            bool entryCut = false;
            while (cur < pieces.size() && pieces[cur].first < mappingEnd) {
                const auto pStart = pieces[cur].first;
                const auto pEnd = pieces[cur].second;
                const bool cutsStart = pStart > base && pStart < mappingEnd;
                const bool cutsEnd = (pEnd > base && pEnd < mappingEnd) || allowPrefixCut;
                if (cutsStart && cutsEnd) ++directSplitCount;
                if (cutsStart) ++spanSplitCount;
                if (cutsEnd) ++spanSplitCount;
                if (cutsStart || cutsEnd) entryCut = true;
                if (pEnd > mappingEnd) break;
                ++cur;
            }
            if (entryCut) {
                const auto pStart = it->second.phys;
                const auto pEnd = pStart + (mappingEnd - base);
                auto span = g_physicalSpans.lower_bound(pStart);
                if (span != g_physicalSpans.begin() && std::prev(span)->second.end > pStart) --span;
                for (; span != g_physicalSpans.end() && span->first < pEnd; ++span) {
                    if (span->second.bases.capacity() < span->second.bases.size() + 2) {
                        span->second.bases.reserve(span->second.bases.size() + 2);
                    }
                    maxBases = std::max(maxBases, span->second.bases.size());
                }
            }
        }
        directSplitNodes.reserve(directSplitCount);
        for (std::size_t i = 0; i < directSplitCount; ++i) {
            std::map<std::uintptr_t, DirectMapping> tmp;
            directSplitNodes.push_back(tmp.extract(tmp.emplace(0, DirectMapping{0, 0, 0, nullptr}).first));
        }
        spanSplitNodes.reserve(spanSplitCount);
        for (std::size_t i = 0; i < spanSplitCount; ++i) {
            std::map<std::uint64_t, PhysicalSpan> tmp;
            auto node = tmp.extract(tmp.emplace(0, PhysicalSpan{0, {}}).first);
            node.mapped().bases.reserve(maxBases + 2);
            spanSplitNodes.push_back(std::move(node));
        }
    }
};

void EraseDirectNoexcept(std::uintptr_t start, std::uintptr_t end, DirectIndexEraseScratch& scratch) noexcept {
    const auto splitSpanAt = [&](std::uint64_t at) noexcept {
        auto span = g_physicalSpans.upper_bound(at);
        if (span == g_physicalSpans.begin()) return;
        --span;
        if (span->first == at || span->second.end <= at) return;
        auto node = std::move(scratch.spanSplitNodes.back());
        scratch.spanSplitNodes.pop_back();
        node.key() = at;
        node.mapped().end = span->second.end;
        node.mapped().bases.assign(span->second.bases.begin(), span->second.bases.end());
        span->second.end = at;
        g_physicalSpans.insert(std::move(node));
    };
    const auto removePhysBase = [&](std::uintptr_t base, std::uint64_t first, std::uint64_t last) noexcept {
        if (first >= last) return;
        splitSpanAt(first);
        splitSpanAt(last);
        for (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.end() && span->first < last;) {
            auto& bases = span->second.bases;
            const auto pos = std::lower_bound(bases.begin(), bases.end(), base);
            if (pos != bases.end() && *pos == base) bases.erase(pos);
            span = bases.empty() ? g_physicalSpans.erase(span) : std::next(span);
        }
    };
    const auto renamePhysBase = [&](std::uintptr_t oldBase, std::uintptr_t newBase, std::uint64_t first, std::uint64_t last) noexcept {
        if (first >= last) return;
        splitSpanAt(first);
        splitSpanAt(last);
        for (auto span = g_physicalSpans.lower_bound(first); span != g_physicalSpans.end() && span->first < last; ++span) {
            auto& bases = span->second.bases;
            const auto pos = std::lower_bound(bases.begin(), bases.end(), oldBase);
            if (pos != bases.end() && *pos == oldBase) bases.erase(pos);
            const auto insertPos = std::lower_bound(bases.begin(), bases.end(), newBase);
            if (insertPos == bases.end() || *insertPos != newBase) bases.insert(insertPos, newBase);
        }
    };
    auto it = g_directMappings.lower_bound(start);
    if (it != g_directMappings.begin() && std::prev(it)->second.end > start) --it;
    while (it != g_directMappings.end() && it->first < end) {
        const auto base = it->first;
        const auto mappingEnd = it->second.end;
        const auto phys = it->second.phys;
        const auto cutStart = std::max(start, base);
        const auto cutEnd = std::min(end, mappingEnd);
        const auto cutPhysStart = phys + (cutStart - base);
        const auto cutPhysEnd = phys + (cutEnd - base);
        if (base < cutStart && cutEnd < mappingEnd) {
            auto splitNode = std::move(scratch.directSplitNodes.back());
            scratch.directSplitNodes.pop_back();
            splitNode.key() = cutEnd;
            splitNode.mapped() = DirectMapping{mappingEnd, cutPhysEnd, it->second.nativeProtection, it->second.backing};
            it->second.end = cutStart;
            g_directMappings.insert(std::move(splitNode));
            removePhysBase(base, cutPhysStart, cutPhysEnd);
            renamePhysBase(base, cutEnd, cutPhysEnd, phys + (mappingEnd - base));
            break;
        }
        if (base < cutStart) {
            it->second.end = cutStart;
            removePhysBase(base, cutPhysStart, cutPhysEnd);
            ++it;
        } else if (cutEnd < mappingEnd) {
            auto node = g_directMappings.extract(it++);
            node.key() = cutEnd;
            node.mapped().phys = cutPhysEnd;
            g_directMappings.insert(std::move(node));
            removePhysBase(base, cutPhysStart, cutPhysEnd);
            renamePhysBase(base, cutEnd, cutPhysEnd, phys + (mappingEnd - base));
            break;
        } else {
            it = g_directMappings.erase(it);
            removePhysBase(base, cutPhysStart, cutPhysEnd);
        }
    }
}

void RequireMappable([[maybe_unused]] std::uintptr_t address, std::size_t len, std::uint64_t phys) {
    ValidatePhysicalRange(phys, len);
    RequireNotReleasing(phys, len);
#ifdef __EMSCRIPTEN__
    for (const auto base : MappingsSharingPhys(phys, phys + len)) {
        const auto& mapping = g_directMappings.at(base);
        const auto first = std::max(phys, mapping.phys);
        const auto last = std::min(phys + len, mapping.phys + (mapping.end - base));
        const auto view = base + (first - mapping.phys);
        if (first < last && (view < address || view + (last - first) > address + len)) throw std::system_error(ENOTSUP, std::generic_category(), "WebAssembly memory cannot map one direct memory range at two addresses");
    }
#endif
}

std::atomic<bool (*)(std::size_t)> g_failOnRunMap{nullptr};
std::atomic<bool (*)()> g_failReset{nullptr};

#if defined(__linux__) || defined(__APPLE__)
void AddMapping(std::uintptr_t address, std::size_t len, std::uint64_t phys, int nativeProt, bool records = true, std::size_t* nativeMutatedBytes = nullptr, std::optional<ScopedWriteWatchReplace>* replaceGuard = nullptr) {
#else
void AddMapping(std::uintptr_t address, std::size_t len, std::uint64_t phys, int nativeProt, bool records = true, std::size_t* nativeMutatedBytes = nullptr) {
#endif
    if (nativeMutatedBytes != nullptr) *nativeMutatedBytes = 0;
    RequireMappable(address, len, phys);
    struct PhysicalRun {
        std::uintptr_t vaddr;
        std::size_t bytes;
        std::uint64_t phys;
        std::uint64_t backingOffset;
        std::shared_ptr<PhysicalBacking> backing;
    };
    std::vector<PhysicalRun> runs;
#if defined(__linux__) || defined(__APPLE__)
    std::vector<WatchedPhysicalRun> watchedRuns;
#endif
    const auto last = phys + len;
    auto it = g_physBlocks.upper_bound(phys);
    --it;
    for (auto cursor = phys; cursor < last; ++it) {
        const auto runEnd = std::min(last, it->second.end);
        const auto bytes = static_cast<std::size_t>(runEnd - cursor);
        const auto vaddr = address + (cursor - phys);
        runs.push_back(PhysicalRun{vaddr, bytes, cursor, cursor - it->second.base, it->second.backing});
#if defined(__linux__) || defined(__APPLE__)
        watchedRuns.push_back(WatchedPhysicalRun{vaddr, bytes, cursor, it->second.backing});
#endif
        cursor = runEnd;
    }
#if defined(__linux__) || defined(__APPLE__)
    ScopedPreparedWriteWatchDiscard mappingDiscard(reinterpret_cast<const void*>(address), len);
    std::optional<ScopedWriteWatchReplace> localReplaceGuard;
    auto& activeReplaceGuard = replaceGuard != nullptr ? *replaceGuard : localReplaceGuard;
    if (!activeReplaceGuard) activeReplaceGuard.emplace();
#endif
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const auto& run = runs[i];
        std::optional<StagedDirectIndex> runStaged;
        std::optional<DirectIndexEraseScratch> runEraseScratch;
        if (records) {
            runStaged.emplace(run.vaddr, run.vaddr + run.bytes, std::vector<std::pair<std::uintptr_t, DirectMapping>>{{run.vaddr, DirectMapping{run.vaddr + run.bytes, run.phys, nativeProt, run.backing}}});
            runEraseScratch.emplace(std::vector<std::pair<std::uintptr_t, std::uintptr_t>>{{run.vaddr, run.vaddr + run.bytes}});
        }
        bool runMutated = false;
        try {
            if (const auto fail = g_failOnRunMap.load(std::memory_order_acquire); fail != nullptr && fail(i)) {
                throw std::system_error(ENOMEM, std::generic_category(), "injected physical run map failure");
            }
            run.backing->Map(run.vaddr, run.bytes, run.backingOffset, nativeProt, &runMutated);
        } catch (...) {
            if (runMutated) {
                if (runEraseScratch) EraseDirectNoexcept(run.vaddr, run.vaddr + run.bytes, *runEraseScratch);
                if (nativeMutatedBytes != nullptr) *nativeMutatedBytes = (run.vaddr + run.bytes) - address;
            }
            throw;
        }
        if (runStaged) runStaged->Commit();
        if (nativeMutatedBytes != nullptr) *nativeMutatedBytes = (run.vaddr + run.bytes) - address;
    }
#if defined(__linux__) || defined(__APPLE__)
    try {
        WatchMappingRuns(address, len, nativeProt, watchedRuns, &*activeReplaceGuard, &mappingDiscard);
    } catch (...) {
        if (nativeMutatedBytes != nullptr) *nativeMutatedBytes = len;
        throw;
    }
#endif
}

void AddResidentSpan(GuestAllocations::Spans& spans, std::uintptr_t address, std::size_t len) {
#ifdef _WIN32
    std::uintptr_t start = 0;
    std::uintptr_t end = 0;
    if (GuestArena::GuestArenaResidentSpan_nid_postfix(address, len, &start, &end)) spans.emplace_back(start, end - start);
#else
    static_cast<void>(spans);
    static_cast<void>(address);
    static_cast<void>(len);
#endif
}

GuestAllocations::Spans TargetSpans(const void* addr, size_t len) {
    const auto address = reinterpret_cast<std::uintptr_t>(addr);
    GuestAllocations::Spans spans{{address, len}};
    AddResidentSpan(spans, address, len);
    return spans;
}

GuestAllocations::Spans PhysicalViews(std::uint64_t phys, std::size_t len) {
    GuestAllocations::Spans views;
    std::lock_guard lock(g_directLock);
    for (const auto base : MappingsSharingPhys(phys, phys + len)) {
        const auto& mapping = g_directMappings.at(base);
        const auto first = std::max(phys, mapping.phys);
        const auto last = std::min(phys + len, mapping.phys + (mapping.end - base));
        if (first < last) views.emplace_back(base + (first - mapping.phys), last - first);
    }
    return views;
}

void AddAliasSpans(GuestAllocations::Spans& spans, std::uint64_t phys, std::size_t len) {
#ifdef _WIN32
    for (const auto& [address, bytes] : PhysicalViews(phys, len)) AddResidentSpan(spans, address, bytes);
#else
    static_cast<void>(spans);
    static_cast<void>(phys);
    static_cast<void>(len);
#endif
}

bool OverwritesRegistered(const GuestAllocations::Mutation& mutation, const void* addr, size_t len, int flags) {
    return addr != nullptr && (flags & GuestMapFixedFlag) != 0 && (flags & GuestMapNoOverwrite) == 0 && mutation.Overlaps(addr, len);
}

GuestAllocations::Spans FixedMapSpans(const GuestAllocations::Mutation& mutation, const void* addr, size_t len, int flags, int64_t physStart) {
    GuestAllocations::Spans spans;
    if (OverwritesRegistered(mutation, addr, len, flags)) spans = TargetSpans(addr, len);
    if (physStart >= 0) AddAliasSpans(spans, static_cast<std::uint64_t>(physStart), len);
    return spans;
}

bool InMapperWindow(const void* addr, size_t len) {
    std::uintptr_t base = 0;
    std::size_t bytes = 0;
    int error = 0;
    GuestArena::GuestArenaMapperWindow_nid_no_patch(&base, &bytes, &error);
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    return base != 0 && start >= base && len <= bytes && start - base <= bytes - len;
}

bool HasContiguousNativeProtection(std::uintptr_t start, std::uintptr_t end, int nativeProtection) {
    auto it = g_protections.upper_bound(start);
    if (it == g_protections.begin()) return false;
    --it;
    std::uintptr_t cursor = start;
    while (cursor < end && it != g_protections.end() && it->first <= cursor) {
        if (it->second.end <= cursor || it->second.nativeUnknown || LinuxProtFromSce(it->second.prot) != nativeProtection) return false;
        cursor = std::min(end, it->second.end);
        ++it;
    }
    return cursor == end;
}

bool KeepsHostRights(const GuestAllocations::Mutation& mutation, const void* addr, size_t len, int prot) {
    if (!mutation.KeepsRights(addr, len, (prot & 3) != 0, (prot & 2) != 0, (prot & GuestProtGpuReadWrite) != 0, (prot & GuestProtGpuWrite) != 0)) return false;
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    std::lock_guard lock(g_protectionLock);
    return HasContiguousNativeProtection(start, start + len, LinuxProtFromSce(prot));
}

void ForgetNativeProtection(const void* addr, size_t len) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
    std::lock_guard lock(g_protectionLock);
    auto it = g_protections.upper_bound(start);
    if (it != g_protections.begin() && std::prev(it)->second.end > start) --it;
    for (; it != g_protections.end() && it->first < end; ++it) it->second.nativeUnknown = true;
}

void NoteKeptRights(const void* addr, size_t len, int prot) {
    static std::atomic<std::uint64_t> changes{0};
    static std::atomic<std::uint64_t> changedBytes{0};
    const auto bytes = changedBytes.fetch_add(len, std::memory_order_relaxed) + len;
    const auto count = changes.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((count & (count - 1)) == 0) std::fprintf(stderr, "[memory] protection 0x%x of %p+0x%zx leaves the host's rights as they are, so its imports stay (#%llu, %.1f MiB so far)\n", prot, addr, len, static_cast<unsigned long long>(count), static_cast<double>(bytes) / 1048576.0);
}

void ForgetMap(const void* addr, size_t len);

struct ForgetMapAtEnd {
    const void* addr;
    size_t len;
    ~ForgetMapAtEnd() { ForgetMap(addr, len); }
};

class SplitMapsAround {
public:
    SplitMapsAround(const void* addr, size_t len);
    ~SplitMapsAround();
    SplitMapsAround(const SplitMapsAround&) = delete;
    SplitMapsAround& operator=(const SplitMapsAround&) = delete;

private:
    std::uintptr_t start;
    std::uintptr_t end;
};

void Unmap(void* addr, size_t len);
static ProtectionNode MakeProtectionSplitNode();
static void EraseProtectionsNoexcept(std::uintptr_t start, std::uintptr_t end, ProtectionNode& splitNode) noexcept;
static void RecordProtectionNoexcept(std::uintptr_t start, std::uintptr_t end, int prot, ProtectionNode& splitNode, ProtectionNode& newNode, bool shared = false) noexcept;
static std::map<std::uintptr_t, ReservationRange>::node_type MakeReservationSplitNode();
static void EraseReservationsNoexcept(std::uintptr_t start, std::uintptr_t end, std::map<std::uintptr_t, ReservationRange>::node_type& splitNode) noexcept;
static void ResetOrUnmapNativeOrAbort(const char* where, void* addr, size_t len, bool inArena, const void* allocation = nullptr, bool last = false) noexcept;

thread_local void (*t_overlapUnmapPrepare)(size_t) = nullptr;
thread_local void (*t_overlapUnmapObserver)(std::uintptr_t, size_t) noexcept = nullptr;
std::atomic<bool (*)()> g_failAfterOverlapUnmap{nullptr};
std::atomic<bool (*)()> g_failBeforeSerialUnmap{nullptr};
std::atomic<void (*)(void*)> g_serialReleaseObserver{nullptr};

bool RemapFixedIntoRegistered(GuestAllocations::Mutation& mutation, void* addr, size_t len, int prot, int flags, int64_t physStart = -1, bool zero = false) {
    if (addr == nullptr || (flags & GuestMapFixedFlag) == 0 || (flags & GuestMapNoOverwrite) != 0 || !mutation.Covers(addr, len)) return false;
    ValidateRange(addr, len, PS5_PAGE_SIZE);
    Trace("remap fixed %p+0x%zx prot=0x%x phys=0x%llx", addr, len, prot, static_cast<long long>(physStart));
    const auto nativeProtection = LinuxProtFromSce(prot);
    const bool gpu = RegistersGpu(prot, zero);
    const auto address = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = address + len;
    std::size_t pieceCount = 0;
    mutation.ForRegistered(addr, len, [&](const void*, std::size_t) { ++pieceCount; });
    if (t_overlapUnmapPrepare != nullptr) t_overlapUnmapPrepare(pieceCount);
    auto prepared = mutation.PrepareReplace(addr, len, (prot & 3) != 0, (prot & 2) != 0, gpu, gpu && (prot & GuestProtGpuWrite) != 0);
    PreparedRangeNameDrop rangeNames(address, len);
    auto reservationSplit = MakeReservationSplitNode();
    auto protectionSplit = MakeProtectionSplitNode();
    auto protectionNew = MakeProtectionSplitNode();
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
    const bool inArena = GuestArena::GuestArenaContains_nid_postfix(addr, len);
#else
    const bool inArena = KernelArena::Get().Contains(addr, len);
#endif
    ScopedPreparedArenaRelease arenaRelease(inArena ? addr : nullptr, inArena ? len : 0);
#if defined(__linux__) || defined(__APPLE__)
    ScopedPreparedWriteWatchDiscard watchDiscard(addr, len);
    ScopedPreparedWriteWatchDiscard watchDiscardRecovery(addr, len);
#endif
#ifdef _WIN32
    auto pastEndSplit = MakePastEndSplitNode();
#endif
    std::unique_lock directLock(g_directLock);
#if defined(__linux__)
    StagedFlexibleFilesErase stagedFlexible(address, end);
#endif
    if (physStart >= 0) {
        DirectIndexEraseScratch directEraseScratch(std::vector<std::pair<std::uintptr_t, std::uintptr_t>>{{address, end}});
        const auto phys = static_cast<std::uint64_t>(physStart);
        auto existing = g_directMappings.upper_bound(address);
#if defined(__linux__) || defined(__APPLE__)
        const bool sameBacking = existing != g_directMappings.begin() && (--existing)->first <= address && existing->second.end >= end && existing->second.phys + (address - existing->first) == phys && existing->second.nativeProtection == nativeProtection;
#else
        static_cast<void>(existing);
        const bool sameBacking = false;
#endif
        std::size_t nativeMutatedBytes = 0;
#if defined(__linux__) || defined(__APPLE__)
        std::optional<ScopedWriteWatchReplace> writeWatchReplace;
#endif
        try {
#if defined(__linux__)
            bool unchanged = false;
            if (sameBacking && GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(address, len)) {
                std::lock_guard protectionLock(g_protectionLock);
                unchanged = HasContiguousNativeProtection(address, end, nativeProtection);
            }
            if (unchanged) {
                ValidatePhysicalRange(phys, len);
                RequireNotReleasing(phys, len);
            } else {
                AddMapping(address, len, phys, nativeProtection, !sameBacking, &nativeMutatedBytes, &writeWatchReplace);
                if (writeWatchReplace) writeWatchReplace->Release();
            }
#elif defined(__APPLE__)
            AddMapping(address, len, phys, nativeProtection, !sameBacking, &nativeMutatedBytes, &writeWatchReplace);
            if (writeWatchReplace) writeWatchReplace->Release();
#else
            AddMapping(address, len, phys, nativeProtection, !sameBacking, &nativeMutatedBytes);
#endif
        } catch (...) {
            if (nativeMutatedBytes > 0 && !sameBacking) {
                ResetOrUnmapNativeOrAbort("RemapFixedIntoRegistered direct rollback reset", addr, len, inArena);
#if defined(__linux__) || defined(__APPLE__)
                watchDiscardRecovery.Commit(addr, len, PROT_NONE, writeWatchReplace ? &*writeWatchReplace : nullptr);
                if (writeWatchReplace) writeWatchReplace->Release();
#elif defined(__EMSCRIPTEN__)
                try {
                    GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(addr, len, PROT_NONE);
                } catch (const std::exception& error) {
                    AbortCleanupFailure("RemapFixedIntoRegistered direct rollback write-watch discard", addr, len, error.what());
                } catch (...) {
                    AbortCleanupFailure("RemapFixedIntoRegistered direct rollback write-watch discard", addr, len);
                }
#endif
                EraseDirectNoexcept(address, end, directEraseScratch);
#if defined(__linux__)
                stagedFlexible.Commit();
#elif defined(_WIN32)
                ErasePastEndNoexcept(address, end, pastEndSplit);
#endif
                arenaRelease.Commit();
                directLock.unlock();
                prepared.CommitUnmapOnly(t_overlapUnmapObserver);
                EraseReservationsNoexcept(address, end, reservationSplit);
                rangeNames.Commit();
                EraseProtectionsNoexcept(address, end, protectionSplit);
                try { prepared.NotifyUnmap(); } catch (...) {}
            } else {
#if defined(__linux__) || defined(__APPLE__)
                if (writeWatchReplace) writeWatchReplace->Release();
#endif
            }
            throw;
        }
#if defined(__linux__)
        stagedFlexible.Commit();
#elif defined(_WIN32)
        ErasePastEndNoexcept(address, end, pastEndSplit);
#endif
        directLock.unlock();
        prepared.Commit(t_overlapUnmapObserver);
        EraseReservationsNoexcept(address, end, reservationSplit);
        rangeNames.Commit();
        RecordProtectionNoexcept(address, end, prot, protectionSplit, protectionNew);
        prepared.NotifyUnmap();
        return true;
    }
    StagedDirectIndex stagedDirectErase(address, end, std::vector<std::pair<std::uintptr_t, DirectMapping>>{});
#ifdef _WIN32
    bool nativeMutated = false;
    bool directErased = false;
    try {
        if (zero) {
            nativeMutated = true;
            GuestArena::GuestArenaMapZero_nid_postfix(addr, len);
            stagedDirectErase.Commit();
            directErased = true;
        } else {
            nativeMutated = true;
            GuestArena::GuestArenaReset_nid_postfix(addr, len);
            stagedDirectErase.Commit();
            directErased = true;
            if (nativeProtection != PROT_NONE) CommitArenaRange(addr, len, WinProtFromPosix(nativeProtection));
        }
    } catch (...) {
        if (nativeMutated) {
            ResetOrUnmapNativeOrAbort("RemapFixedIntoRegistered Windows anonymous rollback reset", addr, len, inArena);
            if (!directErased) stagedDirectErase.Commit();
            ErasePastEndNoexcept(address, end, pastEndSplit);
            arenaRelease.Commit();
            directLock.unlock();
            prepared.CommitUnmapOnly(t_overlapUnmapObserver);
            EraseReservationsNoexcept(address, end, reservationSplit);
            rangeNames.Commit();
            EraseProtectionsNoexcept(address, end, protectionSplit);
            try { prepared.NotifyUnmap(); } catch (...) {}
        }
        throw;
    }
    if (!directErased) stagedDirectErase.Commit();
    ErasePastEndNoexcept(address, end, pastEndSplit);
    directLock.unlock();
    prepared.Commit(t_overlapUnmapObserver);
    EraseReservationsNoexcept(address, end, reservationSplit);
    rangeNames.Commit();
    RecordProtectionNoexcept(address, end, prot, protectionSplit, protectionNew);
    prepared.NotifyUnmap();
    return true;
#elif defined(__EMSCRIPTEN__)
    try {
        GuestArena::GuestArenaReset_nid_postfix(addr, len);
        GuestArena::GuestArenaCommit_nid_postfix(addr, len, 0x04, PS5_PAGE_SIZE);
    } catch (...) {
        ResetOrUnmapNativeOrAbort("RemapFixedIntoRegistered Emscripten anonymous rollback reset", addr, len, inArena);
        stagedDirectErase.Commit();
        arenaRelease.Commit();
        directLock.unlock();
        prepared.CommitUnmapOnly(t_overlapUnmapObserver);
        EraseReservationsNoexcept(address, end, reservationSplit);
        rangeNames.Commit();
        EraseProtectionsNoexcept(address, end, protectionSplit);
        try { prepared.NotifyUnmap(); } catch (...) {}
        try {
            GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(addr, len, PROT_NONE);
        } catch (const std::exception& error) {
            AbortCleanupFailure("RemapFixedIntoRegistered Emscripten rollback write-watch discard", addr, len, error.what());
        } catch (...) {
            AbortCleanupFailure("RemapFixedIntoRegistered Emscripten rollback write-watch discard", addr, len);
        }
        throw;
    }
    stagedDirectErase.Commit();
    directLock.unlock();
    prepared.Commit(t_overlapUnmapObserver);
    EraseReservationsNoexcept(address, end, reservationSplit);
    rangeNames.Commit();
    RecordProtectionNoexcept(address, end, prot, protectionSplit, protectionNew);
    prepared.NotifyUnmap();
    return true;
#else
    const bool unwatched = nativeProtection == PROT_NONE && InMapperWindow(addr, len);
    {
        ScopedWriteWatchReplace writeWatchReplace;
        if (::mmap(addr, len, nativeProtection, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) {
            throw std::system_error(errno, std::generic_category(), "remap anonymous memory");
        }
        stagedDirectErase.Commit();
#if defined(__linux__)
        stagedFlexible.Commit();
#endif
        directLock.unlock();
        try {
            watchDiscard.Commit(addr, len, nativeProtection, &writeWatchReplace);
            if (!unwatched) GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(addr, len);
            writeWatchReplace.Release();
#if defined(__linux__)
            if (t_mapFlexible && RegistersGpu(prot, zero)) BackFlexibleMapping(addr, len, prot);
#endif
        } catch (...) {
            ResetOrUnmapNativeOrAbort("RemapFixedIntoRegistered anonymous rollback reset", addr, len, inArena);
            watchDiscardRecovery.Commit(addr, len, PROT_NONE, &writeWatchReplace);
            writeWatchReplace.Release();
#if defined(__linux__)
            try {
                ForgetFlexibleFiles(address, end);
            } catch (const std::exception& error) {
                AbortCleanupFailure("RemapFixedIntoRegistered anonymous rollback flexible-files cleanup", addr, len, error.what());
            } catch (...) {
                AbortCleanupFailure("RemapFixedIntoRegistered anonymous rollback flexible-files cleanup", addr, len);
            }
#endif
            arenaRelease.Commit();
            prepared.CommitUnmapOnly(t_overlapUnmapObserver);
            EraseReservationsNoexcept(address, end, reservationSplit);
            rangeNames.Commit();
            EraseProtectionsNoexcept(address, end, protectionSplit);
            try { prepared.NotifyUnmap(); } catch (...) {}
            throw;
        }
    }
    prepared.Commit(t_overlapUnmapObserver);
    EraseReservationsNoexcept(address, end, reservationSplit);
    rangeNames.Commit();
    RecordProtectionNoexcept(address, end, prot, protectionSplit, protectionNew);
    prepared.NotifyUnmap();
    return true;
#endif
}

#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
bool ArenaAvailable() { return GuestArena::GuestArenaAvailable_nid_postfix(); }

void* ArenaCommit(void* addr, size_t len, int prot) {
#ifdef __EMSCRIPTEN__
    static_cast<void>(prot);
    GuestArena::GuestArenaCommit_nid_postfix(addr, len, 0x04, PS5_PAGE_SIZE);
    return addr;
#else
    return mmap(addr, len, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
#endif
}

void ArenaForget(void* addr, size_t len) {
    if (GuestArena::GuestArenaContains_nid_postfix(addr, len)) GuestArena::GuestArenaRelease_nid_postfix(addr, len);
}
#endif

static void ResetOrUnmapNative(void* addr, size_t len, bool inArena, const void* allocation = nullptr, bool last = false) {
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
    static_cast<void>(allocation);
    static_cast<void>(last);
    if (ArenaAvailable() && inArena)
        GuestArena::GuestArenaReset_nid_postfix(addr, len);
    else if (munmap(addr, len) != 0)
        throw std::system_error(errno, std::generic_category(), "munmap failed");
#else
    if (inArena)
        GuestArena::GuestArenaReset_nid_postfix(addr, len);
    else if (last && allocation != nullptr)
        munmap_release(const_cast<void*>(allocation));
    else if (!VirtualFree(addr, len, MEM_DECOMMIT))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "VirtualFree decommit failed");
#endif
}

static void ReleaseOutsideArenaAllocation(void* allocation) {
    if (const auto observer = g_serialReleaseObserver.load(std::memory_order_acquire); observer != nullptr) {
        observer(allocation);
    }
#if defined(_WIN32)
    munmap_release(allocation);
#else
    static_cast<void>(allocation);
#endif
}

static void ResetOrUnmapNativeOrAbort(const char* where, void* addr, size_t len, bool inArena, const void* allocation, bool last) noexcept {
    if (const auto fail = g_failReset.load(std::memory_order_acquire); fail != nullptr && fail()) {
        AbortCleanupFailure(where, addr, len, "injected reset failure");
    }
    try {
        ResetOrUnmapNative(addr, len, inArena, allocation, last);
    } catch (const std::exception& error) {
        AbortCleanupFailure(where, addr, len, error.what());
    } catch (...) {
        AbortCleanupFailure(where, addr, len);
    }
}

void Unmap(void* addr, size_t len) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
    const bool inArena = GuestArena::GuestArenaContains_nid_postfix(addr, len);
    ScopedPreparedArenaRelease arenaRelease(inArena ? addr : nullptr, inArena ? len : 0);
#if defined(__linux__) || defined(__APPLE__)
    ScopedPreparedWriteWatchDiscard watchDiscard(addr, len);
#endif
#if defined(__linux__)
    StagedFlexibleFilesErase stagedFlexible(start, end);
#endif
#if defined(__linux__) || defined(__APPLE__)
    ScopedWriteWatchReplace writeWatchReplace;
    ResetOrUnmapNative(addr, len, inArena);
    watchDiscard.Commit(addr, len, PROT_NONE, &writeWatchReplace);
    writeWatchReplace.Release();
#else
    ResetOrUnmapNative(addr, len, inArena);
#endif
#if defined(__linux__)
    stagedFlexible.Commit();
#endif
    arenaRelease.Commit();
#if defined(__EMSCRIPTEN__)
    GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(addr, len, PROT_NONE);
#endif
#else
    if (KernelArena::Get().Contains(addr, len)) munmap(addr, len);
    else munmap_release(addr);
#endif
}

void* MapPlaced(void* addr, size_t len, int prot, int flags, size_t alignment) {
    ValidateLength(len);
    alignment = ValidateAlignment(alignment);
    constexpr int SupportedFlags = GuestMapFixedFlag | GuestMapNoOverwrite | GuestMapNoCoalesce;
    if ((flags & ~SupportedFlags) != 0) {
        char message[64];
        std::snprintf(message, sizeof(message), "Unsupported memory mapping flags 0x%x", flags);
        throw std::invalid_argument(message);
    }
    if ((flags & GuestMapFixedFlag) != 0) {
        ValidateRange(addr, len, PS5_PAGE_SIZE);
#ifdef _WIN32
        GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
        if ((flags & GuestMapNoOverwrite) != 0) {
            const auto start = reinterpret_cast<std::uintptr_t>(addr);
            auto cursor = start;
            while (cursor - start < len) {
                MEMORY_BASIC_INFORMATION info{};
                if (VirtualQuery(reinterpret_cast<LPCVOID>(cursor), &info, sizeof(info)) != sizeof(info))
                    throw std::system_error(EINVAL, std::generic_category(), "No-overwrite range query failed");
                if (info.State == MEM_FREE) {
                    cursor = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
                    continue;
                }
                const auto regionEnd = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
                if (regionEnd <= cursor) throw std::system_error(EINVAL, std::generic_category(), "No-overwrite range query failed");
                const auto usedEnd = std::min(regionEnd, start + len);
                const auto usedBegin = std::max(reinterpret_cast<std::uintptr_t>(info.BaseAddress), start);
                if (info.State != MEM_RESERVE || !GuestArena::GuestArenaContains_nid_postfix(reinterpret_cast<void*>(usedBegin), usedEnd - usedBegin)) {
                    char busy[160];
                    std::snprintf(busy, sizeof(busy), "No-overwrite range %p+0x%zx is occupied (state=0x%lx prot=0x%lx)", addr, len,
                        (unsigned long)info.State, (unsigned long)info.Protect);
                    throw std::system_error(EEXIST, std::generic_category(), busy);
                }
                cursor = usedEnd;
            }
        }
#endif
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
        if (ArenaAvailable() && !GuestArena::GuestArenaFixedTarget_nid_no_patch(addr, len))
            throw std::invalid_argument("fixed mapping is outside the guest address space arena");
        if (ArenaAvailable()) {
            ScopedPreparedArenaRelease arenaRelease(addr, len);
            GuestArena::GuestArenaMarkUsed_nid_postfix(addr, len);
            if (void* placed = ArenaCommit(addr, len, prot); placed != MAP_FAILED) return placed;
            const int error = errno;
            arenaRelease.Commit();
            throw std::system_error(error, std::generic_category(), "Arena mapping failed");
        }
#endif
#if defined(__linux__) || defined(__EMSCRIPTEN__)
        const int placement = (flags & GuestMapNoOverwrite) != 0 ? MAP_FIXED_NOREPLACE : MAP_FIXED;
        void* result = mmap(addr, len, prot, MAP_PRIVATE | MAP_ANONYMOUS | placement, -1, 0);
#elif defined(__APPLE__)
        void* result = (flags & GuestMapNoOverwrite) != 0 ? MapFixedNoReplace(addr, len, prot) : mmap(addr, len, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
#else
        void* result = mmap(addr, len, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
#endif
        if (result == MAP_FAILED) {
            // return SCE_KERNEL_ERROR_ENOMEM;
            throw std::system_error(errno, std::generic_category(), "Fixed mmap failed");
        }
        return result;
    }
    if (addr) {
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
        if (ArenaAvailable()) {
            void* placed = GuestArena::GuestArenaAllocateFromHint_nid_postfix(
                reinterpret_cast<std::uintptr_t>(addr), len, alignment);
            if (void* committed = ArenaCommit(placed, len, prot); committed != MAP_FAILED) return committed;
            const int error = errno;
            if (!GuestArena::GuestArenaReleaseExact_nid_no_patch(placed, len)) {
                try {
                    ArenaForget(placed, len);
                } catch (const std::exception& releaseError) {
                    AbortCleanupFailure("MapPlaced hint rollback arena release", placed, len, releaseError.what());
                } catch (...) {
                    AbortCleanupFailure("MapPlaced hint rollback arena release", placed, len);
                }
            }
            throw std::system_error(error, std::generic_category(), "Arena mapping failed");
        }
#ifdef __EMSCRIPTEN__
        throw std::runtime_error("the guest address space arena is unavailable");
#else
        return MapAtOrAbove(reinterpret_cast<std::uintptr_t>(addr), len, prot, alignment);
#endif
#else
        return mmap_aligned(len, prot, alignment, reinterpret_cast<std::uintptr_t>(addr));
#endif
    }
#ifdef _WIN32
    return mmap_aligned(len, prot, alignment);
#endif
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
    if (ArenaAvailable()) {
        void* placed = GuestArena::GuestArenaAllocate_nid_postfix(len, alignment);
        if (void* committed = ArenaCommit(placed, len, prot); committed != MAP_FAILED) return committed;
        const int error = errno;
        if (!GuestArena::GuestArenaReleaseExact_nid_no_patch(placed, len)) {
            try {
                ArenaForget(placed, len);
            } catch (const std::exception& releaseError) {
                AbortCleanupFailure("MapPlaced rollback arena release", placed, len, releaseError.what());
            } catch (...) {
                AbortCleanupFailure("MapPlaced rollback arena release", placed, len);
            }
        }
        throw std::system_error(error, std::generic_category(), "Arena mapping failed");
    }
#endif
    if (len > std::numeric_limits<size_t>::max() - alignment) {
        throw std::overflow_error("Aligned mapping size overflow");
    }
    const size_t allocLen = len + alignment;
    void* result = mmap(nullptr, allocLen, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (result == MAP_FAILED) {
        // return SCE_KERNEL_ERROR_ENOMEM;
        throw std::system_error(errno, std::generic_category(), "Aligned mmap failed");
    }
    const auto raw = reinterpret_cast<std::uintptr_t>(result);
    const size_t prefix = (alignment - (raw & (alignment - 1))) & (alignment - 1);
    void* aligned = reinterpret_cast<void*>(raw + prefix);
    const size_t suffix = allocLen - prefix - len;
    if (prefix != 0 && munmap(result, prefix) != 0) {
        const int error = errno;
        try {
            Unmap(result, allocLen);
        } catch (const std::exception& cleanupError) {
            AbortCleanupFailure("MapPlaced prefix rollback unmap", result, allocLen, cleanupError.what());
        } catch (...) {
            AbortCleanupFailure("MapPlaced prefix rollback unmap", result, allocLen);
        }
        throw std::system_error(error, std::generic_category(), "Mapping prefix munmap failed");
    }
    if (suffix != 0 && munmap(reinterpret_cast<void*>(raw + prefix + len), suffix) != 0) {
        const int error = errno;
        try {
            Unmap(aligned, allocLen - prefix);
        } catch (const std::exception& cleanupError) {
            AbortCleanupFailure("MapPlaced suffix rollback unmap", aligned, allocLen - prefix, cleanupError.what());
        } catch (...) {
            AbortCleanupFailure("MapPlaced suffix rollback unmap", aligned, allocLen - prefix);
        }
        throw std::system_error(error, std::generic_category(), "Mapping suffix munmap failed");
    }
    return aligned;
}

void SplitProtection(std::map<std::uintptr_t, ProtectedRange>& protections, std::uintptr_t at) {
    const auto next = protections.lower_bound(at);
    if (next == protections.begin() || std::prev(next)->second.end <= at) return;
    const auto range = std::prev(next);
    protections.emplace_hint(next, at, range->second);
    range->second.end = at;
}

void EraseProtections(std::uintptr_t start, std::uintptr_t end, std::map<std::uintptr_t, ProtectedRange>& protections = g_protections) {
    try {
        SplitProtection(protections, end);
    } catch (const std::bad_alloc&) {
    }
    const auto first = protections.lower_bound(start);
    if (first != protections.begin()) std::prev(first)->second.end = std::min(std::prev(first)->second.end, start);
    protections.erase(first, protections.lower_bound(end));
}

void JoinProtections(std::uintptr_t start, std::uintptr_t end) {
    auto range = g_protections.lower_bound(start);
    if (range != g_protections.begin()) --range;
    while (range != g_protections.end()) {
        const auto next = std::next(range);
        if (next == g_protections.end() || next->first > end) return;
        if (range->second.end == next->first && range->second.map == next->second.map && range->second.prot == next->second.prot && range->second.nativeUnknown == next->second.nativeUnknown) {
            range->second.end = next->second.end;
            g_protections.erase(next);
        } else {
            range = next;
        }
    }
}

void SplitReservationRange(ReservationRanges& ranges, std::uintptr_t at) {
    const auto next = ranges.lower_bound(at);
    if (next == ranges.begin() || std::prev(next)->second.end <= at) return;
    const auto range = std::prev(next);
    ranges.emplace_hint(next, at, range->second);
    range->second.end = at;
}

ReservationRanges TakeReservationRanges(ReservationRanges& ranges, std::uintptr_t start, std::uintptr_t end) {
    SplitReservationRange(ranges, start);
    SplitReservationRange(ranges, end);
    ReservationRanges taken;
    for (auto it = ranges.lower_bound(start); it != ranges.end() && it->first < end;) taken.insert(ranges.extract(it++));
    return taken;
}

void ReturnReservationRange(ReservationRanges::node_type node) {
    const auto range = g_reservations.insert(std::move(node)).position;
    const auto next = std::next(range);
    if (next != g_reservations.end() && next->first == range->second.end && next->second.id == range->second.id) {
        range->second.end = next->second.end;
        g_reservations.erase(next);
    }
    if (range == g_reservations.begin()) return;
    const auto previous = std::prev(range);
    if (previous->second.end != range->first || previous->second.id != range->second.id) return;
    previous->second.end = range->second.end;
    g_reservations.erase(range);
}

void EraseReservations(const void* addr, size_t len) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    std::lock_guard lock(g_reservationLock);
    TakeReservationRanges(g_reservations, start, start + len);
    TakeReservationRanges(g_poolCommits, start, start + len);
}

GuestAllocations::Spans MovePoolCommitment(const void* addr, size_t len, PoolCommitment commitment) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
    GuestAllocations::Spans decommitted;
    std::lock_guard lock(g_reservationLock);
    if (commitment == PoolCommitment::Commit) {
        g_poolCommits.merge(TakeReservationRanges(g_reservations, start, end));
    } else if (commitment == PoolCommitment::Decommit) {
        auto taken = TakeReservationRanges(g_poolCommits, start, end);
        for (const auto& [first, range] : taken) decommitted.emplace_back(first, range.end - first);
        while (!taken.empty()) ReturnReservationRange(taken.extract(taken.begin()));
    }
    return decommitted;
}

static ProtectionNode MakeProtectionSplitNode() {
    std::map<std::uintptr_t, ProtectedRange> protections;
    std::map<std::uintptr_t, std::uintptr_t> shared;
    return {protections.extract(protections.emplace(0, ProtectedRange{0, 0}).first), shared.extract(shared.emplace(0, 0).first)};
}

static void EraseSharedMappingsLocked(std::uintptr_t start, std::uintptr_t end, ProtectionNode& splitNode) noexcept {
    if (start >= end) return;
    auto it = g_sharedMappings.lower_bound(start);
    if (it != g_sharedMappings.begin() && std::prev(it)->second > start) --it;
    while (it != g_sharedMappings.end() && it->first < end) {
        const auto rangeStart = it->first;
        const auto rangeEnd = it->second;
        if (rangeStart < start) {
            it->second = start;
            ++it;
            if (rangeEnd <= end) continue;
            splitNode.shared.key() = end;
            splitNode.shared.mapped() = rangeEnd;
            g_sharedMappings.insert(std::move(splitNode.shared));
            break;
        }
        if (rangeEnd > end) {
            auto node = g_sharedMappings.extract(it);
            node.key() = end;
            g_sharedMappings.insert(std::move(node));
            break;
        }
        it = g_sharedMappings.erase(it);
    }
    g_sharedMappingCount.store(g_sharedMappings.size(), std::memory_order_release);
}

static void EraseProtectionsNoexceptLocked(std::uintptr_t start, std::uintptr_t end, ProtectionNode& splitNode) noexcept {
    auto it = g_protections.lower_bound(start);
    if (it != g_protections.begin() && std::prev(it)->second.end > start) --it;
    while (it != g_protections.end() && it->first < end) {
        const auto rangeStart = it->first;
        const auto range = it->second;
        if (rangeStart < start && range.end > end) {
            it->second.end = start;
            splitNode.protection.key() = end;
            splitNode.protection.mapped() = ProtectedRange{range.end, range.prot, range.map};
            g_protections.insert(std::move(splitNode.protection));
            break;
        }
        if (rangeStart < start) {
            it->second.end = start;
            ++it;
        } else if (range.end > end) {
            auto node = g_protections.extract(it++);
            node.key() = end;
            g_protections.insert(std::move(node));
            break;
        } else {
            it = g_protections.erase(it);
        }
    }
    EraseSharedMappingsLocked(start, end, splitNode);
}

static void EraseProtectionsNoexcept(std::uintptr_t start, std::uintptr_t end, ProtectionNode& splitNode) noexcept {
    std::lock_guard lock(g_protectionLock);
    EraseProtectionsNoexceptLocked(start, end, splitNode);
}

static std::map<std::uintptr_t, ReservationRange>::node_type MakeReservationSplitNode() {
    std::map<std::uintptr_t, ReservationRange> tmp;
    return tmp.extract(tmp.emplace(0, ReservationRange{0, 0}).first);
}

static void EraseReservationRangesNoexcept(ReservationRanges& ranges, std::uintptr_t start, std::uintptr_t end, ReservationRanges::node_type& splitNode) noexcept {
    auto it = ranges.lower_bound(start);
    if (it != ranges.begin() && std::prev(it)->second.end > start) --it;
    while (it != ranges.end() && it->first < end) {
        const auto rangeStart = it->first;
        const auto range = it->second;
        if (rangeStart < start && range.end > end) {
            it->second.end = start;
            splitNode.key() = end;
            splitNode.mapped() = range;
            ranges.insert(std::move(splitNode));
            break;
        }
        if (rangeStart < start) {
            it->second.end = start;
            ++it;
        } else if (range.end > end) {
            auto node = ranges.extract(it++);
            node.key() = end;
            ranges.insert(std::move(node));
            break;
        } else {
            it = ranges.erase(it);
        }
    }
}

static void EraseReservationsNoexcept(std::uintptr_t start, std::uintptr_t end, std::map<std::uintptr_t, ReservationRange>::node_type& splitNode) noexcept {
    std::lock_guard lock(g_reservationLock);
    EraseReservationRangesNoexcept(g_reservations, start, end, splitNode);
    EraseReservationRangesNoexcept(g_poolCommits, start, end, splitNode);
}

static std::uint64_t ReservationMappingSerial([[maybe_unused]] const GuestAllocations::Mutation& mutation,
                                               [[maybe_unused]] const void* addr, [[maybe_unused]] size_t len) {
#ifdef _WIN32
    return 0;
#else
    auto cursor = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = cursor + len;
    std::uint64_t serial = 0;
    while (cursor < end) {
        const auto range = mutation.Lookup(cursor);
        if (!range || !range->releasable || range->mappingSerial == 0 || range->HostReadable() || range->HostWritable()) return 0;
        serial = std::max(serial, range->mappingSerial);
        cursor = range->address + range->bytes;
    }
    return serial;
#endif
}

void RecordReservation(const void* addr, size_t len, std::uint64_t mappingSerial) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
    std::lock_guard lock(g_reservationLock);
    TakeReservationRanges(g_poolCommits, start, end);
    auto first = g_reservations.lower_bound(start);
    if (first != g_reservations.begin() && std::prev(first)->second.end > start) --first;
    const auto last = g_reservations.lower_bound(end);

    ReservationRanges replacement;
    if (first != last && first->first < start)
        replacement.emplace(first->first, ReservationRange{start, first->second.mappingSerial, first->second.id});
    replacement.emplace(start, ReservationRange{end, mappingSerial, ++MemoryState().lastReservationId});
    if (first != last && std::prev(last)->second.end > end) replacement.emplace(end, std::prev(last)->second);
    g_reservations.erase(first, last);
    g_reservations.merge(replacement);
}

std::optional<std::pair<std::uintptr_t, ReservationRange>> FindReservationRange(const ReservationRanges& ranges, std::uintptr_t addr) {
    std::lock_guard lock(g_reservationLock);
    const auto next = ranges.upper_bound(addr);
    if (next == ranges.begin()) return std::nullopt;
    const auto containing = std::prev(next);
    if (addr >= containing->second.end) return std::nullopt;
    return *containing;
}

auto FindReservation(std::uintptr_t addr) { return FindReservationRange(g_reservations, addr); }

auto FindPoolCommit(std::uintptr_t addr) { return FindReservationRange(g_poolCommits, addr); }

int ReportedProtection(int prot) {
    if ((prot & 0x2) != 0) prot |= 0x1;
    if ((prot & 0x80) != 0) prot |= 0x40;
    if ((prot & 0x200) != 0) prot |= 0x100;
    return prot;
}

void ForgetMap(const void* addr, size_t len) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    std::lock_guard lock(g_protectionLock);
    EraseProtections(start, start + len);
}

SplitMapsAround::SplitMapsAround(const void* addr, size_t len) : start(reinterpret_cast<std::uintptr_t>(addr)), end(start + len) {
    std::lock_guard lock(g_protectionLock);
    try {
        SplitProtection(g_protections, start);
        SplitProtection(g_protections, end);
    } catch (...) {
        JoinProtections(start, end);
        throw;
    }
}

SplitMapsAround::~SplitMapsAround() {
    std::lock_guard lock(g_protectionLock);
    JoinProtections(start, end);
}

void RecordMap(const void* addr, size_t len, int prot) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    std::lock_guard lock(g_protectionLock);
    EraseProtections(start, start + len);
    g_protections.emplace(start, ProtectedRange{start + len, ReportedProtection(prot), ++MemoryState().lastMap});
    if (len != 0 && (prot & GuestProtGpuReadWrite) != 0) g_gpuMapped = true;
}

void RecordProtection(const void* addr, size_t len, int prot) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
    std::lock_guard lock(g_protectionLock);
    try {
        SplitProtection(g_protections, start);
        SplitProtection(g_protections, end);
        auto range = g_protections.lower_bound(start);
        for (auto cursor = start; cursor < end; ++range) {
            if (range == g_protections.end() || range->first > cursor) range = g_protections.emplace_hint(range, cursor, ProtectedRange{range == g_protections.end() ? end : std::min(end, range->first), 0});
            range->second.prot = ReportedProtection(prot);
            range->second.nativeUnknown = false;
            cursor = range->second.end;
        }
    } catch (...) {
        EraseProtections(start, end);
        throw;
    }
    JoinProtections(start, end);
    if (len != 0 && (prot & GuestProtGpuReadWrite) != 0) g_gpuMapped = true;
}

static void RecordProtectionNoexcept(std::uintptr_t start, std::uintptr_t end, int prot, ProtectionNode& splitNode, ProtectionNode& newNode, bool shared) noexcept {
    std::lock_guard lock(g_protectionLock);
    EraseProtectionsNoexceptLocked(start, end, splitNode);
    if (prot >= 0) {
        newNode.protection.key() = start;
        newNode.protection.mapped() = ProtectedRange{end, ReportedProtection(prot), ++MemoryState().lastMap};
        if ((prot & GuestProtGpuReadWrite) != 0) g_gpuMapped = true;
        g_protections.insert(std::move(newNode.protection));
    }
    if (shared) {
        newNode.shared.key() = start;
        newNode.shared.mapped() = end;
        g_sharedMappings.insert(std::move(newNode.shared));
        g_sharedMappingCount.store(g_sharedMappings.size(), std::memory_order_release);
    }
}

void* MapAligned(void* addr, size_t len, int prot, int flags, size_t alignment, [[maybe_unused]] bool watch = true) {
    void* mapped = MapPlaced(addr, len, prot, flags, alignment);
#if defined(__linux__) || defined(__APPLE__)
    if (watch) {
        try {
            GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(mapped, len);
        } catch (...) {
            const bool inArena = GuestArena::GuestArenaContains_nid_postfix(mapped, len);
            ResetOrUnmapNativeOrAbort("MapAligned rollback after watch register failure", mapped, len, inArena);
            if (inArena && !GuestArena::GuestArenaReleaseExact_nid_no_patch(mapped, len)) {
                try {
                    GuestArena::GuestArenaRelease_nid_postfix(mapped, len);
                } catch (const std::exception& error) {
                    AbortCleanupFailure("MapAligned rollback arena release", mapped, len, error.what());
                } catch (...) {
                    AbortCleanupFailure("MapAligned rollback arena release", mapped, len);
                }
            }
            throw;
        }
    }
#endif
    return mapped;
}

#if defined(__linux__) || defined(__APPLE__)
static void ReleaseFailedPlacementStaged(void* mapped, size_t len, bool inArena, ScopedPreparedArenaRelease& arenaRelease, std::map<std::uintptr_t, ReservationRange>::node_type& reservationSplit, ProtectionNode& protectionSplit, ScopedWriteWatchReplace* replaceGuard = nullptr, ScopedPreparedWriteWatchDiscard* preparedDiscard = nullptr) noexcept {
#else
static void ReleaseFailedPlacementStaged(void* mapped, size_t len, bool inArena, ScopedPreparedArenaRelease& arenaRelease, std::map<std::uintptr_t, ReservationRange>::node_type& reservationSplit, ProtectionNode& protectionSplit) noexcept {
#endif
    ResetOrUnmapNativeOrAbort("ReleaseFailedPlacementStaged rollback reset", mapped, len, inArena);
    const auto start = reinterpret_cast<std::uintptr_t>(mapped);
    const auto end = start + len;
#if defined(__linux__)
    try {
        ForgetFlexibleFiles(start, end);
    } catch (const std::exception& error) {
        AbortCleanupFailure("ReleaseFailedPlacementStaged rollback flexible-files cleanup", mapped, len, error.what());
    } catch (...) {
        AbortCleanupFailure("ReleaseFailedPlacementStaged rollback flexible-files cleanup", mapped, len);
    }
#endif
    arenaRelease.Commit();
    EraseReservationsNoexcept(start, end, reservationSplit);
    EraseProtectionsNoexcept(start, end, protectionSplit);
#if defined(__linux__) || defined(__APPLE__)
    if (preparedDiscard != nullptr) {
        preparedDiscard->Commit(mapped, len, PROT_NONE, replaceGuard);
    } else {
        try {
            if (replaceGuard != nullptr) replaceGuard->Discard(mapped, len, PROT_NONE);
            else GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(mapped, len, PROT_NONE);
        } catch (const std::exception& error) {
            AbortCleanupFailure("ReleaseFailedPlacementStaged rollback write-watch discard", mapped, len, error.what());
        } catch (...) {
            AbortCleanupFailure("ReleaseFailedPlacementStaged rollback write-watch discard", mapped, len);
        }
    }
    if (replaceGuard != nullptr) replaceGuard->Release();
#elif defined(__EMSCRIPTEN__)
    try {
        GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(mapped, len, PROT_NONE);
    } catch (const std::exception& error) {
        AbortCleanupFailure("ReleaseFailedPlacementStaged rollback write-watch discard", mapped, len, error.what());
    } catch (...) {
        AbortCleanupFailure("ReleaseFailedPlacementStaged rollback write-watch discard", mapped, len);
    }
#endif
}

#if defined(__linux__) || defined(__APPLE__)
static void ReleaseFailedPlacementFresh(void* mapped, size_t len, bool inArena, std::map<std::uintptr_t, ReservationRange>::node_type& reservationSplit, ProtectionNode& protectionSplit, ScopedWriteWatchReplace* replaceGuard = nullptr, ScopedPreparedWriteWatchDiscard* preparedDiscard = nullptr) noexcept {
#else
static void ReleaseFailedPlacementFresh(void* mapped, size_t len, bool inArena, std::map<std::uintptr_t, ReservationRange>::node_type& reservationSplit, ProtectionNode& protectionSplit) noexcept {
#endif
    ResetOrUnmapNativeOrAbort("ReleaseFailedPlacementFresh rollback reset", mapped, len, inArena, mapped, true);
    const auto start = reinterpret_cast<std::uintptr_t>(mapped);
    const auto end = start + len;
#if defined(__linux__)
    try {
        ForgetFlexibleFiles(start, end);
    } catch (const std::exception& error) {
        AbortCleanupFailure("ReleaseFailedPlacementFresh rollback flexible-files cleanup", mapped, len, error.what());
    } catch (...) {
        AbortCleanupFailure("ReleaseFailedPlacementFresh rollback flexible-files cleanup", mapped, len);
    }
#endif
    if (inArena && !GuestArena::GuestArenaReleaseExact_nid_no_patch(mapped, len)) {
        try {
            GuestArena::GuestArenaRelease_nid_postfix(mapped, len);
        } catch (const std::exception& error) {
            AbortCleanupFailure("ReleaseFailedPlacementFresh rollback arena release", mapped, len, error.what());
        } catch (...) {
            AbortCleanupFailure("ReleaseFailedPlacementFresh rollback arena release", mapped, len);
        }
    }
    EraseReservationsNoexcept(start, end, reservationSplit);
    EraseProtectionsNoexcept(start, end, protectionSplit);
#if defined(__linux__) || defined(__APPLE__)
    if (preparedDiscard != nullptr) {
        preparedDiscard->Commit(mapped, len, PROT_NONE, replaceGuard);
    } else {
        try {
            if (replaceGuard != nullptr) replaceGuard->Discard(mapped, len, PROT_NONE);
            else GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(mapped, len, PROT_NONE);
        } catch (const std::exception& error) {
            AbortCleanupFailure("ReleaseFailedPlacementFresh rollback write-watch discard", mapped, len, error.what());
        } catch (...) {
            AbortCleanupFailure("ReleaseFailedPlacementFresh rollback write-watch discard", mapped, len);
        }
    }
    if (replaceGuard != nullptr) replaceGuard->Release();
#elif defined(__EMSCRIPTEN__)
    try {
        GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(mapped, len, PROT_NONE);
    } catch (const std::exception& error) {
        AbortCleanupFailure("ReleaseFailedPlacementFresh rollback write-watch discard", mapped, len, error.what());
    } catch (...) {
        AbortCleanupFailure("ReleaseFailedPlacementFresh rollback write-watch discard", mapped, len);
    }
#endif
}

#if defined(__linux__) || defined(__APPLE__)
static void FinishFailedOverlapReplacementStaged(GuestAllocations::Mutation::PreparedReplace& prepared, void* placed, size_t len, bool inArena, ScopedPreparedArenaRelease& arenaRelease, std::map<std::uintptr_t, ReservationRange>::node_type& reservationSplit, ProtectionNode& protectionSplit, ScopedWriteWatchReplace* replaceGuard = nullptr, ScopedPreparedWriteWatchDiscard* preparedDiscard = nullptr) noexcept {
    ReleaseFailedPlacementStaged(placed, len, inArena, arenaRelease, reservationSplit, protectionSplit, replaceGuard, preparedDiscard);
#else
static void FinishFailedOverlapReplacementStaged(GuestAllocations::Mutation::PreparedReplace& prepared, void* placed, size_t len, bool inArena, ScopedPreparedArenaRelease& arenaRelease, std::map<std::uintptr_t, ReservationRange>::node_type& reservationSplit, ProtectionNode& protectionSplit) noexcept {
    ReleaseFailedPlacementStaged(placed, len, inArena, arenaRelease, reservationSplit, protectionSplit);
#endif
    prepared.CommitUnmapOnly(t_overlapUnmapObserver);
    try { prepared.NotifyUnmap(); } catch (...) {}
}

void ValidateOutput(void** addr) {
    if (!addr) {
        // return SCE_KERNEL_ERROR_EINVAL;
        throw std::invalid_argument("Null memory mapping output");
    }
}

#if defined(__linux__) || defined(__APPLE__)
class ScopedFixedReplacementGaps {
public:
    ScopedFixedReplacementGaps(GuestAllocations::Mutation& mutation, void* addr, size_t len) {
        const auto start = reinterpret_cast<std::uintptr_t>(addr);
        const auto end = start + len;
        auto cursor = start;
        std::size_t pieceCount = 0;
        mutation.ForRegistered(addr, len, [&](const void* piece, std::size_t bytes) {
            const auto pieceStart = reinterpret_cast<std::uintptr_t>(piece);
            if (pieceStart > cursor) gaps.emplace_back(cursor, pieceStart - cursor);
            ++pieceCount;
            cursor = pieceStart + bytes;
        });
        if (cursor < end) gaps.emplace_back(cursor, end - cursor);
        if (t_overlapUnmapPrepare != nullptr) t_overlapUnmapPrepare(pieceCount);
        if (!ArenaAvailable()) return;
        preparedReleases.reserve(gaps.size());
        for (const auto& [gapStart, gapBytes] : gaps) {
            preparedReleases.emplace_back(reinterpret_cast<void*>(gapStart), gapBytes);
        }
        std::size_t marked = 0;
        try {
            for (const auto& [gapStart, gapBytes] : gaps) {
                GuestArena::GuestArenaMarkUsed_nid_postfix(reinterpret_cast<void*>(gapStart), gapBytes);
                ++marked;
            }
        } catch (...) {
            for (std::size_t i = 0; i < marked; ++i) {
                preparedReleases[i].Commit();
            }
            throw;
        }
        active = true;
    }

    ~ScopedFixedReplacementGaps() noexcept {
        if (!active) return;
        for (auto& release : preparedReleases) {
            release.Commit();
        }
    }

    void Commit() noexcept { active = false; }

private:
    std::vector<std::pair<std::uintptr_t, std::size_t>> gaps;
    std::vector<ScopedPreparedArenaRelease> preparedReleases;
    bool active = false;
};
#elif defined(_WIN32)
class ScopedWindowsReplacementGaps {
public:
    ScopedWindowsReplacementGaps(const GuestAllocations::Mutation& mutation, void* addr, size_t len, int commitProt) {
        const auto start = reinterpret_cast<std::uintptr_t>(addr);
        const auto end = start + len;
        std::uintptr_t cursor = start;
        std::size_t pieceCount = 0;
        mutation.ForRegistered(addr, len, [&](const void* piece, std::size_t bytes) {
            ++pieceCount;
            const auto pieceStart = reinterpret_cast<std::uintptr_t>(piece);
            if (pieceStart > cursor) gaps.emplace_back(cursor, pieceStart - cursor);
            cursor = std::max(cursor, pieceStart + bytes);
        });
        if (cursor < end) gaps.emplace_back(cursor, end - cursor);
        if (t_overlapUnmapPrepare != nullptr) t_overlapUnmapPrepare(pieceCount);
        auto& arena = KernelArena::Get();
        if (!arena.Contains(addr, len)) return;
        committedBytes.assign(gaps.size(), 0);
        preparedReleases.reserve(gaps.size());
        for (const auto& [gapStart, gapBytes] : gaps) {
            preparedReleases.emplace_back(reinterpret_cast<void*>(gapStart), gapBytes);
        }
        const DWORD winProt = commitProt != PROT_NONE ? WinProtFromPosix(commitProt) : 0;
        try {
            for (std::size_t i = 0; i < gaps.size(); ++i) {
                const auto [gapStart, gapBytes] = gaps[i];
                arena.MarkUsed(reinterpret_cast<void*>(gapStart), gapBytes);
                markedCount = i + 1;
                if (commitProt != PROT_NONE) {
                    for (std::size_t off = 0; off < gapBytes; off += PS5_PAGE_SIZE) {
                        if (const auto fail = g_failAfterOverlapUnmap.load(std::memory_order_acquire); fail != nullptr && fail()) {
                            throw std::system_error(ENOMEM, std::generic_category(), "injected placement failure during gap commit");
                        }
                        void* page = reinterpret_cast<void*>(gapStart + off);
                        committedBytes[i] = off + PS5_PAGE_SIZE;
                        CommitArenaRange(page, PS5_PAGE_SIZE, winProt);
                    }
                }
            }
        } catch (...) {
            Rollback();
            throw;
        }
        active = true;
    }

    ~ScopedWindowsReplacementGaps() noexcept {
        if (active) Rollback();
    }

    void Commit() noexcept { active = false; }

private:
    void Rollback() noexcept {
        for (std::size_t i = markedCount; i > 0; --i) {
            const auto [gapStart, gapBytes] = gaps[i - 1];
            const std::size_t committed = committedBytes[i - 1];
            if (committed != 0) {
                try {
                    GuestArena::GuestArenaReset_nid_postfix(reinterpret_cast<void*>(gapStart), committed);
                } catch (const std::exception& error) {
                    AbortCleanupFailure("ScopedWindowsReplacementGaps rollback reset", reinterpret_cast<const void*>(gapStart), committed, error.what());
                } catch (...) {
                    AbortCleanupFailure("ScopedWindowsReplacementGaps rollback reset", reinterpret_cast<const void*>(gapStart), committed);
                }
            }
            preparedReleases[i - 1].Commit();
        }
        markedCount = 0;
        active = false;
    }

    std::vector<std::pair<std::uintptr_t, std::size_t>> gaps;
    std::vector<std::size_t> committedBytes;
    std::vector<ScopedPreparedArenaRelease> preparedReleases;
    std::size_t markedCount = 0;
    bool active = false;
};
#endif

}

ScopedOverlapUnmapObserver::ScopedOverlapUnmapObserver(void (*prepare)(size_t), void (*callback)(std::uintptr_t, size_t) noexcept) noexcept
    : previousPrepare(t_overlapUnmapPrepare), previous(t_overlapUnmapObserver) {
    t_overlapUnmapPrepare = prepare;
    t_overlapUnmapObserver = callback;
}

ScopedOverlapUnmapObserver::~ScopedOverlapUnmapObserver() noexcept {
    t_overlapUnmapPrepare = previousPrepare;
    t_overlapUnmapObserver = previous;
}

bool Reserved(const void* addr, size_t len) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
    std::lock_guard lock(g_reservationLock);
    auto it = g_reservations.upper_bound(start);
    if (it == g_reservations.begin()) return false;
    auto cursor = start;
    for (--it; it != g_reservations.end() && it->first <= cursor; ++it) {
        cursor = std::max(cursor, it->second.end);
        if (cursor >= end) return true;
    }
    return false;
}

static bool RegisteredPiecesReleasable(const GuestAllocations::Mutation& mutation, const void* addr, size_t len) {
    bool releasable = true;
    mutation.ForRegistered(addr, len, [&](const void* piece, std::size_t bytes) { releasable = releasable && mutation.Covers(piece, bytes); });
    return releasable;
}

void UnmapRegistered(GuestAllocations::Mutation& mutation, void* addr, size_t len) {
    if (t_overlapUnmapPrepare != nullptr) {
        std::size_t pieces = 0;
        mutation.ForRegistered(addr, len, [&](const void*, std::size_t) { ++pieces; });
        t_overlapUnmapPrepare(pieces);
    }
    PreparedRangeNameDrop rangeNames(reinterpret_cast<std::uintptr_t>(addr), len);
    std::exception_ptr postUnmapFailure;
    mutation.Unmap(addr, len, [&](const void* piece, std::size_t pieceBytes, const void* allocation, bool last) {
        auto* pieceAddress = const_cast<void*>(piece);
        const auto pieceStart = reinterpret_cast<std::uintptr_t>(piece);
        const auto pieceEnd = pieceStart + pieceBytes;
        auto reservationSplit = MakeReservationSplitNode();
        auto protectionSplit = MakeProtectionSplitNode();
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
        const bool inArena = GuestArena::GuestArenaContains_nid_postfix(pieceAddress, pieceBytes);
#else
        const bool inArena = KernelArena::Get().Contains(pieceAddress, pieceBytes);
        auto pastEndSplit = MakePastEndSplitNode();
#endif
        ScopedPreparedArenaRelease arenaRelease(inArena ? pieceAddress : nullptr, inArena ? pieceBytes : 0);
#if defined(__linux__) || defined(__APPLE__)
        ScopedPreparedWriteWatchDiscard watchDiscard(pieceAddress, pieceBytes);
#endif
        {
            std::lock_guard lock(g_directLock);
#if defined(_WIN32)
            DirectIndexEraseScratch directEraseScratch(std::vector<std::pair<std::uintptr_t, std::uintptr_t>>{{pieceStart, pieceEnd}}, true);
            std::size_t resetBytes = 0;
            try {
                if (inArena) {
                    GuestArena::GuestArenaResetChecked_nid_no_patch(pieceAddress, pieceBytes, &resetBytes);
                } else {
                    ResetOrUnmapNative(pieceAddress, pieceBytes, inArena, allocation, last);
                    resetBytes = pieceBytes;
                }
            } catch (...) {
                if (resetBytes > 0) {
                    EraseDirectNoexcept(pieceStart, pieceStart + resetBytes, directEraseScratch);
                    ErasePastEndNoexcept(pieceStart, pieceStart + resetBytes, pastEndSplit);
                }
                throw;
            }
            EraseDirectNoexcept(pieceStart, pieceEnd, directEraseScratch);
            ErasePastEndNoexcept(pieceStart, pieceEnd, pastEndSplit);
            arenaRelease.Commit();
#else
            StagedDirectIndex stagedErase(pieceStart, pieceEnd, {});
#if defined(__linux__)
            StagedFlexibleFilesErase stagedFlexible(pieceStart, pieceEnd);
#endif
#if defined(__linux__) || defined(__APPLE__)
            ScopedWriteWatchReplace writeWatchReplace;
            ResetOrUnmapNative(pieceAddress, pieceBytes, inArena, allocation, last);
            watchDiscard.Commit(pieceAddress, pieceBytes, PROT_NONE, &writeWatchReplace);
            writeWatchReplace.Release();
#else
            ResetOrUnmapNative(pieceAddress, pieceBytes, inArena, allocation, last);
#endif
            stagedErase.Commit();
#if defined(__linux__)
            stagedFlexible.Commit();
#endif
            arenaRelease.Commit();
#endif
        }
        EraseReservationsNoexcept(pieceStart, pieceEnd, reservationSplit);
        EraseProtectionsNoexcept(pieceStart, pieceEnd, protectionSplit);
        if (t_overlapUnmapObserver != nullptr) {
            t_overlapUnmapObserver(pieceStart, pieceBytes);
        }
#if defined(__EMSCRIPTEN__)
        try {
            GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(pieceAddress, pieceBytes, PROT_NONE);
        } catch (...) {
            if (!postUnmapFailure) postUnmapFailure = std::current_exception();
        }
#endif
    });
    rangeNames.Commit();
    if (postUnmapFailure) std::rethrow_exception(postUnmapFailure);
}

void ValidateFixedPlacement(GuestAllocations::Mutation& mutation, void* addr, size_t len, int prot, int flags, size_t alignment) {
    constexpr int SupportedFlags = GuestMapFixedFlag | GuestMapNoOverwrite | GuestMapNoCoalesce;
    ValidateLength(len);
    ValidateAlignment(alignment);
    LinuxProtFromSce(prot);
    if ((flags & ~SupportedFlags) != 0) {
        char message[64];
        std::snprintf(message, sizeof(message), "Unsupported memory mapping flags 0x%x", flags);
        throw std::invalid_argument(message);
    }
    if ((flags & GuestMapFixedFlag) == 0) return;
    ValidateRange(addr, len, PS5_PAGE_SIZE);
#ifdef _WIN32
    GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
#endif
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
    if (ArenaAvailable() && !GuestArena::GuestArenaFixedTarget_nid_no_patch(addr, len))
        throw std::invalid_argument("fixed mapping is outside the guest address space arena");
#endif
    if ((flags & GuestMapNoOverwrite) == 0) {
        if (!RegisteredPiecesReleasable(mutation, addr, len)) mutation.RequireAvailable(addr, len);
    } else {
        mutation.RequireAvailable(addr, len);
    }
}

void ReplaceFixedOverlap(GuestAllocations::Mutation& mutation, void* addr, size_t len, int flags) {
    if (addr == nullptr || (flags & GuestMapFixedFlag) == 0) return;
    if ((flags & GuestMapNoOverwrite) == 0 && mutation.Overlaps(addr, len)) UnmapRegistered(mutation, addr, len);
    mutation.RequireAvailable(addr, len);
    if (const auto fail = g_failAfterOverlapUnmap.load(std::memory_order_acquire); fail != nullptr && fail()) {
        throw std::system_error(ENOMEM, std::generic_category(), "injected placement failure after overlap unmap");
    }
}

void RequireFixedTarget(void* addr, size_t len, int flags, size_t alignment, int prot) {
    if (addr == nullptr || (flags & GuestMapFixedFlag) == 0 || !GuestArena::GuestArenaMapperOnly_nid_no_patch(addr, len)) return;
    ValidateAlignment(alignment);
    ValidateRange(addr, len, PS5_PAGE_SIZE);
    if ((flags & ~(GuestMapFixedFlag | GuestMapNoOverwrite | GuestMapNoCoalesce)) != 0) throw std::invalid_argument("Unsupported memory mapping flags");
    LinuxProtFromSce(prot);
    GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
}

bool FixedReserveValid(const void* addr, size_t len, size_t alignment) {
    if (alignment == 0) alignment = PS5_PAGE_SIZE;
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    return alignment >= PS5_PAGE_SIZE && (alignment & (alignment - 1)) == 0 && (start & (alignment - 1)) == 0 && len <= std::numeric_limits<std::uintptr_t>::max() - start;
}

void RequireProtectTarget(const void* addr, size_t len, int prot) {
    const auto address = reinterpret_cast<std::uintptr_t>(addr);
    constexpr auto pageMask = static_cast<std::uintptr_t>(PS5_PAGE_SIZE - 1);
    const auto limit = std::numeric_limits<std::uintptr_t>::max();
    if (address == 0 || len == 0 || len > limit - address || address + len > limit - pageMask || (prot & ~0x3F7) != 0) return;
    GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
}

bool FixedNoOverwriteConflict(const GuestAllocations::Mutation& mutation, void* addr, size_t len, int flags) {
    if (addr == nullptr || (flags & GuestMapFixedFlag) == 0 || (flags & GuestMapNoOverwrite) == 0) return false;
    return mutation.Overlaps(addr, len);
}

bool FixedInSystemReserved(void* addr, size_t len, int flags) {
    return addr != nullptr && (flags & GuestMapFixedFlag) != 0 && GuestArena::GuestArenaOverlapsSystemReserved_nid_no_patch(reinterpret_cast<std::uintptr_t>(addr), len);
}

int PlaceHintInReservation(void** addr, size_t len, int flags, size_t alignment) {
    if (*addr == nullptr || (flags & GuestMapFixedFlag) != 0) return flags;
    alignment = ValidateAlignment(alignment);
    constexpr auto top = std::numeric_limits<std::uintptr_t>::max();
    const auto hint = reinterpret_cast<std::uintptr_t>(*addr);
    if (hint > top - (alignment - 1)) return flags;
    const auto placed = (hint + alignment - 1) & ~(alignment - 1);
    if (len > top - placed || GuestArena::GuestArenaMapperOnly_nid_no_patch(reinterpret_cast<void*>(placed), len) || !Reserved(reinterpret_cast<void*>(placed), len)) return flags;
    *addr = reinterpret_cast<void*>(placed);
    return flags | GuestMapFixedFlag;
}

struct Placement {
    void* address;
    int flags;

    bool Fixed() const { return address != nullptr && (flags & GuestMapFixedFlag) != 0; }
    bool operator==(const Placement&) const = default;
};

Placement ResolvePlacement(void* hint, size_t len, int flags, size_t alignment) {
    Placement placement{hint, flags};
    placement.flags = PlaceHintInReservation(&placement.address, len, flags, alignment);
    return placement;
}

std::optional<Placement> PlaceMap(GuestAllocations::Mutation& mutation, void* hint, size_t len, int flags, size_t alignment, int64_t physStart, std::chrono::steady_clock::time_point deadline, bool exclusive = false) {
    Placement placement{};
    do {
        if (exclusive && mutation.Overlaps(hint, len)) return std::nullopt;
        if (FixedNoOverwriteConflict(mutation, hint, len, flags)) return std::nullopt;
        placement = ResolvePlacement(hint, len, flags, alignment);
    } while (mutation.WaitedForPins(FixedMapSpans(mutation, placement.address, len, placement.flags, physStart), deadline));
    if (t_overlapUnmapPrepare != nullptr) t_overlapUnmapPrepare(0);
    return placement;
}

static bool StageFixedSlot(MapReceipt* receipt, void* hint, const Placement& placement) {
    if (receipt == nullptr || receipt->guestSlot == nullptr) return true;
    receipt->slotWritten = false;
    if (!placement.Fixed()) return true;
    if (placement.address != hint) {
        const int savedErrno = errno;
        const bool written = GuestCopyOut_nid_no_patch(receipt->guestSlot, &placement.address, sizeof(placement.address));
        errno = savedErrno;
        if (!written) return false;
    }
    receipt->slotWritten = true;
    return true;
}

static int BeginMap(std::optional<GuestAllocations::Mutation>& mutation, Placement& placement, void* hint, size_t len, int flags, size_t alignment, int64_t physStart, bool exclusive, MapReceipt* receipt) {
    const auto deadline = GuestAllocations::GuestAllocationsPinDeadline_nid_postfix();
    for (;;) {
        const auto staged = ResolvePlacement(hint, len, flags, alignment);
        if (!exclusive && !StageFixedSlot(receipt, hint, staged)) return SCE_KERNEL_ERROR_EFAULT;
        mutation.emplace();
        const auto placed = PlaceMap(*mutation, hint, len, flags, alignment, physStart, deadline, exclusive);
        if (!placed) return SCE_KERNEL_ERROR_ENOMEM;
        if (*placed == staged) {
            placement = staged;
            return 0;
        }
        mutation.reset();
    }
}

static void RecordMapReceipt(const GuestAllocations::Mutation& mutation, const void* addr, size_t len, bool wasFixed, MapReceipt* receipt) {
    if (receipt == nullptr) return;
    receipt->wasFixed = wasFixed;
    receipt->mappingSerial = 0;
    if (addr == nullptr || len == 0) return;
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto range = mutation.Lookup(start);
    if (range && range->address == start && range->bytes >= len) {
        receipt->mappingSerial = range->mappingSerial;
    }
}

std::atomic<void (*)()> g_retypePause{nullptr};

static void PauseBeforeRetype() {
    if (const auto pause = g_retypePause.load(std::memory_order_acquire)) pause();
}

static int MapHeldDirect(std::optional<GuestAllocations::Mutation>& begun, void** addr, size_t len, int prot, int flags, int64_t physStart, size_t alignment, MapReceipt* receipt) {
    Placement placement{};
    if (const int error = BeginMap(begun, placement, *addr, len, flags, alignment, physStart, false, receipt); error != 0) return error;
    auto& mutation = *begun;
    void* placed = placement.address;
    flags = placement.flags;
    const bool effectiveFixed = placement.Fixed();
    if (RemapFixedIntoRegistered(mutation, placed, len, prot, flags, physStart)) {
        RecordMapReceipt(mutation, placed, len, effectiveFixed, receipt);
        *addr = placed;
        return 0;
    }
    if (FixedInSystemReserved(placed, len, flags)) return SCE_KERNEL_ERROR_ENOMEM;
    ValidateFixedPlacement(mutation, placed, len, prot, flags, alignment);
#if defined(__linux__) || defined(__APPLE__)
    const bool atomicOverlap = placed != nullptr && (flags & GuestMapFixedFlag) != 0 && (flags & GuestMapNoOverwrite) == 0 && mutation.Overlaps(placed, len);
    if (atomicOverlap) {
        const auto placedStart = reinterpret_cast<std::uintptr_t>(placed);
        const auto placedEnd = placedStart + len;
        PreparedRangeNameDrop rangeNames(placedStart, len);
        auto prepared = mutation.PrepareReplace(placed, len, (prot & 3) != 0, (prot & 2) != 0, (prot & GuestProtGpuReadWrite) != 0, (prot & GuestProtGpuWrite) != 0);
        ScopedFixedReplacementGaps gaps(mutation, placed, len);
        const bool inArena = GuestArena::GuestArenaContains_nid_postfix(placed, len);
        ScopedPreparedArenaRelease arenaRelease(inArena ? placed : nullptr, inArena ? len : 0);
        ScopedPreparedWriteWatchDiscard watchDiscardRecovery(placed, len);
        auto reservationSplit = MakeReservationSplitNode();
        auto protectionSplit = MakeProtectionSplitNode();
        auto protectionNew = MakeProtectionSplitNode();
        std::size_t nativeMutatedBytes = 0;
        {
            std::unique_lock lock(g_directLock);
            DirectIndexEraseScratch directEraseScratch(std::vector<std::pair<std::uintptr_t, std::uintptr_t>>{{placedStart, placedEnd}});
#if defined(__linux__)
            StagedFlexibleFilesErase stagedFlexible(placedStart, placedEnd);
#endif
            std::optional<ScopedWriteWatchReplace> writeWatchReplace;
            try {
                ValidatePhysicalRange(static_cast<std::uint64_t>(physStart), len);
                RequireNotReleasing(static_cast<std::uint64_t>(physStart), len);
                if (const auto fail = g_failAfterOverlapUnmap.load(std::memory_order_acquire); fail != nullptr && fail()) {
                    throw std::system_error(ENOMEM, std::generic_category(), "injected placement failure before overlap commit");
                }
                AddMapping(placedStart, len, static_cast<std::uint64_t>(physStart), LinuxProtFromSce(prot), true, &nativeMutatedBytes, &writeWatchReplace);
                if (writeWatchReplace) writeWatchReplace->Release();
#if defined(__linux__)
                stagedFlexible.Commit();
#endif
            } catch (...) {
                if (nativeMutatedBytes > 0) {
                    gaps.Commit();
                    ResetOrUnmapNativeOrAbort("DoMapDirect overlap rollback reset", placed, len, inArena);
                    watchDiscardRecovery.Commit(placed, len, PROT_NONE, writeWatchReplace ? &*writeWatchReplace : nullptr);
                    if (writeWatchReplace) writeWatchReplace->Release();
                    EraseDirectNoexcept(placedStart, placedEnd, directEraseScratch);
#if defined(__linux__)
                    stagedFlexible.Commit();
#endif
                    arenaRelease.Commit();
                    lock.unlock();
                    prepared.CommitUnmapOnly(t_overlapUnmapObserver);
                    EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
                    rangeNames.Commit();
                    EraseProtectionsNoexcept(placedStart, placedEnd, protectionSplit);
                    try { prepared.NotifyUnmap(); } catch (...) {}
                } else {
                    if (writeWatchReplace) writeWatchReplace->Release();
                }
                throw;
            }
        }
        gaps.Commit();
        prepared.Commit(t_overlapUnmapObserver);
        EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
        rangeNames.Commit();
        RecordProtectionNoexcept(placedStart, placedEnd, prot, protectionSplit, protectionNew);
        RecordMapReceipt(mutation, placed, len, effectiveFixed, receipt);
        *addr = placed;
        prepared.NotifyUnmap();
        Trace("map direct %p+0x%zx phys=0x%llx prot=0x%x flags=0x%x align=0x%zx", placed, len, static_cast<unsigned long long>(physStart), prot, flags, alignment);
        return 0;
    }
#elif defined(_WIN32)
    const bool atomicOverlap = placed != nullptr && (flags & GuestMapFixedFlag) != 0 && (flags & GuestMapNoOverwrite) == 0 && mutation.Overlaps(placed, len) && KernelArena::Get().Contains(placed, len);
    if (atomicOverlap) {
        const auto placedStart = reinterpret_cast<std::uintptr_t>(placed);
        const auto placedEnd = placedStart + len;
        PreparedRangeNameDrop rangeNames(placedStart, len);
        auto prepared = mutation.PrepareReplace(placed, len, (prot & 3) != 0, (prot & 2) != 0, (prot & GuestProtGpuReadWrite) != 0, (prot & GuestProtGpuWrite) != 0);
        ScopedWindowsReplacementGaps gaps(mutation, placed, len, PROT_NONE);
        ScopedPreparedArenaRelease arenaRelease(placed, len);
        auto reservationSplit = MakeReservationSplitNode();
        auto protectionSplit = MakeProtectionSplitNode();
        auto protectionNew = MakeProtectionSplitNode();
        auto pastEndSplit = MakePastEndSplitNode();
        std::size_t nativeMutatedBytes = 0;
        {
            std::unique_lock lock(g_directLock);
            DirectIndexEraseScratch directEraseScratch(std::vector<std::pair<std::uintptr_t, std::uintptr_t>>{{placedStart, placedEnd}});
            try {
                ValidatePhysicalRange(static_cast<std::uint64_t>(physStart), len);
                RequireNotReleasing(static_cast<std::uint64_t>(physStart), len);
                if (const auto fail = g_failAfterOverlapUnmap.load(std::memory_order_acquire); fail != nullptr && fail()) {
                    throw std::system_error(ENOMEM, std::generic_category(), "injected placement failure before overlap commit");
                }
                AddMapping(placedStart, len, static_cast<std::uint64_t>(physStart), LinuxProtFromSce(prot), true, &nativeMutatedBytes);
            } catch (...) {
                if (nativeMutatedBytes > 0) {
                    gaps.Commit();
                    ResetOrUnmapNativeOrAbort("DoMapDirect Windows overlap rollback reset", placed, len, true);
                    EraseDirectNoexcept(placedStart, placedEnd, directEraseScratch);
                    ErasePastEndNoexcept(placedStart, placedEnd, pastEndSplit);
                    arenaRelease.Commit();
                    lock.unlock();
                    prepared.CommitUnmapOnly(t_overlapUnmapObserver);
                    EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
                    rangeNames.Commit();
                    EraseProtectionsNoexcept(placedStart, placedEnd, protectionSplit);
                    try { prepared.NotifyUnmap(); } catch (...) {}
                }
                throw;
            }
        }
        gaps.Commit();
        ErasePastEndNoexcept(placedStart, placedEnd, pastEndSplit);
        prepared.Commit(t_overlapUnmapObserver);
        EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
        rangeNames.Commit();
        RecordProtectionNoexcept(placedStart, placedEnd, prot, protectionSplit, protectionNew);
        RecordMapReceipt(mutation, placed, len, effectiveFixed, receipt);
        *addr = placed;
        prepared.NotifyUnmap();
        Trace("map direct %p+0x%zx phys=0x%llx prot=0x%x flags=0x%x align=0x%zx", placed, len, static_cast<unsigned long long>(physStart), prot, flags, alignment);
        return 0;
    }
#endif
    ReplaceFixedOverlap(mutation, placed, len, flags);
    auto reservationSplit = MakeReservationSplitNode();
    auto protectionSplit = MakeProtectionSplitNode();
    auto protectionNew = MakeProtectionSplitNode();
    std::lock_guard lock(g_directLock);
    void* mapped = MapPlaced(placed, len, PROT_NONE, flags, alignment);
    const auto mappedStart = reinterpret_cast<std::uintptr_t>(mapped);
    const auto mappedEnd = mappedStart + len;
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
    const bool inArena = GuestArena::GuestArenaContains_nid_postfix(mapped, len);
#else
    const bool inArena = KernelArena::Get().Contains(mapped, len);
#endif
    std::optional<GuestAllocations::Mutation::PreparedReplace> prepared;
    std::optional<DirectIndexEraseScratch> directEraseScratch;
    std::size_t nativeMutatedBytes = 0;
#if defined(__linux__) || defined(__APPLE__)
    std::optional<ScopedPreparedWriteWatchDiscard> watchDiscardRecovery;
    std::optional<ScopedWriteWatchReplace> writeWatchReplace;
#endif
    try {
        directEraseScratch.emplace(std::vector<std::pair<std::uintptr_t, std::uintptr_t>>{{mappedStart, mappedEnd}});
#if defined(__linux__) || defined(__APPLE__)
        watchDiscardRecovery.emplace(mapped, len);
#endif
        prepared.emplace(mutation.PrepareReplace(mapped, len, (prot & 3) != 0, (prot & 2) != 0, (prot & GuestProtGpuReadWrite) != 0, (prot & GuestProtGpuWrite) != 0));
#if defined(__linux__) || defined(__APPLE__)
        AddMapping(mappedStart, len, static_cast<std::uint64_t>(physStart), LinuxProtFromSce(prot), true, &nativeMutatedBytes, &writeWatchReplace);
        if (writeWatchReplace) writeWatchReplace->Release();
#else
        AddMapping(mappedStart, len, static_cast<std::uint64_t>(physStart), LinuxProtFromSce(prot), true, &nativeMutatedBytes);
#endif
    } catch (...) {
#if defined(__linux__) || defined(__APPLE__)
        ReleaseFailedPlacementFresh(mapped, len, inArena, reservationSplit, protectionSplit, writeWatchReplace ? &*writeWatchReplace : nullptr, watchDiscardRecovery ? &*watchDiscardRecovery : nullptr);
#else
        ReleaseFailedPlacementFresh(mapped, len, inArena, reservationSplit, protectionSplit);
#endif
        if (nativeMutatedBytes > 0 && directEraseScratch) EraseDirectNoexcept(mappedStart, mappedEnd, *directEraseScratch);
        throw;
    }
    prepared->Commit(t_overlapUnmapObserver);
    EraseReservationsNoexcept(mappedStart, mappedEnd, reservationSplit);
    RecordProtectionNoexcept(mappedStart, mappedEnd, prot, protectionSplit, protectionNew);
    RecordMapReceipt(mutation, mapped, len, effectiveFixed, receipt);
    *addr = mapped;
    Trace("map direct %p+0x%zx phys=0x%llx prot=0x%x flags=0x%x align=0x%zx", mapped, len, static_cast<unsigned long long>(physStart), prot, flags, alignment);
    return 0;
}

int DoMapDirect(void** addr, size_t len, int prot, int flags, int64_t physStart, size_t alignment, int memoryType, bool limited, MapReceipt* receipt) {
    ValidateOutput(addr);
    ValidateAlignment(alignment);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    if (physStart < 0 || (static_cast<std::uint64_t>(physStart) & (PS5_PAGE_SIZE - 1)) != 0 || static_cast<std::uint64_t>(physStart) >= DIRECT_MEMORY_SIZE || len > DIRECT_MEMORY_SIZE - static_cast<std::uint64_t>(physStart)) {
        return SCE_KERNEL_ERROR_EINVAL;
    }
    if ((prot & ~0x3F7) == 0 && (prot & GuestProtCpuExecute) != 0) return SCE_KERNEL_ERROR_EINVAL;
    RequireFixedTarget(*addr, len, flags, alignment, prot);
    const DirectMapHold hold(static_cast<std::uint64_t>(physStart), static_cast<std::uint64_t>(physStart) + len);
    if (!hold) return SCE_KERNEL_ERROR_ENOMEM;
    if (limited && !DirectMemoryProtectionAllowed(physStart, len, prot)) return SCE_KERNEL_ERROR_EACCES;
    auto spares = memoryType == KeepMemoryType ? DirectMemoryBlocks{} : DirectMemoryRetypeSpares();
    std::optional<GuestAllocations::Mutation> begun;
    const int result = MapHeldDirect(begun, addr, len, prot, flags, physStart, alignment, receipt);
    if (result != 0 || memoryType == KeepMemoryType) return result;
    PauseBeforeRetype();
    DirectMemoryRetypeWithSpares(physStart, len, memoryType, spares);
    return 0;
}

static int MapAnonymous(void** addr, size_t len, int prot, int flags, size_t alignment, bool exclusive, bool zero, MapReceipt* receipt = nullptr) {
    Placement placement{};
    std::optional<GuestAllocations::Mutation> begun;
    if (const int error = BeginMap(begun, placement, *addr, len, flags, alignment, -1, exclusive, receipt); error != 0) return error;
    auto& mutation = *begun;
    void* placed = placement.address;
    flags = placement.flags;
    const bool effectiveFixed = placement.Fixed();
    if (RemapFixedIntoRegistered(mutation, placed, len, prot, flags, -1, zero)) {
        RecordMapReceipt(mutation, placed, len, effectiveFixed, receipt);
        *addr = placed;
        return 0;
    }
    if (FixedInSystemReserved(placed, len, flags)) return SCE_KERNEL_ERROR_ENOMEM;
    ValidateFixedPlacement(mutation, placed, len, prot, flags, alignment);
#if defined(__linux__) || defined(__APPLE__)
    const bool atomicOverlap = placed != nullptr && (flags & GuestMapFixedFlag) != 0 && (flags & GuestMapNoOverwrite) == 0 && mutation.Overlaps(placed, len);
    if (atomicOverlap) {
        const bool gpu = RegistersGpu(prot, zero);
        const auto placedStart = reinterpret_cast<std::uintptr_t>(placed);
        const auto placedEnd = placedStart + len;
        PreparedRangeNameDrop rangeNames(placedStart, len);
        auto prepared = mutation.PrepareReplace(placed, len, (prot & 3) != 0, (prot & 2) != 0, gpu, gpu && (prot & GuestProtGpuWrite) != 0);
        ScopedFixedReplacementGaps gaps(mutation, placed, len);
        const bool inArena = GuestArena::GuestArenaContains_nid_postfix(placed, len);
        ScopedPreparedArenaRelease arenaRelease(inArena ? placed : nullptr, inArena ? len : 0);
        ScopedPreparedWriteWatchDiscard watchDiscard(placed, len);
        ScopedPreparedWriteWatchDiscard watchDiscardRecovery(placed, len);
        auto reservationSplit = MakeReservationSplitNode();
        auto protectionSplit = MakeProtectionSplitNode();
        auto protectionNew = MakeProtectionSplitNode();
        const int nativeProtection = LinuxProtFromSce(prot);
        {
            std::unique_lock directLock(g_directLock);
            StagedDirectIndex stagedErase(placedStart, placedEnd, std::vector<std::pair<std::uintptr_t, DirectMapping>>{});
#if defined(__linux__)
            StagedFlexibleFilesErase stagedFlexible(placedStart, placedEnd);
#endif
            if (const auto fail = g_failAfterOverlapUnmap.load(std::memory_order_acquire); fail != nullptr && fail()) {
                throw std::system_error(ENOMEM, std::generic_category(), "injected placement failure before overlap commit");
            }
            ScopedWriteWatchReplace writeWatchReplace;
            if (::mmap(placed, len, nativeProtection, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) {
                throw std::system_error(errno, std::generic_category(), "Fixed mmap failed");
            }
            gaps.Commit();
            stagedErase.Commit();
#if defined(__linux__)
            stagedFlexible.Commit();
#endif
            directLock.unlock();
            try {
                watchDiscard.Commit(placed, len, nativeProtection, &writeWatchReplace);
                GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(placed, len);
                writeWatchReplace.Release();
            } catch (...) {
                FinishFailedOverlapReplacementStaged(prepared, placed, len, inArena, arenaRelease, reservationSplit, protectionSplit, &writeWatchReplace, &watchDiscardRecovery);
                rangeNames.Commit();
                throw;
            }
        }
        try {
#if defined(__linux__)
            if (t_mapFlexible && RegistersGpu(prot, zero)) BackFlexibleMapping(placed, len, prot);
#endif
        } catch (...) {
            FinishFailedOverlapReplacementStaged(prepared, placed, len, inArena, arenaRelease, reservationSplit, protectionSplit, nullptr, &watchDiscardRecovery);
            rangeNames.Commit();
            throw;
        }
        prepared.Commit(t_overlapUnmapObserver);
        EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
        rangeNames.Commit();
        RecordProtectionNoexcept(placedStart, placedEnd, prot, protectionSplit, protectionNew);
        RecordMapReceipt(mutation, placed, len, effectiveFixed, receipt);
        *addr = placed;
        prepared.NotifyUnmap();
        Trace("map anon %p+0x%zx prot=0x%x flags=0x%x", placed, len, prot, flags);
        return 0;
    }
#elif defined(_WIN32)
    const bool atomicOverlap = placed != nullptr && (flags & GuestMapFixedFlag) != 0 && (flags & GuestMapNoOverwrite) == 0 && mutation.Overlaps(placed, len) && KernelArena::Get().Contains(placed, len);
    if (atomicOverlap) {
        const bool gpu = RegistersGpu(prot, zero);
        const auto placedStart = reinterpret_cast<std::uintptr_t>(placed);
        const auto placedEnd = placedStart + len;
        PreparedRangeNameDrop rangeNames(placedStart, len);
        auto prepared = mutation.PrepareReplace(placed, len, (prot & 3) != 0, (prot & 2) != 0, gpu, gpu && (prot & GuestProtGpuWrite) != 0);
        const int nativeProtection = LinuxProtFromSce(prot);
        ScopedWindowsReplacementGaps gaps(mutation, placed, len, zero ? PROT_NONE : nativeProtection);
        ScopedPreparedArenaRelease arenaRelease(placed, len);
        auto reservationSplit = MakeReservationSplitNode();
        auto protectionSplit = MakeProtectionSplitNode();
        auto protectionNew = MakeProtectionSplitNode();
        auto pastEndSplit = MakePastEndSplitNode();
        if (const auto fail = g_failAfterOverlapUnmap.load(std::memory_order_acquire); fail != nullptr && fail()) {
            throw std::system_error(ENOMEM, std::generic_category(), "injected placement failure before overlap commit");
        }
        std::vector<std::pair<void*, std::size_t>> pieces;
        mutation.ForRegistered(placed, len, [&](const void* piece, std::size_t bytes) {
            pieces.emplace_back(const_cast<void*>(piece), bytes);
        });
        std::unique_lock directLock(g_directLock);
        StagedDirectIndex stagedDirectErase(placedStart, placedEnd, {});
        try {
            if (zero) {
                GuestArena::GuestArenaMapZero_nid_postfix(placed, len);
            } else {
                for (const auto& [piece, bytes] : pieces) {
                    GuestArena::GuestArenaReset_nid_postfix(piece, bytes);
                    if (nativeProtection != PROT_NONE) CommitArenaRange(piece, bytes, WinProtFromPosix(nativeProtection));
                }
            }
        } catch (...) {
            gaps.Commit();
            ResetOrUnmapNativeOrAbort("MapAnonymous Windows overlap rollback reset", placed, len, true);
            stagedDirectErase.Commit();
            ErasePastEndNoexcept(placedStart, placedEnd, pastEndSplit);
            arenaRelease.Commit();
            directLock.unlock();
            prepared.CommitUnmapOnly(t_overlapUnmapObserver);
            EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
            rangeNames.Commit();
            EraseProtectionsNoexcept(placedStart, placedEnd, protectionSplit);
            try { prepared.NotifyUnmap(); } catch (...) {}
            throw;
        }
        stagedDirectErase.Commit();
        ErasePastEndNoexcept(placedStart, placedEnd, pastEndSplit);
        directLock.unlock();
        gaps.Commit();
        prepared.Commit(t_overlapUnmapObserver);
        EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
        rangeNames.Commit();
        RecordProtectionNoexcept(placedStart, placedEnd, prot, protectionSplit, protectionNew);
        RecordMapReceipt(mutation, placed, len, effectiveFixed, receipt);
        *addr = placed;
        prepared.NotifyUnmap();
        Trace("map anon %p+0x%zx prot=0x%x flags=0x%x", placed, len, prot, flags);
        return 0;
    }
#endif
    ReplaceFixedOverlap(mutation, placed, len, flags);
    auto reservationSplit = MakeReservationSplitNode();
    auto protectionSplit = MakeProtectionSplitNode();
    auto protectionNew = MakeProtectionSplitNode();
#ifdef _WIN32
    void* mapped = MapAligned(placed, len, zero ? PROT_NONE : LinuxProtFromSce(prot), flags, alignment);
#else
    void* mapped = MapAligned(placed, len, LinuxProtFromSce(prot), flags, alignment);
#endif
    const auto mappedStart = reinterpret_cast<std::uintptr_t>(mapped);
    const auto mappedEnd = mappedStart + len;
    const bool gpu = RegistersGpu(prot, zero);
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
    const bool inArena = GuestArena::GuestArenaContains_nid_postfix(mapped, len);
#else
    const bool inArena = KernelArena::Get().Contains(mapped, len);
#endif
    std::optional<GuestAllocations::Mutation::PreparedReplace> prepared;
#if defined(__linux__) || defined(__APPLE__)
    std::optional<ScopedPreparedWriteWatchDiscard> watchDiscardRecovery;
#endif
    try {
#if defined(__linux__) || defined(__APPLE__)
        watchDiscardRecovery.emplace(mapped, len);
#endif
        prepared.emplace(mutation.PrepareReplace(mapped, len, (prot & 3) != 0, (prot & 2) != 0, gpu, gpu && (prot & GuestProtGpuWrite) != 0));
#ifdef _WIN32
        if (zero) GuestArena::GuestArenaMapZero_nid_postfix(mapped, len);
#endif
#if defined(__linux__)
        if (t_mapFlexible && RegistersGpu(prot, zero)) BackFlexibleMapping(mapped, len, prot);
#endif
    } catch (...) {
#if defined(__linux__) || defined(__APPLE__)
        ReleaseFailedPlacementFresh(mapped, len, inArena, reservationSplit, protectionSplit, nullptr, watchDiscardRecovery ? &*watchDiscardRecovery : nullptr);
#else
        ReleaseFailedPlacementFresh(mapped, len, inArena, reservationSplit, protectionSplit);
#endif
        throw;
    }
    prepared->Commit(t_overlapUnmapObserver);
    EraseReservationsNoexcept(mappedStart, mappedEnd, reservationSplit);
    RecordProtectionNoexcept(mappedStart, mappedEnd, prot, protectionSplit, protectionNew);
    RecordMapReceipt(mutation, mapped, len, effectiveFixed, receipt);
    *addr = mapped;
    Trace("map anon %p+0x%zx prot=0x%x flags=0x%x", mapped, len, prot, flags);
    return 0;
}

int DoMapFlexibleAnon(void** addr, size_t len, int prot, int flags, MapReceipt* receipt) {
#if defined(__linux__)
    t_mapFlexible = true;
    try {
        const int result = DoMapAnon(addr, len, prot, flags, PS5_PAGE_SIZE, false, false, receipt);
        t_mapFlexible = false;
        return result;
    } catch (...) {
        t_mapFlexible = false;
        throw;
    }
#else
    return DoMapAnon(addr, len, prot, flags, PS5_PAGE_SIZE, false, false, receipt);
#endif
}

int DoMapAnon(void** addr, size_t len, int prot, int flags, size_t alignment, bool exclusive, [[maybe_unused]] bool allowStackReplacement, MapReceipt* receipt) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    RequireFixedTarget(*addr, len, flags, alignment, prot);
#ifdef _WIN32
    if (allowStackReplacement && (flags & GuestMapFixedFlag) != 0 && !KernelArena::Get().Owns(*addr, len)) {
        if ((prot & ~7) != 0 || (flags & ~(GuestMapFixedFlag | GuestMapNoOverwrite)) != 0)
            return SCE_KERNEL_ERROR_EINVAL;
        ValidateRange(*addr, len, ValidateAlignment(alignment));
        const auto start = reinterpret_cast<std::uintptr_t>(*addr);
        int result = SCE_KERNEL_ERROR_EINVAL;
        ReplaceGuestThreadStack(start, len, (prot & 3) == 3, [&] {
            if (exclusive || (flags & GuestMapNoOverwrite) != 0) {
                result = SCE_KERNEL_ERROR_ENOMEM;
                return false;
            }
            void* allocation = nullptr;
            for (auto cursor = start; cursor < start + len;) {
                MEMORY_BASIC_INFORMATION memory{};
                if (VirtualQuery(reinterpret_cast<void*>(cursor), &memory, sizeof(memory)) != sizeof(memory) ||
                    (memory.State != MEM_COMMIT && memory.State != MEM_RESERVE) || memory.Type != MEM_PRIVATE ||
                    (memory.Protect & PAGE_GUARD) != 0 ||
                    memory.RegionSize == 0 || reinterpret_cast<std::uintptr_t>(memory.BaseAddress) > cursor ||
                    memory.RegionSize > std::numeric_limits<std::uintptr_t>::max() - reinterpret_cast<std::uintptr_t>(memory.BaseAddress))
                    return false;
                if (allocation == nullptr) allocation = memory.AllocationBase;
                if (memory.AllocationBase != allocation) return false;
                const auto next = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
                if (next <= cursor) return false;
                cursor = std::min(start + len, next);
            }
            PreparedRangeNameDrop rangeNames(start, len);
            auto sharedSplit = MakeProtectionSplitNode();
            std::lock_guard lock(g_protectionLock);
            auto replacement = g_protections;
            EraseProtections(start, start + len, replacement);
            const auto recorded = replacement.emplace(start, ProtectedRange{start + len, ReportedProtection(prot), ++MemoryState().lastMap}).first;
            result = SCE_KERNEL_ERROR_ENOMEM;
            if (!VirtualFree(*addr, len, MEM_DECOMMIT)) return false;
            if (VirtualAlloc(*addr, len, MEM_COMMIT, WinProtFromPosix(LinuxProtFromSce(prot))) != *addr) {
                const auto error = GetLastError();
                recorded->second.prot = 0;
                g_protections.swap(replacement);
                throw std::system_error(static_cast<int>(error), std::system_category(), "Guest stack replacement commit failed");
            }
            g_protections.swap(replacement);
            EraseSharedMappingsLocked(start, start + len, sharedSplit);
            rangeNames.Commit();
            result = 0;
            return true;
        });
        return result;
    }
#endif
    return MapAnonymous(addr, len, prot, flags, alignment, exclusive, false, receipt);
}

int DoMapZero(void** addr, size_t len, int prot, int flags) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    RequireFixedTarget(*addr, len, flags, PS5_PAGE_SIZE, prot);
#ifdef _WIN32
    if (LinuxProtFromSce(prot) != PROT_READ) throw std::invalid_argument("Zero pages are only readable: " + std::to_string(prot));
#endif
    return MapAnonymous(addr, len, prot, flags, PS5_PAGE_SIZE, false, true);
}

int DoMapFileBacked_nid_no_patch(void** addr, size_t len, int prot, int flags, int descriptor, std::uint64_t offset, size_t alignment) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0 || (offset & (PS5_PAGE_SIZE - 1)) != 0 || len > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()) || offset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - len) return SCE_KERNEL_ERROR_EINVAL;
    RequireFixedTarget(*addr, len, flags & ~3, alignment, prot);
#if defined(__linux__) || defined(__APPLE__)
    const bool shared = (flags & 3) == 1;
    GuestAllocations::Mutation mutation;
    const auto placement = PlaceMap(mutation, *addr, len, flags & (GuestMapFixedFlag | GuestMapNoOverwrite | GuestMapNoCoalesce), alignment, -1, GuestAllocations::GuestAllocationsPinDeadline_nid_postfix());
    if (!placement) return SCE_KERNEL_ERROR_ENOMEM;
    void* placed = placement->address;
    flags = placement->flags;
    if (FixedInSystemReserved(placed, len, flags)) return SCE_KERNEL_ERROR_ENOMEM;
    ValidateFixedPlacement(mutation, placed, len, prot, flags, alignment);
    const bool atomicOverlap = placed != nullptr && (flags & GuestMapFixedFlag) != 0 && (flags & GuestMapNoOverwrite) == 0 && mutation.Overlaps(placed, len);
    const int nativeProtection = LinuxProtFromSce(prot);
    const int nativeFlags = (shared ? MAP_SHARED : MAP_PRIVATE) | MAP_FIXED;
#ifdef __APPLE__
    const int mappedProtection = nativeProtection & ~PROT_EXEC;
#else
    const int mappedProtection = nativeProtection;
#endif
    void* mapped = nullptr;
    if (atomicOverlap) {
        const auto placedStart = reinterpret_cast<std::uintptr_t>(placed);
        const auto placedEnd = placedStart + len;
        PreparedRangeNameDrop rangeNames(placedStart, len);
        const bool inArena = GuestArena::GuestArenaContains_nid_postfix(placed, len);
        auto prepared = mutation.PrepareReplace(placed, len, (prot & 3) != 0, (prot & 2) != 0, false, false);
        ScopedFixedReplacementGaps gaps(mutation, placed, len);
        ScopedPreparedArenaRelease arenaRelease(inArena ? placed : nullptr, inArena ? len : 0);
        ScopedPreparedWriteWatchDiscard watchDiscard(placed, len);
        ScopedPreparedWriteWatchDiscard watchDiscardRecovery(placed, len);
        auto reservationSplit = MakeReservationSplitNode();
        auto protectionSplit = MakeProtectionSplitNode();
        auto protectionNew = MakeProtectionSplitNode();
        {
            std::unique_lock directLock(g_directLock);
            StagedDirectIndex stagedErase(placedStart, placedEnd, std::vector<std::pair<std::uintptr_t, DirectMapping>>{});
#if defined(__linux__)
            StagedFlexibleFilesErase stagedFlexible(placedStart, placedEnd);
#endif
            if (const auto fail = g_failAfterOverlapUnmap.load(std::memory_order_acquire); fail != nullptr && fail()) {
                throw std::system_error(ENOMEM, std::generic_category(), "injected placement failure before overlap commit");
            }
            ScopedWriteWatchReplace writeWatchReplace;
            if (::mmap(placed, len, mappedProtection, nativeFlags, descriptor, static_cast<off_t>(offset)) == MAP_FAILED) {
                throw std::system_error(errno, std::generic_category(), "map guest shared memory");
            }
            gaps.Commit();
            stagedErase.Commit();
#if defined(__linux__)
            stagedFlexible.Commit();
#endif
            directLock.unlock();
            try {
                if (mappedProtection != nativeProtection && ::mprotect(placed, len, nativeProtection) != 0) {
                    const int error = errno;
                    watchDiscard.Commit(placed, len, PROT_NONE, &writeWatchReplace);
                    throw std::system_error(error, std::generic_category(), "make a guest file mapping executable");
                }
                watchDiscard.Commit(placed, len, nativeProtection, &writeWatchReplace);
            } catch (...) {
                FinishFailedOverlapReplacementStaged(prepared, placed, len, inArena, arenaRelease, reservationSplit, protectionSplit, &writeWatchReplace, &watchDiscardRecovery);
                rangeNames.Commit();
                throw;
            }
        }
        prepared.Commit(t_overlapUnmapObserver);
        EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
        rangeNames.Commit();
        RecordProtectionNoexcept(placedStart, placedEnd, prot, protectionSplit, protectionNew, shared);
        *addr = placed;
        prepared.NotifyUnmap();
        Trace("map file %p+0x%zx offset=0x%llx prot=0x%x flags=0x%x", placed, len, static_cast<unsigned long long>(offset), prot, flags);
        return 0;
    }
    ReplaceFixedOverlap(mutation, placed, len, flags);
    auto reservationSplit = MakeReservationSplitNode();
    auto protectionSplit = MakeProtectionSplitNode();
    auto protectionNew = MakeProtectionSplitNode();
    mapped = MapPlaced(placed, len, PROT_NONE, flags, alignment);
    const auto mappedStart = reinterpret_cast<std::uintptr_t>(mapped);
    const auto mappedEnd = mappedStart + len;
    const bool inArena = GuestArena::GuestArenaContains_nid_postfix(mapped, len);
    std::optional<ScopedPreparedWriteWatchDiscard> watchDiscardRecovery;
    std::optional<GuestAllocations::Mutation::PreparedReplace> prepared;
    try {
        watchDiscardRecovery.emplace(mapped, len);
        prepared.emplace(mutation.PrepareReplace(mapped, len, (prot & 3) != 0, (prot & 2) != 0, false, false));
        GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(mapped, len, PROT_NONE);
        if (::mmap(mapped, len, mappedProtection, nativeFlags, descriptor, static_cast<off_t>(offset)) == MAP_FAILED) {
            throw std::system_error(errno, std::generic_category(), "map guest shared memory");
        }
        if (mappedProtection != nativeProtection && ::mprotect(mapped, len, nativeProtection) != 0) {
            throw std::system_error(errno, std::generic_category(), "make a guest file mapping executable");
        }
    } catch (...) {
        ReleaseFailedPlacementFresh(mapped, len, inArena, reservationSplit, protectionSplit, nullptr, watchDiscardRecovery ? &*watchDiscardRecovery : nullptr);
        throw;
    }
    prepared->Commit(t_overlapUnmapObserver);
    EraseReservationsNoexcept(mappedStart, mappedEnd, reservationSplit);
    RecordProtectionNoexcept(mappedStart, mappedEnd, prot, protectionSplit, protectionNew, shared);
    *addr = mapped;
    Trace("map file %p+0x%zx offset=0x%llx prot=0x%x flags=0x%x", mapped, len, static_cast<unsigned long long>(offset), prot, flags);
    return 0;
#elif defined(__EMSCRIPTEN__)
    static_cast<void>(prot);
    static_cast<void>(flags);
    static_cast<void>(descriptor);
    static_cast<void>(offset);
    static_cast<void>(alignment);
    throw std::system_error(ENOTSUP, std::generic_category(), "file-backed guest mmap is not supported in WebAssembly");
#else
    if ((flags & 3) != 1) throw std::system_error(ENOTSUP, std::generic_category(), "map file: a private file mapping is not mapped from the file on Windows");
    const HANDLE file = WindowsDescriptorHandle_nid_no_patch(descriptor);
    LARGE_INTEGER fileBytes{};
    if (!GetFileSizeEx(file, &fileBytes)) throw std::system_error(EBADF, std::generic_category(), "map file: read the file size");
    const auto fileEnd = static_cast<std::uint64_t>(fileBytes.QuadPart);
    const auto filePages = offset < fileEnd ? static_cast<std::size_t>(std::min<std::uint64_t>(len, (fileEnd - offset + PS5_PAGE_SIZE - 1) & ~static_cast<std::uint64_t>(PS5_PAGE_SIZE - 1))) : std::size_t{0};
    const int access = WindowsDescriptorAccess_nid_no_patch(file, descriptor, "mmap");
    if (access == 1) throw std::system_error(ENOTSUP, std::generic_category(), "map file: a shared mapping of a write-only descriptor is not implemented on Windows");
    if (access == 0 && (prot & PROT_WRITE) != 0) throw std::system_error(EACCES, std::generic_category(), "map file: a writable shared mapping of a read-only descriptor");
    const bool execute = (prot & PROT_EXEC) != 0;
    const DWORD viewProtection = execute ? (access == 2 ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ) : (access == 2 ? PAGE_READWRITE : PAGE_READONLY);
    HANDLE section = nullptr;
    if (filePages != 0) {
        const ACCESS_MASK sectionAccess = FILE_READ_DATA | FILE_EXECUTE | (access == 2 ? FILE_WRITE_DATA : 0);
        const bool reopen = execute && (WindowsHandleAccess_nid_no_patch(file, descriptor, "mmap") & sectionAccess) != sectionAccess;
        const HANDLE source = reopen ? ReOpenFile(file, GENERIC_READ | GENERIC_EXECUTE | (access == 2 ? GENERIC_WRITE : 0), FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0) : file;
        if (source == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            throw std::system_error(error == ERROR_ACCESS_DENIED ? EACCES : EIO, std::generic_category(), "map file: reopen the file with execute access");
        }
        section = CreateFileMappingW(source, nullptr, viewProtection, 0, 0, nullptr);
        const DWORD sectionError = GetLastError();
        if (source != file) CloseHandle(source);
        if (section == nullptr) throw std::system_error(sectionError == ERROR_ACCESS_DENIED ? EACCES : EIO, std::generic_category(), "map file: create the file section");
    }
    const auto closeSection = [&] {
        if (section == nullptr) return;
        GuestArena::GuestArenaForgetSection_nid_postfix(section);
        CloseHandle(section);
    };
    GuestAllocations::Mutation mutation;
    void* placed = nullptr;
    void* mapped = nullptr;
    bool inArena = false;
    std::optional<GuestAllocations::Mutation::PreparedReplace> prepared;
    std::map<std::uintptr_t, ReservationRange>::node_type reservationSplit;
    ProtectionNode protectionSplit;
    ProtectionNode protectionNew;
    std::map<std::uintptr_t, std::uintptr_t>::node_type pastEndSplit;
    std::map<std::uintptr_t, std::uintptr_t>::node_type pastEndNew;
    try {
        const auto placement = PlaceMap(mutation, *addr, len, flags & (GuestMapFixedFlag | GuestMapNoOverwrite | GuestMapNoCoalesce), alignment, -1, GuestAllocations::GuestAllocationsPinDeadline_nid_postfix());
        if (!placement) {
            closeSection();
            return SCE_KERNEL_ERROR_ENOMEM;
        }
        placed = placement->address;
        flags = placement->flags;
        if (FixedInSystemReserved(placed, len, flags)) {
            closeSection();
            return SCE_KERNEL_ERROR_ENOMEM;
        }
        ValidateFixedPlacement(mutation, placed, len, prot, flags, alignment);
        ReplaceFixedOverlap(mutation, placed, len, flags);
        reservationSplit = MakeReservationSplitNode();
        protectionSplit = MakeProtectionSplitNode();
        protectionNew = MakeProtectionSplitNode();
        pastEndSplit = MakePastEndSplitNode();
        pastEndNew = MakePastEndSplitNode();
        mapped = MapPlaced(placed, len, PROT_NONE, flags, alignment);
        inArena = KernelArena::Get().Contains(mapped, len);
        prepared.emplace(mutation.PrepareReplace(mapped, len, (prot & 3) != 0, (prot & 2) != 0, false, false));
        if (filePages != 0) GuestArena::GuestArenaMapFile_nid_postfix(mapped, filePages, section, offset, WinProtFromPosix(LinuxProtFromSce(prot)), viewProtection, static_cast<std::size_t>(std::min<std::uint64_t>(filePages, fileEnd - offset)));
        if (filePages != len && inArena) GuestArena::GuestArenaReset_nid_postfix(static_cast<unsigned char*>(mapped) + filePages, len - filePages);
    } catch (...) {
        if (mapped != nullptr) {
            ReleaseFailedPlacementFresh(mapped, len, inArena, reservationSplit, protectionSplit);
        }
        closeSection();
        throw;
    }
    const auto mappedStart = reinterpret_cast<std::uintptr_t>(mapped);
    const auto mappedEnd = mappedStart + len;
    prepared->Commit(t_overlapUnmapObserver);
    if (filePages != len) RecordPastEndNoexcept(mappedStart + filePages, mappedEnd, pastEndSplit, pastEndNew);
    EraseReservationsNoexcept(mappedStart, mappedEnd, reservationSplit);
    RecordProtectionNoexcept(mappedStart, mappedEnd, prot, protectionSplit, protectionNew, true);
    closeSection();
    *addr = mapped;
    Trace("map file %p+0x%zx offset=0x%llx prot=0x%x flags=0x%x", mapped, len, static_cast<unsigned long long>(offset), prot, flags);
    return 0;
#endif
}

#ifdef _WIN32
static bool PopulatePrivateFilePages(void* target, size_t len, int nativeProtection, DWORD winProt, const void* source, size_t copied, size_t filePages, bool resetTarget) {
    if (filePages != 0) {
        const bool inArena = KernelArena::Get().Contains(target, filePages);
        if (resetTarget && inArena) GuestArena::GuestArenaReset_nid_postfix(target, filePages);
        if (copied != 0) {
            if (inArena) CommitArenaRange(target, filePages, PAGE_READWRITE);
            else if (VirtualAlloc(target, filePages, MEM_COMMIT, PAGE_READWRITE) == nullptr) {
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "commit private file mapping");
            }
            if (!GuestArena::GuestArenaStoreGuarded_nid_no_patch(reinterpret_cast<std::uintptr_t>(target), source, copied)) {
                return false;
            }
            if (winProt != PAGE_READWRITE) {
                if (inArena) {
                    GuestArena::GuestArenaSetProtection_nid_postfix(reinterpret_cast<std::uintptr_t>(target), filePages, winProt);
                } else {
                    DWORD previous = 0;
                    if (!VirtualProtect(target, filePages, winProt, &previous)) {
                        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "protect private file mapping");
                    }
                }
            }
        } else if (nativeProtection != PROT_NONE) {
            if (inArena) CommitArenaRange(target, filePages, winProt);
            else if (VirtualAlloc(target, filePages, MEM_COMMIT, winProt) == nullptr) {
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "commit private file mapping");
            }
        }
    }
    if (filePages < len) {
        auto* tail = static_cast<unsigned char*>(target) + filePages;
        if (resetTarget && KernelArena::Get().Contains(tail, len - filePages)) GuestArena::GuestArenaReset_nid_postfix(tail, len - filePages);
    }
    return true;
}

int DoMapPrivateFileCopy(void** addr, size_t len, int prot, int flags, size_t alignment, const void* source, size_t copied, size_t filePages) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0 || filePages > len || (filePages & (PS5_PAGE_SIZE - 1)) != 0 || copied > filePages || (copied != 0 && source == nullptr)) return SCE_KERNEL_ERROR_EINVAL;
    RequireFixedTarget(*addr, len, flags, alignment, prot);
    GuestAllocations::Mutation mutation;
    const auto placement = PlaceMap(mutation, *addr, len, flags, alignment, -1, GuestAllocations::GuestAllocationsPinDeadline_nid_postfix());
    if (!placement) return SCE_KERNEL_ERROR_ENOMEM;
    void* placed = placement->address;
    flags = placement->flags;
    if (FixedInSystemReserved(placed, len, flags)) return SCE_KERNEL_ERROR_ENOMEM;
    ValidateFixedPlacement(mutation, placed, len, prot, flags, alignment);

    const int nativeProtection = LinuxProtFromSce(prot);
    const DWORD winProt = WinProtFromPosix(nativeProtection);
    const bool atomicOverlap = placed != nullptr && (flags & GuestMapFixedFlag) != 0 && (flags & GuestMapNoOverwrite) == 0 && mutation.Overlaps(placed, len) && KernelArena::Get().Contains(placed, len);
    if (atomicOverlap) {
        const auto placedStart = reinterpret_cast<std::uintptr_t>(placed);
        const auto placedEnd = placedStart + len;
        PreparedRangeNameDrop rangeNames(placedStart, len);
        auto prepared = mutation.PrepareReplace(placed, len, (prot & 3) != 0, (prot & 2) != 0, false, false);
        ScopedWindowsReplacementGaps gaps(mutation, placed, len, PROT_NONE);
        ScopedPreparedArenaRelease arenaRelease(placed, len);
        auto reservationSplit = MakeReservationSplitNode();
        auto protectionSplit = MakeProtectionSplitNode();
        auto protectionNew = MakeProtectionSplitNode();
        auto pastEndSplit = MakePastEndSplitNode();
        auto pastEndTailSplit = MakePastEndSplitNode();
        auto pastEndNew = MakePastEndSplitNode();
        if (const auto fail = g_failAfterOverlapUnmap.load(std::memory_order_acquire); fail != nullptr && fail()) {
            throw std::system_error(ENOMEM, std::generic_category(), "injected placement failure before overlap commit");
        }
        std::unique_lock directLock(g_directLock);
        StagedDirectIndex stagedErase(placedStart, placedEnd, std::vector<std::pair<std::uintptr_t, DirectMapping>>{});
        const auto rollbackOverlap = [&]() noexcept {
            gaps.Commit();
            ResetOrUnmapNativeOrAbort("DoMapPrivateFileCopy overlap rollback reset", placed, len, true);
            stagedErase.Commit();
            ErasePastEndNoexcept(placedStart, placedEnd, pastEndSplit);
            arenaRelease.Commit();
            directLock.unlock();
            prepared.CommitUnmapOnly(t_overlapUnmapObserver);
            EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
            rangeNames.Commit();
            EraseProtectionsNoexcept(placedStart, placedEnd, protectionSplit);
            try { prepared.NotifyUnmap(); } catch (...) {}
        };
        bool copiedOk = false;
        try {
            copiedOk = PopulatePrivateFilePages(placed, len, nativeProtection, winProt, source, copied, filePages, true);
        } catch (...) {
            rollbackOverlap();
            throw;
        }
        if (!copiedOk) {
            rollbackOverlap();
            return SCE_KERNEL_ERROR_EFAULT;
        }
        stagedErase.Commit();
        if (filePages != 0) ErasePastEndNoexcept(placedStart, placedStart + filePages, pastEndSplit);
        if (filePages < len) RecordPastEndNoexcept(placedStart + filePages, placedEnd, pastEndTailSplit, pastEndNew);
        directLock.unlock();
        gaps.Commit();
        prepared.Commit(t_overlapUnmapObserver);
        EraseReservationsNoexcept(placedStart, placedEnd, reservationSplit);
        rangeNames.Commit();
        RecordProtectionNoexcept(placedStart, placedEnd, prot, protectionSplit, protectionNew);
        *addr = placed;
        prepared.NotifyUnmap();
        Trace("map private file %p+0x%zx prot=0x%x flags=0x%x", placed, len, prot, flags);
        return 0;
    }

    ReplaceFixedOverlap(mutation, placed, len, flags);
    auto reservationSplit = MakeReservationSplitNode();
    auto protectionSplit = MakeProtectionSplitNode();
    auto protectionNew = MakeProtectionSplitNode();
    auto pastEndSplit = MakePastEndSplitNode();
    auto pastEndNew = MakePastEndSplitNode();
    const bool stagedFixedArena = placed != nullptr && (flags & GuestMapFixedFlag) != 0 && KernelArena::Get().Contains(placed, len);
    std::optional<ScopedPreparedArenaRelease> arenaRelease;
    std::optional<GuestAllocations::Mutation::PreparedReplace> prepared;
    if (stagedFixedArena) {
        arenaRelease.emplace(placed, len);
        prepared.emplace(mutation.PrepareReplace(placed, len, (prot & 3) != 0, (prot & 2) != 0, false, false));
    }
    void* mapped = MapAligned(placed, len, PROT_NONE, flags, alignment);
    const auto mappedStart = reinterpret_cast<std::uintptr_t>(mapped);
    const auto mappedEnd = mappedStart + len;
    const bool inArena = KernelArena::Get().Contains(mapped, len);
    const auto rollbackFresh = [&]() noexcept {
        if (stagedFixedArena) {
            ReleaseFailedPlacementStaged(mapped, len, true, *arenaRelease, reservationSplit, protectionSplit);
        } else {
            ReleaseFailedPlacementFresh(mapped, len, inArena, reservationSplit, protectionSplit);
        }
    };
    bool copiedOk = false;
    try {
        if (!stagedFixedArena) {
            prepared.emplace(mutation.PrepareReplace(mapped, len, (prot & 3) != 0, (prot & 2) != 0, false, false));
        }
        copiedOk = PopulatePrivateFilePages(mapped, len, nativeProtection, winProt, source, copied, filePages, false);
    } catch (...) {
        rollbackFresh();
        throw;
    }
    if (!copiedOk) {
        rollbackFresh();
        return SCE_KERNEL_ERROR_EFAULT;
    }
    prepared->Commit(t_overlapUnmapObserver);
    if (filePages < len) RecordPastEndNoexcept(mappedStart + filePages, mappedEnd, pastEndSplit, pastEndNew);
    EraseReservationsNoexcept(mappedStart, mappedEnd, reservationSplit);
    RecordProtectionNoexcept(mappedStart, mappedEnd, prot, protectionSplit, protectionNew);
    *addr = mapped;
    Trace("map private file %p+0x%zx prot=0x%x flags=0x%x", mapped, len, prot, flags);
    return 0;
}
#endif

int DoMapShared(void** addr, size_t len, int prot, HostSharedMemory object) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    const auto nativeProtection = LinuxProtFromSce(prot);
    GuestAllocations::Mutation mutation;
    auto reservationSplit = MakeReservationSplitNode();
    auto protectionSplit = MakeProtectionSplitNode();
    auto protectionNew = MakeProtectionSplitNode();
    void* mapped = MapPlaced(*addr, len, PROT_NONE, 0, PS5_PAGE_SIZE);
    const auto mappedStart = reinterpret_cast<std::uintptr_t>(mapped);
    const auto mappedEnd = mappedStart + len;
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
    const bool inArena = GuestArena::GuestArenaContains_nid_postfix(mapped, len);
#else
    const bool inArena = KernelArena::Get().Contains(mapped, len);
#endif
    std::optional<GuestAllocations::Mutation::PreparedReplace> prepared;
    try {
        prepared.emplace(mutation.PrepareReplace(mapped, len, (prot & 3) != 0, (prot & 2) != 0, false, false));
#if defined(_WIN32)
        GuestArena::GuestArenaMap_nid_postfix(mapped, len, object, 0, WinProtFromPosix(nativeProtection));
#elif defined(__APPLE__)
        if (::mmap(mapped, len, nativeProtection & ~PROT_EXEC, MAP_SHARED | MAP_FIXED, object, 0) == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "map shared memory");
        if ((nativeProtection & PROT_EXEC) != 0 && ::mprotect(mapped, len, nativeProtection) != 0) throw std::system_error(errno, std::generic_category(), "make shared memory executable");
#elif defined(__EMSCRIPTEN__)
        static_cast<void>(object);
        throw std::system_error(ENOTSUP, std::generic_category(), "shared memory mappings are not supported in WebAssembly");
#else
        if (::mmap(mapped, len, nativeProtection, MAP_SHARED | MAP_FIXED, object, 0) == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "map shared memory");
#endif
    } catch (...) {
        ReleaseFailedPlacementFresh(mapped, len, inArena, reservationSplit, protectionSplit);
        throw;
    }
    prepared->Commit(t_overlapUnmapObserver);
    RecordProtectionNoexcept(mappedStart, mappedEnd, prot, protectionSplit, protectionNew, true);
    *addr = mapped;
    Trace("map shared %p+0x%zx prot=0x%x", mapped, len, prot);
    return 0;
}

#ifdef _WIN32
static int PosixRightsFromWin(DWORD protection) {
    switch (protection & 0xff) {
    case PAGE_NOACCESS: return PROT_NONE;
    case PAGE_READONLY: return PROT_READ;
    case PAGE_READWRITE:
    case PAGE_WRITECOPY: return PROT_READ | PROT_WRITE;
    case PAGE_EXECUTE: return PROT_EXEC;
    case PAGE_EXECUTE_READ: return PROT_READ | PROT_EXEC;
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY: return PROT_READ | PROT_WRITE | PROT_EXEC;
    default: throw std::runtime_error("Unknown Windows page protection of a mapped view");
    }
}

static bool IsGuestModuleImage(const void* base) {
    const auto address = reinterpret_cast<std::uintptr_t>(base);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(address);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(address + static_cast<std::uintptr_t>(dos->e_lfanew));
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
    const auto* sections = IMAGE_FIRST_SECTION(nt);
    const auto sectionCount = nt->FileHeader.NumberOfSections;
    for (unsigned i = 0; i < sectionCount; ++i) {
        if (std::strncmp(reinterpret_cast<const char*>(sections[i].Name), ".elf0", IMAGE_SIZEOF_SHORT_NAME) == 0) return true;
    }
    return false;
}
#else
struct GuestImageOverlap {
    std::uintptr_t base = 0;
    bool guestModule = false;
    bool containsStart = false;
};

struct GuestImageSearch {
    std::uintptr_t start = 0;
    std::uintptr_t end = 0;
    std::uintptr_t requested = 0;
    std::uintptr_t pageSize = 0;
    bool first = true;
    std::vector<GuestImageOverlap> images;
};

static int FindImagesOverlapping(dl_phdr_info* image, std::size_t, void* data) {
    auto& search = *static_cast<GuestImageSearch*>(data);
    const bool main = search.first;
    search.first = false;
    GuestImageOverlap overlap{.base = image->dlpi_addr, .guestModule = image->dlpi_name != nullptr && std::string_view(image->dlpi_name).ends_with(".guest.prx")};
    bool overlaps = false;
    for (int index = 0; index < image->dlpi_phnum; ++index) {
        const auto& header = image->dlpi_phdr[index];
        if (header.p_type != PT_LOAD) continue;
        const auto start = (image->dlpi_addr + header.p_vaddr) & ~(search.pageSize - 1);
        const auto end = (image->dlpi_addr + header.p_vaddr + header.p_memsz + search.pageSize - 1) & ~(search.pageSize - 1);
        if (search.end <= start || search.start >= end) continue;
        overlaps = true;
        if (search.requested >= start && search.requested < end) overlap.containsStart = true;
    }
    if (overlaps && !main) search.images.push_back(overlap);
    return 0;
}
#endif

static bool HoldsFlexiblePage(const GuestAllocations::Mutation& mutation, std::uintptr_t first, std::uintptr_t end) {
    bool found = false;
    mutation.ForRegistered(reinterpret_cast<const void*>(first), end - first, [&](const void* piece, std::size_t pieceBytes) {
        auto cursor = reinterpret_cast<std::uintptr_t>(piece);
        const auto pieceEnd = cursor + pieceBytes;
        while (!found && cursor < pieceEnd) {
            if (const auto reservation = FindReservation(cursor)) {
                cursor = reservation->second.end;
                continue;
            }
            if (const auto commit = FindPoolCommit(cursor)) {
                cursor = commit->second.end;
                continue;
            }
            {
                std::lock_guard lock(g_directLock);
                const auto next = g_directMappings.upper_bound(cursor);
                if (next != g_directMappings.begin() && std::prev(next)->second.end > cursor) {
                    cursor = std::prev(next)->second.end;
                    continue;
                }
            }
            const auto range = mutation.Lookup(cursor);
            found = range->releasable;
            cursor = range->address + range->bytes;
        }
    });
    return found;
}

static bool OnGuestThreadStack(std::uintptr_t address, std::size_t len, int prot, std::uintptr_t* stackStart, std::uintptr_t* stackEnd) {
    return (prot & GuestProtGpuReadWrite) == 0 && GuestThreadStack(address, stackStart, stackEnd) && address >= *stackStart && address + len <= *stackEnd;
}

static bool HostStackPage(std::uintptr_t page) {
    return !GuestThreadStackHostRanges(page, page + PS5_PAGE_SIZE).empty();
}

static void GuestPageBounds(std::uintptr_t address, std::size_t len, std::uintptr_t* first, std::uintptr_t* end) {
    constexpr auto pageMask = static_cast<std::uintptr_t>(PS5_PAGE_SIZE - 1);
    *first = address & ~pageMask;
    *end = (address + len + pageMask) & ~pageMask;
#ifdef __APPLE__
    GuestAllocations::GuestAllocationsGuestPages_nid_postfix(address, len, PS5_PAGE_SIZE, first, end);
#endif
}

struct StackPart {
    std::uintptr_t requested = 0;
    std::uintptr_t inside = 0;
    std::uintptr_t end = 0;
    std::uintptr_t stackEnd = 0;
    bool hostStack = false;
};

static std::optional<StackPart> GuestStackPart(std::uintptr_t address, std::size_t len, int prot, std::uintptr_t stackStart, std::uintptr_t stackEnd) {
    constexpr std::uintptr_t hostPageMask = 0xfff;
    std::uintptr_t first = 0;
    std::uintptr_t end = 0;
    GuestPageBounds(address, len, &first, &end);
    StackPart part{.requested = std::max(first, (stackStart + hostPageMask) & ~hostPageMask), .end = std::min(end, stackEnd & ~hostPageMask), .stackEnd = stackEnd & ~hostPageMask};
    if (part.requested >= part.end) return std::nullopt;
    part.inside = part.requested;
#ifdef _WIN32
    part.hostStack = !KernelArena::Get().Owns(reinterpret_cast<void*>(part.requested), static_cast<std::size_t>(part.end - part.requested));
    const bool reserveBottom = part.hostStack && LinuxProtFromSce(prot) != PROT_NONE && AtStackReserveBottom(part.requested, part.end);
    if (part.hostStack && !reserveBottom) part.inside = AboveStackGuard(part.requested, part.end);
#else
    (void)prot;
#endif
    return part;
}

static void ProtectStackPart(const StackPart& part, int nativeProtection) {
    if (part.inside == part.end) return;
    auto* insidePointer = reinterpret_cast<void*>(part.inside);
    const auto insideBytes = static_cast<std::size_t>(part.end - part.inside);
#ifdef _WIN32
    if (nativeProtection != PROT_NONE && part.hostStack) CommitReservedPages(insidePointer, insideBytes);
    const bool protectedPages = mprotect(insidePointer, insideBytes, nativeProtection) == 0;
#elif defined(__APPLE__)
    const int error = GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(insidePointer, insideBytes, nativeProtection);
    if (error != 0) errno = error;
    const bool protectedPages = error == 0;
#elif defined(__linux__)
    const auto protect = [&] {
        const int error = GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(insidePointer, insideBytes, nativeProtection);
        if (error != 0) errno = error;
        return error == 0;
    };
    bool protectedPages = protect();
    if (!protectedPages && errno == ENOMEM) {
        MapUnmappedPages(insidePointer, static_cast<std::size_t>(part.stackEnd - part.inside));
        protectedPages = protect();
    }
#else
    const bool protectedPages = mprotect(insidePointer, insideBytes, nativeProtection) == 0;
#endif
    if (!protectedPages) throw std::system_error(errno, std::generic_category(), "mprotect failed");
}

static void RecordStackPart(const StackPart& part, int prot) {
    if (part.inside != part.requested) RecordProtection(reinterpret_cast<const void*>(part.requested), static_cast<std::size_t>(part.inside - part.requested), prot);
    if (part.inside == part.end) return;
    const auto insideBytes = static_cast<std::size_t>(part.end - part.inside);
    NoteGuestStackProtection(part.inside, insideBytes, (prot & 3) == 3);
    GuestAllocations::GuestAllocationsInvalidate_nid_postfix(part.inside, insideBytes);
    RecordProtection(reinterpret_cast<const void*>(part.inside), insideBytes, prot);
}

static int ProtectRegisteredRanges(GuestAllocations::Mutation& mutation, const std::vector<std::pair<std::uintptr_t, std::uintptr_t>>& ranges, const GuestAllocations::Spans& unreadableStacks, std::uintptr_t requested, int prot, bool requireMappedStart, PoolCommitment commitment, bool refuseFlexible, const std::function<void()>& updateWhileRegistryHeld) {
    const auto nativeProtection = LinuxProtFromSce(prot);
    const auto deadline = GuestAllocations::GuestAllocationsPinDeadline_nid_postfix();
    GuestAllocations::Spans spans;
    std::size_t registeredSpans = 0;
    GuestAllocations::Spans unchanged;
    do {
        spans.clear();
        unchanged.clear();
        for (std::size_t index = 0; index < ranges.size(); ++index) {
            const auto [address, rangeEnd] = ranges[index];
            std::uintptr_t first = 0;
            std::uintptr_t end = 0;
            GuestPageBounds(address, rangeEnd - address, &first, &end);
            auto bytes = static_cast<std::size_t>(end - first);
            const void* pointer = reinterpret_cast<const void*>(first);
            if (refuseFlexible && HoldsFlexiblePage(mutation, first, rangeEnd)) return SCE_KERNEL_ERROR_ENOTSUP;
#ifdef _WIN32
            for (auto cursor = first; cursor < end;) {
                MEMORY_BASIC_INFORMATION view{};
                if (VirtualQuery(reinterpret_cast<const void*>(cursor), &view, sizeof(view)) != sizeof(view)) {
                    if (GetLastError() == ERROR_INVALID_PARAMETER) break;
                    throw std::runtime_error("Cannot query guest memory protection range");
                }
                if (view.Type == MEM_IMAGE) {
                    if (view.AllocationBase == GetModuleHandleW(nullptr)) mutation.RegisterMainImage();
                    else if (IsGuestModuleImage(view.AllocationBase)) mutation.RegisterImage(view.AllocationBase);
                    else if (cursor == first) throw std::invalid_argument("Memory protection of a foreign image is not supported");
                }
                if (view.Type == MEM_MAPPED && (nativeProtection & ~PosixRightsFromWin(view.AllocationProtect)) != 0)
                    throw std::system_error(EACCES, std::generic_category(), "mprotect above the maximum protection of a mapped view");
                cursor = reinterpret_cast<std::uintptr_t>(view.BaseAddress) + view.RegionSize;
            }
#else
            mutation.RegisterMainImage();
            GuestImageSearch search{.start = first, .end = end, .requested = requested, .pageSize = static_cast<std::uintptr_t>(::sysconf(_SC_PAGESIZE))};
            dl_iterate_phdr(FindImagesOverlapping, &search);
            for (const auto& image : search.images) {
                if (image.guestModule) mutation.RegisterImage(reinterpret_cast<const void*>(image.base));
                else if (image.containsStart) throw std::invalid_argument("Memory protection of a foreign image is not supported");
            }
            mutation.TrimToRegistered(PS5_PAGE_SIZE, pointer, bytes);
#endif
            bool startMapped = false;
            mutation.ForRegistered(pointer, bytes, [&](const void* span, std::size_t spanBytes) {
                startMapped = startMapped || span == pointer;
                const bool kept = commitment == PoolCommitment::None && KeepsHostRights(mutation, span, spanBytes, prot);
                (kept ? unchanged : spans).emplace_back(reinterpret_cast<std::uintptr_t>(span), spanBytes);
            });
            if (requireMappedStart && index == 0 && !startMapped) return SCE_KERNEL_ERROR_EINVAL;
        }
        registeredSpans = spans.size();
        spans.insert(spans.end(), unreadableStacks.begin(), unreadableStacks.end());
    } while (mutation.WaitedForPins(spans, deadline));
    spans.resize(registeredSpans);
    GuestAllocations::Spans runs;
    for (const auto& [spanAddress, spanBytes] : spans) {
        const auto* span = reinterpret_cast<const void*>(spanAddress);
        try {
            mutation.Protect(span, spanBytes, (prot & 3) != 0, (prot & 2) != 0, (prot & GuestProtGpuReadWrite) != 0, (prot & GuestProtGpuWrite) != 0, [&] {
#if defined(__APPLE__) || defined(__linux__)
                const int error = GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(const_cast<void*>(span), spanBytes, nativeProtection);
#else
                const int error = mprotect(const_cast<void*>(span), spanBytes, nativeProtection) != 0 ? errno : 0;
#endif
                if (error != 0) throw std::system_error(error, std::generic_category(), "mprotect failed");
            });
            RecordProtection(span, spanBytes, prot);
        } catch (...) {
            ForgetNativeProtection(span, spanBytes);
            throw;
        }
        for (const auto& [start, length] : MovePoolCommitment(span, spanBytes, commitment)) ForgetMap(reinterpret_cast<const void*>(start), length);
        if (!runs.empty() && runs.back().first + runs.back().second == spanAddress) runs.back().second += spanBytes;
        else runs.emplace_back(spanAddress, spanBytes);
    }
    if (commitment == PoolCommitment::Commit) {
        for (const auto& [start, length] : runs) RecordMap(reinterpret_cast<const void*>(start), length, prot);
    }
    for (const auto& [spanAddress, spanBytes] : unchanged) {
        RecordProtection(reinterpret_cast<const void*>(spanAddress), spanBytes, prot);
        NoteKeptRights(reinterpret_cast<const void*>(spanAddress), spanBytes, prot);
    }
    if (updateWhileRegistryHeld && !ranges.empty()) updateWhileRegistryHeld();
    return 0;
}

static int ProtectAndUpdate(const void* addr, size_t len, int prot, bool requireMappedStart, PoolCommitment commitment, bool refuseFlexible, const std::function<void()>& updateWhileRegistryHeld) {
    Trace("protect %p+0x%zx prot=0x%x", addr, len, prot);
    const auto address = reinterpret_cast<std::uintptr_t>(addr);
    constexpr auto pageMask = static_cast<std::uintptr_t>(PS5_PAGE_SIZE - 1);
    const auto limit = std::numeric_limits<std::uintptr_t>::max();
    if (address == 0 || len == 0 || len > limit - address || address + len > limit - pageMask) throw std::invalid_argument("Invalid guest memory protection range");
    std::uintptr_t first = 0;
    std::uintptr_t end = 0;
    GuestPageBounds(address, len, &first, &end);
    if (refuseFlexible) {
        const GuestAllocations::Mutation mutation;
        if (HoldsFlexiblePage(mutation, first, address + len)) return SCE_KERNEL_ERROR_ENOTSUP;
    }
    RequireProtectTarget(addr, len, prot);
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> parts;
    auto cursor = address;
    for (const auto& [low, high] : GuestThreadStackHostRanges(first, end)) {
        if (requireMappedStart && low <= address && address < high) return SCE_KERNEL_ERROR_EINVAL;
        if (cursor < std::min(low, address + len)) parts.emplace_back(cursor, std::min(low, address + len));
        cursor = std::max(cursor, high);
    }
    if (cursor < address + len) parts.emplace_back(cursor, address + len);
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> registered;
    std::vector<StackPart> stacks;
    bool onStack = false;
    for (auto [low, high] : parts) {
        std::uintptr_t stackStart = 0;
        std::uintptr_t stackEnd = 0;
        if (OnGuestThreadStack(low, high - low, prot, &stackStart, &stackEnd)) {
            onStack = true;
            if (const auto part = GuestStackPart(low, high - low, prot, stackStart, stackEnd)) stacks.push_back(*part);
            continue;
        }
        if (HostStackPage(low & ~pageMask)) {
            if (requireMappedStart && low == address) return SCE_KERNEL_ERROR_EINVAL;
            low = (low + pageMask) & ~pageMask;
        }
        if (HostStackPage((high - 1) & ~pageMask)) high = (high - 1) & ~pageMask;
        if (low < high) registered.emplace_back(low, high);
    }
    if (registered.empty() && !onStack) return requireMappedStart ? SCE_KERNEL_ERROR_EINVAL : 0;
    const auto nativeProtection = LinuxProtFromSce(prot);
    GuestAllocations::Spans unreadableStacks;
    if ((nativeProtection & PROT_READ) == 0) {
        for (const auto& part : stacks) {
            if (part.inside != part.end) unreadableStacks.emplace_back(part.inside, static_cast<std::size_t>(part.end - part.inside));
        }
    }
    std::optional<GuestAllocations::Mutation> mutation;
    if (!registered.empty() || !unreadableStacks.empty()) {
        mutation.emplace();
        const bool startRegistered = !registered.empty() && registered.front().first == address;
        if (const int result = ProtectRegisteredRanges(*mutation, registered, unreadableStacks, address, prot, requireMappedStart && startRegistered, commitment, refuseFlexible, updateWhileRegistryHeld); result != 0) return result;
    }
    if (unreadableStacks.empty()) mutation.reset();
    std::size_t changed = 0;
    std::exception_ptr failure;
    try {
        for (; changed < stacks.size(); ++changed) ProtectStackPart(stacks[changed], nativeProtection);
    } catch (...) {
        failure = std::current_exception();
    }
    mutation.reset();
    for (std::size_t index = 0; index < changed; ++index) RecordStackPart(stacks[index], prot);
    if (failure) std::rethrow_exception(failure);
    return 0;
}

int DoMprotect(const void* addr, size_t len, int prot, bool requireMappedStart, PoolCommitment commitment) {
    return ProtectAndUpdate(addr, len, prot, requireMappedStart, commitment, false, {});
}

static void RetypeMappedRange(const void* addr, size_t len, int type) {
    PauseBeforeRetype();
    const auto address = reinterpret_cast<std::uintptr_t>(addr);
    constexpr auto pageMask = static_cast<std::uintptr_t>(PS5_PAGE_SIZE - 1);
    const auto first = address & ~pageMask;
    const auto end = (address + len + pageMask) & ~pageMask;
    const auto pool = DirectMemoryPoolLock();
    std::lock_guard lock(g_directLock);
    std::vector<std::pair<std::uint64_t, std::size_t>> physical;
    auto it = g_directMappings.lower_bound(first);
    if (it != g_directMappings.begin() && std::prev(it)->second.end > first) --it;
    for (; it != g_directMappings.end() && it->first < end; ++it) {
        const auto low = std::max(it->first, first);
        const auto high = std::min(it->second.end, end);
        physical.emplace_back(it->second.phys + low - it->first, high - low);
    }
    for (const auto& [phys, bytes] : physical) DirectMemoryRetypeLocked(pool, static_cast<int64_t>(phys), bytes, type);
}

int DoMtypeprotect(const void* addr, size_t len, int type, int prot, bool requireMappedStart, PoolCommitment commitment, bool refuseFlexible) {
    bool retyped = false;
    const int result = ProtectAndUpdate(addr, len, prot, requireMappedStart, commitment, refuseFlexible, [&] {
        RetypeMappedRange(addr, len, type);
        retyped = true;
    });
    if (result == 0 && !retyped) RetypeMappedRange(addr, len, type);
    return result;
}

int DoMunmap(void* addr, size_t len) {
    Trace("unmap %p+0x%zx", addr, len);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0 || !addr) return SCE_KERNEL_ERROR_EINVAL;
    GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
    GuestAllocations::Mutation mutation;
    const auto deadline = GuestAllocations::GuestAllocationsPinDeadline_nid_postfix();
    do {
        if (!mutation.Overlaps(addr, len)) return 0;
    } while (mutation.WaitedForPins(TargetSpans(addr, len), deadline));
    UnmapRegistered(mutation, addr, len);
    return 0;
}

bool DoMunmapIfSerial(void* addr, size_t len, std::uint64_t mappingSerial, std::vector<std::pair<std::uintptr_t, std::size_t>>* unmappedPieces) {
    if (mappingSerial == 0 || len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0 || !addr) return false;
    GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(addr, len);
    GuestAllocations::Mutation mutation;
    auto prepared = mutation.PrepareUnmapIfSerial(addr, len, mappingSerial);
    const std::size_t count = prepared.Count();
    if (count == 0) return false;
    if (unmappedPieces != nullptr) unmappedPieces->reserve(unmappedPieces->size() + count);
    if (t_overlapUnmapPrepare != nullptr) t_overlapUnmapPrepare(count);
    std::vector<std::map<std::uintptr_t, ReservationRange>::node_type> reservationSplits;
    std::vector<ProtectionNode> protectionSplits;
    std::vector<ScopedPreparedArenaRelease> arenaReleases;
    std::vector<bool> inArenaFlags;
    std::vector<void*> pieceAllocations;
    std::vector<bool> pieceLastFlags;
    std::vector<bool> committed(count, false);
#if defined(__linux__)
    std::vector<std::map<std::uintptr_t, FlexibleFile>::node_type> flexibleSplits;
#elif defined(_WIN32)
    std::vector<std::map<std::uintptr_t, std::uintptr_t>::node_type> pastEndSplits;
#endif
    reservationSplits.reserve(count);
    protectionSplits.reserve(count);
    arenaReleases.reserve(count);
    inArenaFlags.reserve(count);
    pieceAllocations.reserve(count);
    pieceLastFlags.reserve(count);
#if defined(__linux__)
    flexibleSplits.reserve(count);
#elif defined(_WIN32)
    pastEndSplits.reserve(count);
#endif
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> pieceIntervals;
    pieceIntervals.reserve(count);
#if defined(__linux__) || defined(__APPLE__)
    std::vector<std::uintptr_t> watchStarts;
    std::vector<std::uintptr_t> watchEnds;
    watchStarts.reserve(count);
    watchEnds.reserve(count);
#endif
    for (std::size_t i = 0; i < count; ++i) {
        void* pieceAddress = nullptr;
        std::size_t pieceBytes = 0;
        void* pieceAllocation = nullptr;
        bool pieceLast = false;
        prepared.Piece(i, &pieceAddress, &pieceBytes, &pieceAllocation, &pieceLast);
        const auto pieceStart = reinterpret_cast<std::uintptr_t>(pieceAddress);
        pieceIntervals.emplace_back(pieceStart, pieceStart + pieceBytes);
#if defined(__linux__) || defined(__APPLE__)
        watchStarts.push_back(pieceStart);
        watchEnds.push_back(pieceStart + pieceBytes);
#endif
#if defined(__linux__) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
        const bool inArena = GuestArena::GuestArenaContains_nid_postfix(pieceAddress, pieceBytes);
#else
        const bool inArena = KernelArena::Get().Contains(pieceAddress, pieceBytes);
#endif
        inArenaFlags.push_back(inArena);
        pieceAllocations.push_back(pieceAllocation);
        pieceLastFlags.push_back(pieceLast);
        arenaReleases.emplace_back(inArena ? pieceAddress : nullptr, inArena ? pieceBytes : 0);
        reservationSplits.push_back(MakeReservationSplitNode());
        protectionSplits.push_back(MakeProtectionSplitNode());
#if defined(__linux__)
        flexibleSplits.push_back(MakeFlexibleFileSplitNode());
#elif defined(_WIN32)
        pastEndSplits.push_back(MakePastEndSplitNode());
#endif
    }
#if defined(__linux__) || defined(__APPLE__)
    ScopedPreparedWriteWatchDiscardBatch watchDiscardBatch(watchStarts.data(), watchEnds.data(), count, true);
#endif
    std::optional<DirectIndexEraseScratch> directScratch;
    {
        std::lock_guard lock(g_directLock);
        directScratch.emplace(pieceIntervals);
    }
    bool anyUnmapped = false;
    for (std::size_t i = 0; i < count; ++i) {
        void* pieceAddress = nullptr;
        std::size_t pieceBytes = 0;
        void* pieceAllocation = nullptr;
        bool pieceLast = false;
        prepared.Piece(i, &pieceAddress, &pieceBytes, &pieceAllocation, &pieceLast);
        const auto pieceStart = reinterpret_cast<std::uintptr_t>(pieceAddress);
        const auto pieceEnd = pieceStart + pieceBytes;
        try {
            if (const auto fail = g_failBeforeSerialUnmap.load(std::memory_order_acquire); fail != nullptr && fail()) {
                throw std::system_error(ENOMEM, std::generic_category(), "injected native serial unmap failure");
            }
#if defined(__linux__) || defined(__APPLE__)
            ScopedWriteWatchReplace writeWatchReplace;
            ResetOrUnmapNative(pieceAddress, pieceBytes, inArenaFlags[i], pieceAllocation, false);
            watchDiscardBatch.Commit(pieceAddress, pieceBytes, PROT_NONE, &writeWatchReplace);
            writeWatchReplace.Release();
#else
            ResetOrUnmapNative(pieceAddress, pieceBytes, inArenaFlags[i], pieceAllocation, false);
#endif
        } catch (const std::exception& error) {
            AbortCleanupFailure("DoMunmapIfSerial native reset/unmap", pieceAddress, pieceBytes, error.what());
        } catch (...) {
            AbortCleanupFailure("DoMunmapIfSerial native reset/unmap", pieceAddress, pieceBytes);
        }
        {
            std::lock_guard lock(g_directLock);
            EraseDirectNoexcept(pieceStart, pieceEnd, *directScratch);
#if defined(__linux__)
            ForgetFlexibleFilesNoexcept(pieceStart, pieceEnd, flexibleSplits[i]);
#elif defined(_WIN32)
            ErasePastEndNoexcept(pieceStart, pieceEnd, pastEndSplits[i]);
#endif
            arenaReleases[i].Commit();
        }
        prepared.CommitPiece(i);
        committed[i] = true;
        EraseReservationsNoexcept(pieceStart, pieceEnd, reservationSplits[i]);
        EraseProtectionsNoexcept(pieceStart, pieceEnd, protectionSplits[i]);
        if (unmappedPieces != nullptr) unmappedPieces->emplace_back(pieceStart, pieceBytes);
        if (t_overlapUnmapObserver != nullptr) t_overlapUnmapObserver(pieceStart, pieceBytes);
        anyUnmapped = true;
#if defined(__EMSCRIPTEN__)
        try {
            GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(pieceAddress, pieceBytes, PROT_NONE);
        } catch (const std::exception& error) {
            AbortCleanupFailure("DoMunmapIfSerial write-watch discard", pieceAddress, pieceBytes, error.what());
        } catch (...) {
            AbortCleanupFailure("DoMunmapIfSerial write-watch discard", pieceAddress, pieceBytes);
        }
#endif
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (!committed[i] || inArenaFlags[i] || !pieceLastFlags[i] || pieceAllocations[i] == nullptr) continue;
        bool allSiblingsCommitted = true;
        for (std::size_t j = 0; j < count; ++j) {
            if (pieceAllocations[j] == pieceAllocations[i] && !committed[j]) {
                allSiblingsCommitted = false;
                break;
            }
        }
        if (!allSiblingsCommitted) continue;
        try {
            ReleaseOutsideArenaAllocation(pieceAllocations[i]);
        } catch (const std::exception& error) {
            AbortCleanupFailure("DoMunmapIfSerial outside-arena release", pieceAllocations[i], 0, error.what());
        } catch (...) {
            AbortCleanupFailure("DoMunmapIfSerial outside-arena release", pieceAllocations[i], 0);
        }
    }
    prepared.NotifyUnmap();
    return anyUnmapped;
}

static bool ArenaUsedOutsideRegistered(const GuestAllocations::Mutation& mutation, const void* addr, size_t len) {
    if (!GuestArena::GuestArenaAvailable_nid_postfix()) return false;
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    auto cursor = start;
    bool used = false;
    const auto checkGapBefore = [&](std::uintptr_t end) {
        std::uintptr_t usedStart = 0, usedEnd = 0;
        if (cursor < end && GuestArena::GuestArenaNextUsed_nid_no_patch(cursor, &usedStart, &usedEnd) && usedStart < end) used = true;
    };
    mutation.ForRegistered(addr, len, [&](const void* piece, std::size_t bytes) {
        const auto base = reinterpret_cast<std::uintptr_t>(piece);
        checkGapBefore(base);
        cursor = base + bytes;
    });
    checkGapBefore(start + len);
    return used;
}

static bool HasRecordedProtection(const void* addr, size_t len) {
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
    std::lock_guard lock(g_protectionLock);
    auto it = g_protections.lower_bound(start);
    if (it != g_protections.begin() && std::prev(it)->second.end > start) --it;
    return it != g_protections.end() && it->first < end;
}

static bool IsUnbackedReservationRange([[maybe_unused]] const GuestAllocations::Mutation& mutation,
                                       const void* addr, size_t len, [[maybe_unused]] std::uint64_t reservedSerial) {
#ifdef _WIN32
    const auto start = reinterpret_cast<std::uintptr_t>(addr);
    const auto end = start + len;
    for (auto cursor = start; cursor < end;) {
        MEMORY_BASIC_INFORMATION memory{};
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &memory, sizeof(memory)) != sizeof(memory) ||
            memory.State != MEM_RESERVE)
            return false;
        const auto regionEnd = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (regionEnd <= cursor) return false;
        cursor = regionEnd;
    }
    return true;
#else
    if (HasRecordedProtection(addr, len)) return false;
    const auto serial = ReservationMappingSerial(mutation, addr, len);
    return serial != 0 && serial <= reservedSerial;
#endif
}

int DoReserveVirtual(void** addr, size_t len, int flags, size_t alignment, bool* refinedReservation, MapReceipt* receipt) {
    ValidateOutput(addr);
    if (len == 0 || (len & (PS5_PAGE_SIZE - 1)) != 0) return SCE_KERNEL_ERROR_EINVAL;
    GuestAllocations::Mutation mutation;
    const bool fixed = *addr != nullptr && (flags & GuestMapFixedFlag) != 0;
    if (fixed) {
        if (GuestArena::GuestArenaMapperOnly_nid_no_patch(*addr, len)) {
            if (!FixedReserveValid(*addr, len, alignment)) return SCE_KERNEL_ERROR_EINVAL;
            GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(*addr, len);
        }
        if (GuestArena::GuestArenaAvailable_nid_postfix() && !GuestArena::GuestArenaFixedTarget_nid_no_patch(*addr, len)) return SCE_KERNEL_ERROR_EINVAL;
        if (GuestArena::GuestArenaOverlapsSystemReserved_nid_no_patch(reinterpret_cast<std::uintptr_t>(*addr), len)) return SCE_KERNEL_ERROR_ENOMEM;
        const auto deadline = GuestAllocations::GuestAllocationsPinDeadline_nid_postfix();
        do {
            if (FixedNoOverwriteConflict(mutation, *addr, len, flags)) {
                constexpr int SeparateReservation = GuestMapNoOverwrite | GuestMapNoCoalesce;
                if (refinedReservation == nullptr || (flags & SeparateReservation) != SeparateReservation ||
                    !mutation.Covers(*addr, len))
                    return SCE_KERNEL_ERROR_ENOMEM;
                const auto start = reinterpret_cast<std::uintptr_t>(*addr);
                const auto parent = FindReservation(start);
                if (!parent || len > parent->second.end - start) return SCE_KERNEL_ERROR_ENOMEM;
                try {
                    ValidateRange(*addr, len, ValidateAlignment(alignment));
                } catch (const std::invalid_argument&) {
                    return SCE_KERNEL_ERROR_EINVAL;
                }
                if (!IsUnbackedReservationRange(mutation, *addr, len, parent->second.mappingSerial))
                    return SCE_KERNEL_ERROR_ENOMEM;
                try {
                    RecordReservation(*addr, len, parent->second.mappingSerial);
                } catch (const std::bad_alloc&) {
                    return SCE_KERNEL_ERROR_ENOMEM;
                }
                *refinedReservation = true;
                Trace("reserve within existing reservation %p+0x%zx flags=0x%x align=0x%zx", *addr, len, flags, alignment);
                return 0;
            }
        } while (mutation.WaitedForPins(TargetSpans(*addr, len), deadline));
        if (mutation.Covers(*addr, len)) {
            if ((flags & GuestMapNoOverwrite) == 0 && RemapFixedIntoRegistered(mutation, *addr, len, 0, GuestMapFixedFlag)) {
                RecordReservation(*addr, len, ReservationMappingSerial(mutation, *addr, len));
                if (receipt != nullptr && receipt->guestSlot != nullptr) receipt->slotWritten = true;
                RecordMapReceipt(mutation, *addr, len, true, receipt);
                return 0;
            }
        }
        if (!RegisteredPiecesReleasable(mutation, *addr, len)) mutation.RequireAvailable(*addr, len);
        if (ArenaUsedOutsideRegistered(mutation, *addr, len)) return SCE_KERNEL_ERROR_ENOMEM;
        try {
            ValidateAlignment(alignment);
            ValidateRange(*addr, len, PS5_PAGE_SIZE);
        } catch (const std::invalid_argument&) {
            return SCE_KERNEL_ERROR_EINVAL;
        }
        ReplaceFixedOverlap(mutation, *addr, len, flags);
    }
    void* mapped = nullptr;
    if (fixed) {
        try {
            mapped = MapAligned(*addr, len, PROT_NONE, GuestMapFixedFlag | (flags & GuestMapNoCoalesce), alignment, !InMapperWindow(*addr, len));
        } catch (const std::invalid_argument&) {
            return SCE_KERNEL_ERROR_EINVAL;
        }
    } else {
        mapped = MapAligned(*addr, len, PROT_NONE, 0, alignment);
    }
    try {
        mutation.Add(mapped, len, false, false, false);
    } catch (...) {
        try {
            Unmap(mapped, len);
        } catch (const std::exception& error) {
            AbortCleanupFailure("DoReserveVirtual rollback unmap", mapped, len, error.what());
        } catch (...) {
            AbortCleanupFailure("DoReserveVirtual rollback unmap", mapped, len);
        }
        throw;
    }
    if (fixed && receipt != nullptr && receipt->guestSlot != nullptr) receipt->slotWritten = true;
    RecordMapReceipt(mutation, mapped, len, fixed, receipt);
    *addr = mapped;
    RecordReservation(mapped, len, ReservationMappingSerial(mutation, mapped, len));
    Trace("reserve %p+0x%zx flags=0x%x align=0x%zx", mapped, len, flags, alignment);
    return 0;
}

void CreateDirectMemoryBacking(int64_t start, size_t len) {
    std::lock_guard lock(g_directLock);
    const auto first = static_cast<std::uint64_t>(start);
    const auto last = first + len;
    if (auto block = g_physBlocks.upper_bound(first); (block != g_physBlocks.end() && block->first < last) || (block != g_physBlocks.begin() && std::prev(block)->second.end > first)) throw std::runtime_error("physical allocation overlaps live direct memory");
#if defined(__linux__)
    RegisterSharedBacking();
#endif
    const auto backing = std::make_shared<PhysicalBacking>(len, first);
    std::map<std::uint64_t, PhysicalPage> pages;
    for (std::size_t offset = 0; offset < len; offset += PS5_PAGE_SIZE) pages.emplace(first + offset, PhysicalPage{backing, offset});
    g_physBlocks.emplace(first, PhysicalBlock{last, first, backing});
    g_physPages.merge(pages);
    Trace("allocate physical 0x%llx+0x%zx", static_cast<unsigned long long>(first), len);
}

void ForgetDirectMemory(int64_t start, size_t len) {
    const auto first = static_cast<std::uint64_t>(start);
    std::lock_guard lock(g_directLock);
    ValidatePhysicalRange(first, len);
    SplitPhysicalBlock(first);
    SplitPhysicalBlock(first + len);
    EraseProtectionLimits(first, first + len);
    g_physBlocks.erase(g_physBlocks.lower_bound(first), g_physBlocks.lower_bound(first + len));
    g_physPages.erase(g_physPages.lower_bound(first), g_physPages.lower_bound(first + len));
    ErasePhysMappings(first, first + len);
    Trace("release physical 0x%llx+0x%zx", static_cast<unsigned long long>(first), len);
}

bool LimitDirectMemoryProtection(int64_t start, size_t len, int prot) {
    const auto first = static_cast<std::uint64_t>(start);
    std::lock_guard lock(g_directLock);
    if (FirstUnallocatedPage(first, len)) return false;
    EraseProtectionLimits(first, first + len);
    g_protectionLimits.emplace(first, ProtectionLimit{first + len, prot});
    return true;
}

bool DirectMemoryProtectionAllowed(int64_t start, size_t len, int prot) {
    const auto first = static_cast<std::uint64_t>(start);
    const auto last = first + len;
    std::lock_guard lock(g_directLock);
    auto limit = g_protectionLimits.upper_bound(first);
    if (limit != g_protectionLimits.begin() && std::prev(limit)->second.end > first) --limit;
    for (; limit != g_protectionLimits.end() && limit->first < last; ++limit) {
        if ((prot & ~limit->second.prot) != 0) return false;
    }
    return true;
}

bool GuestReservation(std::uintptr_t addr, std::uintptr_t* start, std::uintptr_t* end) {
    const auto containing = FindReservation(addr);
    if (!containing) return false;
    *start = containing->first;
    *end = containing->second.end;
    return true;
}

bool GuestPoolCommit(std::uintptr_t addr) { return FindPoolCommit(addr).has_value(); }

std::size_t PoolCommittedBytes() {
    std::lock_guard lock(g_reservationLock);
    std::size_t bytes = 0;
    for (const auto& [start, range] : g_poolCommits) bytes += range.end - start;
    return bytes;
}

bool GuestProtection(uintptr_t addr, int* prot) {
    std::lock_guard lock(g_protectionLock);
    auto next = g_protections.upper_bound(addr);
    if (next == g_protections.begin()) return false;
    const auto containing = std::prev(next);
    if (addr >= containing->second.end) return false;
    *prot = containing->second.prot;
    return true;
}

bool GuestMapRange(std::uintptr_t addr, std::uintptr_t* start, std::uintptr_t* end, int* prot) {
    std::lock_guard lock(g_protectionLock);
    const auto next = g_protections.upper_bound(addr);
    if (next == g_protections.begin()) return false;
    const auto containing = std::prev(next);
    if (addr >= containing->second.end || containing->second.map == 0) return false;
    *start = containing->first;
    *end = containing->second.end;
    *prot = containing->second.prot;
    return true;
}

void GuestPageTableUsage(std::uint64_t granularity, std::uint64_t* cpuEntries, std::uint64_t* gpuEntries) {
    constexpr std::uint64_t GpuDirectorySpan = 1ULL << 30;
    constexpr std::uint64_t FirstGpuMappingCpuEntries = 1;
    constexpr std::uint64_t FirstGpuMappingGpuEntries = 3;
    struct DirectSpan {
        std::uintptr_t start;
        std::uintptr_t end;
        std::uint64_t phys;
    };
    std::vector<DirectSpan> direct;
    {
        std::lock_guard lock(g_directLock);
        direct.reserve(g_directMappings.size());
        for (const auto& [start, mapping] : g_directMappings) direct.push_back({start, mapping.end, mapping.phys});
    }
    const auto largePage = [&](std::uintptr_t granule) {
        const auto next = std::upper_bound(direct.begin(), direct.end(), granule, [](std::uintptr_t address, const DirectSpan& span) { return address < span.start; });
        if (next == direct.begin()) return false;
        const auto& span = *std::prev(next);
        return granule + granularity <= span.end && (span.phys + (granule - span.start)) % granularity == 0;
    };
    std::uint64_t cpu = 0;
    std::uint64_t gpu = 0;
    std::uint64_t cpuNext = 0;
    std::uint64_t gpuNext = 0;
    std::uint64_t directoryNext = 0;
    std::lock_guard lock(g_protectionLock);
    for (const auto& [start, range] : g_protections) {
        if (range.end <= start) continue;
        const auto first = start / granularity;
        const auto last = (range.end - 1) / granularity;
        if (last + 1 > std::max(first, cpuNext)) cpu += last + 1 - std::max(first, cpuNext);
        cpuNext = std::max(cpuNext, last + 1);
        if ((range.prot & GuestProtGpuReadWrite) == 0) continue;
        const auto firstDirectory = start / GpuDirectorySpan;
        const auto lastDirectory = (range.end - 1) / GpuDirectorySpan;
        if (lastDirectory + 1 > std::max(firstDirectory, directoryNext)) gpu += lastDirectory + 1 - std::max(firstDirectory, directoryNext);
        directoryNext = std::max(directoryNext, lastDirectory + 1);
        for (auto granule = std::max(first, gpuNext); granule <= last; ++granule) {
            const auto address = static_cast<std::uintptr_t>(granule * granularity);
            if (address < start || address + granularity > range.end || !largePage(address)) ++gpu;
        }
        gpuNext = std::max(gpuNext, last + 1);
    }
    *cpuEntries = cpu + (g_gpuMapped ? FirstGpuMappingCpuEntries : 0);
    *gpuEntries = gpu + (g_gpuMapped ? FirstGpuMappingGpuEntries : 0);
}

bool QueryDirectMapping(std::uintptr_t address, std::uintptr_t* start, std::uintptr_t* end, std::uint64_t* offset, int* memoryType, std::uintptr_t mapStart, std::uintptr_t mapEnd) {
    std::uint64_t phys;
    {
        std::lock_guard lock(g_directLock);
        const auto next = g_directMappings.upper_bound(address);
        const auto it = next == g_directMappings.begin() ? g_directMappings.end() : std::prev(next);
        if (it == g_directMappings.end() || address >= it->second.end) {
            if (mapStart < mapEnd) {
                *start = it == g_directMappings.end() ? mapStart : std::max(mapStart, it->second.end);
                *end = next == g_directMappings.end() ? mapEnd : std::min(mapEnd, next->first);
            }
            return false;
        }
        *start = it->first;
        *end = it->second.end;
        phys = it->second.phys + (address - it->first);
        const auto oneRun = [&] {
            auto piece = g_directMappings.upper_bound(mapStart);
            if (piece == g_directMappings.begin()) return false;
            --piece;
            for (auto cursor = mapStart; cursor < mapEnd; ++piece) {
                if (piece == g_directMappings.end() || piece->first > cursor || piece->second.end <= cursor) return false;
                if (piece->second.phys + (cursor - piece->first) + address != phys + cursor) return false;
                cursor = piece->second.end;
            }
            return true;
        };
        if (mapStart < mapEnd && oneRun()) {
            *start = mapStart;
            *end = mapEnd;
        }
    }
    *offset = phys - (address - *start);
    std::int64_t blockStart = 0;
    std::int64_t blockEnd = 0;
    if (!DirectMemoryFindTypeRun(phys, *offset, phys + (*end - address), &blockStart, &blockEnd, memoryType)) return false;
    const auto behind = phys - static_cast<std::uint64_t>(blockStart);
    const auto ahead = static_cast<std::uint64_t>(blockEnd) - phys;
    if (address - *start > behind) {
        *offset += address - *start - behind;
        *start = address - behind;
    }
    if (*end - address > ahead) *end = address + ahead;
    return true;
}

bool QueryNextDirectMapping(std::uintptr_t address, std::uintptr_t limit, std::uintptr_t* start, std::uintptr_t* end, std::uint64_t* offset) {
    if (address >= limit) return false;
    std::lock_guard lock(g_directLock);
    const auto next = g_directMappings.upper_bound(address);
    if (next != g_directMappings.begin()) {
        const auto prev = std::prev(next);
        if (address < prev->second.end) {
            *start = prev->first;
            *end = prev->second.end;
            *offset = prev->second.phys;
            return true;
        }
    }
    if (next != g_directMappings.end() && next->first < limit) {
        *start = next->first;
        *end = next->second.end;
        *offset = next->second.phys;
        return true;
    }
    return false;
}

bool QuerySharedMapping(std::uintptr_t start, std::uintptr_t end) {
    if (start >= end || g_sharedMappingCount.load(std::memory_order_acquire) == 0) return false;
    std::lock_guard lock(g_protectionLock);
    const auto next = g_sharedMappings.upper_bound(start);
    if (next != g_sharedMappings.begin() && std::prev(next)->second > start) return true;
    return next != g_sharedMappings.end() && next->first < end;
}

bool DirectMemoryUse(const std::uintptr_t* bounds, std::size_t count, std::uint64_t* direct, std::uint64_t* mapped) {
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> pieces;
    {
        std::unique_lock lock(g_directLock, std::try_to_lock);
        if (!lock.owns_lock()) return false;
        for (std::size_t index = 0; index < count; ++index) {
            const auto start = bounds[index * 2];
            const auto end = bounds[index * 2 + 1];
            auto it = g_directMappings.upper_bound(start);
            if (it != g_directMappings.begin()) --it;
            for (; it != g_directMappings.end() && it->first < end; ++it) {
                const auto first = std::max<std::uintptr_t>(start, it->first);
                const auto last = std::min<std::uintptr_t>(end, it->second.end);
                if (first < last) pieces.emplace_back(first, last);
            }
        }
    }
    std::uint64_t directBytes = 0;
    std::uint64_t mappedBytes = 0;
    std::unique_lock lock(g_protectionLock, std::try_to_lock);
    if (!lock.owns_lock()) return false;
    for (const auto& [start, end] : pieces) {
        directBytes += end - start;
        auto it = g_protections.upper_bound(start);
        if (it != g_protections.begin()) --it;
        for (; it != g_protections.end() && it->first < end; ++it) {
            const auto first = std::max<std::uintptr_t>(start, it->first);
            const auto last = std::min<std::uintptr_t>(end, it->second.end);
            if (it->second.prot != 0 && first < last) mappedBytes += last - first;
        }
    }
    *direct = directBytes;
    *mapped = mappedBytes;
    return true;
}

bool DirectMemoryAliased(std::uintptr_t address, std::size_t bytes) {
    const auto end = address + bytes;
    std::lock_guard lock(g_directLock);
    auto it = g_directMappings.upper_bound(address);
    if (it != g_directMappings.begin()) --it;
    for (; it != g_directMappings.end() && it->first < end; ++it) {
        if (it->second.end <= address) continue;
        const auto first = std::max<std::uintptr_t>(address, it->first);
        const auto last = std::min<std::uintptr_t>(end, it->second.end);
        const auto phys = it->second.phys + (first - it->first);
        if (MappingsSharingPhys(phys, phys + (last - first)).size() > 1) return true;
    }
    return false;
}

void UnmapDirectMemoryRange(int64_t start, size_t len) {
    const auto first = static_cast<std::uint64_t>(start);
    const auto released = PhysicalViews(first, len);
    const auto mapperOnly = std::find_if(released.begin(), released.end(), [](const auto& view) { return GuestArena::GuestArenaMapperOnly_nid_no_patch(reinterpret_cast<const void*>(view.first), view.second); });
    if (mapperOnly != released.end()) GuestArena::GuestArenaRequireMapperAccess_nid_no_patch(reinterpret_cast<const void*>(mapperOnly->first), mapperOnly->second);
    GuestAllocations::Mutation mutation;
    const auto deadline = GuestAllocations::GuestAllocationsPinDeadline_nid_postfix();
    GuestAllocations::Spans views;
    GuestAllocations::Spans spans;
    do {
        views = PhysicalViews(first, len);
        spans.clear();
        for (const auto& [address, bytes] : views) {
            const auto target = TargetSpans(reinterpret_cast<const void*>(address), bytes);
            spans.insert(spans.end(), target.begin(), target.end());
        }
    } while (mutation.WaitedForPins(spans, deadline));
    for (const auto& [address, bytes] : views) {
        Trace("unmap released view %p+0x%zx", reinterpret_cast<void*>(address), bytes);
        UnmapRegistered(mutation, reinterpret_cast<void*>(address), bytes);
    }
    if (!PhysicalViews(first, len).empty()) throw std::runtime_error("released direct memory view survived its unmap");
}

void DirectMemoryPauseBeforeRetypeForTest(void (*pause)()) {
    g_retypePause.store(pause, std::memory_order_release);
}

void DirectMemoryFailAfterOverlapUnmapForTest(bool (*fail)()) {
    g_failAfterOverlapUnmap.store(fail, std::memory_order_release);
}

void DirectMemoryFailOnRunMapForTest(bool (*fail)(std::size_t)) {
    g_failOnRunMap.store(fail, std::memory_order_release);
}

void DirectMemoryFailResetForTest(bool (*fail)()) {
    g_failReset.store(fail, std::memory_order_release);
}

void DirectMemoryFailBeforeSerialUnmapForTest(bool (*fail)()) {
    g_failBeforeSerialUnmap.store(fail, std::memory_order_release);
}

void DirectMemoryObserveSerialReleaseForTest(void (*observer)(void*)) {
    g_serialReleaseObserver.store(observer, std::memory_order_release);
}

bool DirectMemoryReleaseClaimed(std::uint64_t first, std::uint64_t last, std::uint64_t* claimEnd) {
    std::lock_guard lock(g_directLock);
    return ReleasingLocked(first, last, claimEnd);
}

bool DirectMemoryTryAddReleaseClaim(std::uint64_t first, std::uint64_t last) {
    std::lock_guard lock(g_directLock);
    if (MapHeldLocked(first, last)) return false;
    g_releaseClaims.emplace(first, last);
    return true;
}

bool DirectMemoryMapHeld(std::uint64_t first, std::uint64_t last) {
    std::lock_guard lock(g_directLock);
    return MapHeldLocked(first, last);
}

void DirectMemoryRemoveReleaseClaim(std::uint64_t first) {
    std::lock_guard lock(g_directLock);
    g_releaseClaims.erase(first);
}
