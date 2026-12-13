#include "prx/libSceJson/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

using namespace SceJson;

namespace {

constexpr int ErrorNoMemory = static_cast<int>(0x80848102);
constexpr int ErrorNotInitialized = static_cast<int>(0x80848110);

void Check(bool value, int line, const char* message) {
    if (!value) {
        std::fprintf(stderr, "GuestSceJsonGuestPointers failed at line %d: %s\n", line, message);
        std::abort();
    }
}
#define Require(value, message) Check((value), __LINE__, (message))

long liveAllocations = 0;

void* APS5_VABI TestAllocate(MemAllocator*, std::size_t size, void* userData) {
    Require(userData == &liveAllocations, "allocator userData");
    ++liveAllocations;
    return std::malloc(size);
}

void APS5_VABI TestDeallocate(MemAllocator*, void* pointer, void* userData) {
    Require(userData == &liveAllocations, "deallocator userData");
    if (pointer != nullptr) --liveAllocations;
    std::free(pointer);
}

void* const allocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&TestAllocate),
    reinterpret_cast<void*>(&TestDeallocate),
};
MemAllocator allocator {allocatorVtable};

std::size_t PageSize() {
#ifdef _WIN32
    SYSTEM_INFO info {};
    GetSystemInfo(&info);
    return info.dwPageSize ? static_cast<std::size_t>(info.dwPageSize) : 4096;
#else
    const long size = sysconf(_SC_PAGESIZE);
    return size > 0 ? static_cast<std::size_t>(size) : 4096;
#endif
}

struct GuardedRegion {
    char* base = nullptr;
    std::size_t pageSize = 0;

    GuardedRegion() : pageSize(PageSize()) {
#ifdef _WIN32
        base = static_cast<char*>(VirtualAlloc(nullptr, pageSize * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        Require(base != nullptr, "allocate guarded region");
        DWORD oldProtect = 0;
        Require(VirtualProtect(base + pageSize, pageSize, PAGE_NOACCESS, &oldProtect) != 0, "protect guard page");
#else
        void* mapped = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED, "allocate guarded region");
        base = static_cast<char*>(mapped);
        Require(mprotect(base + pageSize, pageSize, PROT_NONE) == 0, "protect guard page");
#endif
    }

    GuardedRegion(const GuardedRegion&) = delete;
    GuardedRegion& operator=(const GuardedRegion&) = delete;

    ~GuardedRegion() {
        if (base == nullptr) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize * 2);
#endif
    }

    void MakeReadOnly() {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(base, pageSize, PAGE_READONLY, &oldProtect) != 0, "make read-only");
#else
        Require(mprotect(base, pageSize, PROT_READ) == 0, "make read-only");
#endif
    }

    void MakeReadWrite() {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(base, pageSize, PAGE_READWRITE, &oldProtect) != 0, "make read-write");
#else
        Require(mprotect(base, pageSize, PROT_READ | PROT_WRITE) == 0, "make read-write");
#endif
    }

    char* GuardPage() const {
        return base + pageSize;
    }
};

template <typename F>
void RequireGuestFault(F call, const char* function, const char* message) {
    errno = 73;
    const auto beforeNotImpl = NotImplementedCalls_nid_no_patch();
    bool faulted = false;
    try {
        call();
    } catch (const std::runtime_error& error) {
        const std::string expected = std::string(function) + " called with an input the console module faults on";
        faulted = std::string(error.what()).starts_with(expected);
    }
    Require(faulted, message);
    Require(errno == 73, "errno must be preserved on guest fault");
    Require(NotImplementedCalls_nid_no_patch() == beforeNotImpl, "must not increment NotImplementedCalls");
}

int APS5_VABI DummyRead(char& character, void*) {
    character = '0';
    return 0;
}

int APS5_VABI DummySerialize(String&, void*) {
    return 0;
}

String MakeInlineString(const char* text) {
    String out {};
    const std::size_t len = std::strlen(text);
    Require(len <= 15, "inline string length");
    out.size = len;
    out.capacity = 15;
    std::memcpy(out.storage.buffer, text, len + 1);
    return out;
}

struct LateReadOnlyContext {
    GuardedRegion* region;
    int allocationsRemaining;
};

void* APS5_VABI LateReadOnlyAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<LateReadOnlyContext*>(userData);
    ++liveAllocations;
    if (ctx->allocationsRemaining > 0 && --ctx->allocationsRemaining == 0) {
        ctx->region->MakeReadOnly();
    }
    return std::malloc(size);
}

void APS5_VABI LateReadOnlyDeallocate(MemAllocator*, void* pointer, void*) {
    if (pointer != nullptr) --liveAllocations;
    std::free(pointer);
}

void* const lateReadOnlyVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&LateReadOnlyAllocate),
    reinterpret_cast<void*>(&LateReadOnlyDeallocate),
};

void TestInitializerFaults() {
    GuardedRegion region;
    auto* roInit = reinterpret_cast<Initializer*>(region.base);
    roInit->initialized = false;
    region.MakeReadOnly();

    auto* unmappedInit = reinterpret_cast<Initializer*>(std::uintptr_t{0x10});
    auto* unmappedParam = reinterpret_cast<const InitParameter*>(std::uintptr_t{0x10});
    InitParameter validParam {&allocator, &liveAllocations, 16};

    RequireGuestFault([&] { _ZN3sce4Json11InitializerC1Ev_nid_no_patch(nullptr); },
                      "_ZN3sce4Json11InitializerC1Ev_nid_no_patch", "InitializerC1 null");
    RequireGuestFault([&] { _ZN3sce4Json11InitializerC2Ev_nid_no_patch(unmappedInit); },
                      "_ZN3sce4Json11InitializerC2Ev_nid_no_patch", "InitializerC2 unmapped");
    RequireGuestFault([&] { _ZN3sce4Json11InitializerC1Ev_nid_no_patch(roInit); },
                      "_ZN3sce4Json11InitializerC1Ev_nid_no_patch", "InitializerC1 read-only");

    RequireGuestFault([&] { _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(nullptr, &validParam); },
                      "_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch", "initialize null self");
    RequireGuestFault([&] { _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(unmappedInit, &validParam); },
                      "_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch", "initialize unmapped self");
    RequireGuestFault([&] { _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(roInit, &validParam); },
                      "_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch", "initialize read-only self");

    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    RequireGuestFault([&] { _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, nullptr); },
                      "_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch", "initialize null param");
    RequireGuestFault([&] { _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, unmappedParam); },
                      "_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch", "initialize unmapped param");

    InitParameter badAllocParam {nullptr, &liveAllocations, 16};
    RequireGuestFault([&] { _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &badAllocParam); },
                      "_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch", "initialize null allocator");

    MemAllocator badVtableAlloc {nullptr};
    InitParameter badVtableParam {&badVtableAlloc, &liveAllocations, 16};
    RequireGuestFault([&] { _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &badVtableParam); },
                      "_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch", "initialize null vtable");

    Require(_ZN3sce4Json11s_initparamE_nid_no_patch == nullptr && liveAllocations == 0, "failed initialize leaves clean state");

    region.MakeReadWrite();
    roInit->initialized = false;
    MemAllocator lateReadOnlyAlloc {lateReadOnlyVtable};
    LateReadOnlyContext lateCtx {&region, 5};
    InitParameter lateReadOnlyParam {&lateReadOnlyAlloc, &lateCtx, 16};
    RequireGuestFault([&] { _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(roInit, &lateReadOnlyParam); },
                      "_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch",
                      "initialize faults cleanly when self becomes read-only before final write");
    Require(_ZN3sce4Json11s_initparamE_nid_no_patch == nullptr && liveAllocations == 0,
            "failed final write in initialize rolls back shared state");
    Require(!roInit->initialized, "failed final write leaves Initializer uninitialized");

    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &validParam) == 0, "valid initialize");
    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(roInit) == ErrorNotInitialized, "terminate read-only uninitialized");

    region.MakeReadWrite();
    roInit->initialized = true;
    region.MakeReadOnly();
    RequireGuestFault([&] { _ZN3sce4Json11Initializer9terminateEv_nid_no_patch(nullptr); },
                      "_ZN3sce4Json11Initializer9terminateEv_nid_no_patch", "terminate null");
    RequireGuestFault([&] { _ZN3sce4Json11Initializer9terminateEv_nid_no_patch(unmappedInit); },
                      "_ZN3sce4Json11Initializer9terminateEv_nid_no_patch", "terminate unmapped");
    RequireGuestFault([&] { _ZN3sce4Json11Initializer9terminateEv_nid_no_patch(roInit); },
                      "_ZN3sce4Json11Initializer9terminateEv_nid_no_patch", "terminate read-only initialized");
    RequireGuestFault([&] { _ZN3sce4Json11InitializerD1Ev_nid_no_patch(roInit); },
                      "_ZN3sce4Json11InitializerD1Ev_nid_no_patch", "InitializerD1 read-only initialized");
    Require(_ZN3sce4Json11s_initparamE_nid_no_patch != nullptr, "failed terminate keeps initialized state");

    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "clean terminate");
    Require(liveAllocations == 0, "zero leaks after terminate");
}

void TestRootParamFaults() {
    GuardedRegion region;
    auto* roRoot = reinterpret_cast<RootParam*>(region.base);
    *roRoot = {};
    region.MakeReadOnly();
    auto* unmappedRoot = reinterpret_cast<RootParam*>(std::uintptr_t{0x10});
    const long baseline = liveAllocations;

    RequireGuestFault([&] { _ZN3sce4Json9RootParamC1Ev_nid_no_patch(nullptr); },
                      "_ZN3sce4Json9RootParamC1Ev_nid_no_patch", "RootParamC1 null");
    RequireGuestFault([&] { _ZN3sce4Json9RootParamC2Ev_nid_no_patch(unmappedRoot); },
                      "_ZN3sce4Json9RootParamC2Ev_nid_no_patch", "RootParamC2 unmapped");
    RequireGuestFault([&] { _ZN3sce4Json9RootParamC1Ev_nid_no_patch(roRoot); },
                      "_ZN3sce4Json9RootParamC1Ev_nid_no_patch", "RootParamC1 read-only");
    Require(liveAllocations == baseline, "RootParamC1 fault leaks no memory");

    _ZN3sce4Json9RootParamD1Ev_nid_no_patch(roRoot);
    RequireGuestFault([&] { _ZN3sce4Json9RootParamD1Ev_nid_no_patch(nullptr); },
                      "_ZN3sce4Json9RootParamD1Ev_nid_no_patch", "RootParamD1 null");
    RequireGuestFault([&] { _ZN3sce4Json9RootParamD2Ev_nid_no_patch(unmappedRoot); },
                      "_ZN3sce4Json9RootParamD2Ev_nid_no_patch", "RootParamD2 unmapped");

    region.MakeReadWrite();
    _ZN3sce4Json9RootParamC1Ev_nid_no_patch(roRoot);
    region.MakeReadOnly();
    RequireGuestFault([&] { _ZN3sce4Json9RootParamD1Ev_nid_no_patch(roRoot); },
                      "_ZN3sce4Json9RootParamD1Ev_nid_no_patch", "RootParamD1 read-only with nullValue");
    region.MakeReadWrite();
    _ZN3sce4Json9RootParamD1Ev_nid_no_patch(roRoot);
    Require(liveAllocations == baseline, "RootParam cleanup");
}

void TestValueFaults() {
    GuardedRegion region;
    auto* roVal = reinterpret_cast<Value*>(region.base);
    _ZN3sce4Json5ValueC1El_nid_no_patch(roVal, 42);
    auto* roOut = reinterpret_cast<String*>(region.base + 128);
    *roOut = MakeInlineString("ro");
    region.MakeReadOnly();

    auto* unmappedVal = reinterpret_cast<Value*>(std::uintptr_t{0x10});
    auto* unmappedStr = reinterpret_cast<String*>(std::uintptr_t{0x10});
    auto* unmappedArr = reinterpret_cast<const Array*>(std::uintptr_t{0x10});
    auto* unmappedObj = reinterpret_cast<const Object*>(std::uintptr_t{0x10});
    const long baseline = liveAllocations;

    RequireGuestFault([&] { _ZN3sce4Json5ValueC1Ev_nid_no_patch(nullptr); },
                      "_ZN3sce4Json5ValueC1Ev_nid_no_patch", "ValueC1 null");
    RequireGuestFault([&] { _ZN3sce4Json5ValueC2Ev_nid_no_patch(unmappedVal); },
                      "_ZN3sce4Json5ValueC2Ev_nid_no_patch", "ValueC2 unmapped");
    RequireGuestFault([&] { _ZN3sce4Json5ValueC1Ev_nid_no_patch(roVal); },
                      "_ZN3sce4Json5ValueC1Ev_nid_no_patch", "ValueC1 read-only");
    RequireGuestFault([&] { _ZN3sce4Json5ValueC1El_nid_no_patch(roVal, 1); },
                      "_ZN3sce4Json5ValueC1El_nid_no_patch", "ValueC1(int64) read-only");
    RequireGuestFault([&] { _ZN3sce4Json5ValueD1Ev_nid_no_patch(nullptr); },
                      "_ZN3sce4Json5ValueD1Ev_nid_no_patch", "ValueD1 null");
    RequireGuestFault([&] { _ZN3sce4Json5ValueD2Ev_nid_no_patch(unmappedVal); },
                      "_ZN3sce4Json5ValueD2Ev_nid_no_patch", "ValueD2 unmapped");
    RequireGuestFault([&] { _ZN3sce4Json5ValueD1Ev_nid_no_patch(roVal); },
                      "_ZN3sce4Json5ValueD1Ev_nid_no_patch", "ValueD1 read-only non-null");

    Value valid {};
    _ZN3sce4Json5ValueC1El_nid_no_patch(&valid, 99);
    RequireGuestFault([&] { _ZN3sce4Json5ValueC1ERKS1__nid_no_patch(&valid, unmappedVal); },
                      "_ZN3sce4Json5ValueC1ERKS1__nid_no_patch", "Value copy ctor unmapped source");
    RequireGuestFault([&] { _ZN3sce4Json5Value3setERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(&valid, unmappedStr); },
                      "_ZN3sce4Json5Value3setERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch", "Value::set(String) unmapped");
    RequireGuestFault([&] { _ZN3sce4Json5Value3setERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch(&valid, unmappedArr); },
                      "_ZN3sce4Json5Value3setERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch", "Value::set(Array) unmapped");
    RequireGuestFault([&] { _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(&valid, unmappedObj); },
                      "_ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch", "Value::set(Object) unmapped");

    String badHeapString {};
    badHeapString.capacity = 32;
    badHeapString.size = 10;
    badHeapString.storage.pointer = reinterpret_cast<char*>(std::uintptr_t{0x10});
    RequireGuestFault([&] { _ZN3sce4Json5Value3setERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(&valid, &badHeapString); },
                      "_ZN3sce4Json5Value3setERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch", "Value::set(String) unmapped heap buffer");

    RequireGuestFault([&] { _ZN3sce4Json5Value4swapERS1__nid_no_patch(&valid, roVal); },
                      "_ZN3sce4Json5Value4swapERS1__nid_no_patch", "Value::swap read-only other");
    Require(*_ZNK3sce4Json5Value10getIntegerEv_nid_no_patch(&valid) == 99, "swap fault leaves self unchanged");
    RequireGuestFault([&] { _ZN3sce4Json5Value4swapERS1__nid_no_patch(roVal, &valid); },
                      "_ZN3sce4Json5Value4swapERS1__nid_no_patch", "Value::swap read-only self");
    Require(*_ZNK3sce4Json5Value10getIntegerEv_nid_no_patch(&valid) == 99, "swap fault leaves other unchanged");

    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(roVal) == TypeInteger, "getType on read-only value");
    Require(*_ZNK3sce4Json5Value10getIntegerEv_nid_no_patch(roVal) == 42, "getInteger on read-only value");
    Require(_ZNK3sce4Json5ValuecvbEv_nid_no_patch(roVal), "operator bool on read-only value");
    Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(roVal) == 0, "count on read-only value");
    Require(_ZNK3sce4Json5Value7getRootEv_nid_no_patch(roVal) == roVal, "getRoot on read-only value");

    RequireGuestFault([&] { _ZNK3sce4Json5Value7getTypeEv_nid_no_patch(nullptr); },
                      "_ZNK3sce4Json5Value7getTypeEv_nid_no_patch", "getType null");
    RequireGuestFault([&] { _ZNK3sce4Json5ValuecvbEv_nid_no_patch(unmappedVal); },
                      "_ZNK3sce4Json5ValuecvbEv_nid_no_patch", "operator bool unmapped");
    RequireGuestFault([&] { _ZNK3sce4Json5Value5countEv_nid_no_patch(nullptr); },
                      "_ZNK3sce4Json5Value5countEv_nid_no_patch", "count null");
    RequireGuestFault([&] { _ZNK3sce4Json5Value7getRootEv_nid_no_patch(unmappedVal); },
                      "_ZNK3sce4Json5Value7getRootEv_nid_no_patch", "getRoot unmapped");
    RequireGuestFault([&] { _ZN3sce4Json5Value9setParentEPKS1__nid_no_patch(roVal, nullptr); },
                      "_ZN3sce4Json5Value9setParentEPKS1__nid_no_patch", "setParent read-only");
    RequireGuestFault([&] { _ZN3sce4Json5Value21setNullAccessCallBackEPFRKS1_NS0_9ValueTypeEPS2_PvES6__nid_no_patch(unmappedVal, nullptr, nullptr); },
                      "_ZN3sce4Json5Value21setNullAccessCallBackEPFRKS1_NS0_9ValueTypeEPS2_PvES6__nid_no_patch", "setNullAccessCallBack unmapped");
    RequireGuestFault([&] { _ZN3sce4Json5Value11referStringEv_nid_no_patch(nullptr); },
                      "_ZN3sce4Json5Value11referStringEv_nid_no_patch", "referString null");
    RequireGuestFault([&] { _ZN3sce4Json5Value12referIntegerEv_nid_no_patch(unmappedVal); },
                      "_ZN3sce4Json5Value12referIntegerEv_nid_no_patch", "referInteger unmapped");
    RequireGuestFault([&] { _ZNK3sce4Json5Value9getStringEv_nid_no_patch(nullptr); },
                      "_ZNK3sce4Json5Value9getStringEv_nid_no_patch", "getString null");
    RequireGuestFault([&] { _ZNK3sce4Json5Value10getIntegerEv_nid_no_patch(unmappedVal); },
                      "_ZNK3sce4Json5Value10getIntegerEv_nid_no_patch", "getInteger unmapped");
    RequireGuestFault([&] { _ZNK3sce4Json5ValueixEPKc_nid_no_patch(&valid, nullptr); },
                      "_ZNK3sce4Json5ValueixEPKc_nid_no_patch", "operator[](const char*) null key");
    RequireGuestFault([&] { _ZNK3sce4Json5ValueixEPKc_nid_no_patch(&valid, reinterpret_cast<const char*>(std::uintptr_t{0x10})); },
                      "_ZNK3sce4Json5ValueixEPKc_nid_no_patch", "operator[](const char*) unmapped key");

    region.MakeReadWrite();
    char* boundaryKey = region.GuardPage() - 3;
    boundaryKey[0] = 'a';
    boundaryKey[1] = 'b';
    boundaryKey[2] = 'c';
    RequireGuestFault([&] { _ZNK3sce4Json5ValueixEPKc_nid_no_patch(&valid, boundaryKey); },
                      "_ZNK3sce4Json5ValueixEPKc_nid_no_patch", "operator[](const char*) key crossing guard page");
    region.MakeReadOnly();

    RequireGuestFault([&] { _ZNK3sce4Json5Value8toStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(&valid, roOut); },
                      "_ZNK3sce4Json5Value8toStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch", "toString read-only out");
    RequireGuestFault([&] { _ZNK3sce4Json5Value8toStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(unmappedVal, roOut); },
                      "_ZNK3sce4Json5Value8toStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch", "toString unmapped self");
    RequireGuestFault([&] { _ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(&valid, roOut); },
                      "_ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch", "serialize read-only out");
    String okOut = MakeInlineString("");
    RequireGuestFault([&] { _ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEEPFiS7_PvES8__nid_no_patch(&valid, &okOut, nullptr, nullptr); },
                      "_ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEEPFiS7_PvES8__nid_no_patch", "serialize null callback");
    RequireGuestFault([&] { _ZN3sce4Json5Value18serialize_internalERSbIcSt11char_traitsIcENS0_8StlAllocIcEEEPFiS7_PvES8_PS1__nid_no_patch(&valid, roOut, DummySerialize, nullptr, nullptr); },
                      "_ZN3sce4Json5Value18serialize_internalERSbIcSt11char_traitsIcENS0_8StlAllocIcEEEPFiS7_PvES8_PS1__nid_no_patch", "serialize_internal read-only out");

    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&valid);
    region.MakeReadWrite();
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(roVal);
    Require(liveAllocations == baseline, "Value fault tests leak no memory");
}

void TestParserFaults() {
    GuardedRegion region;
    auto* roVal = reinterpret_cast<Value*>(region.base);
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(roVal);
    auto* roStream = reinterpret_cast<InputStream*>(region.base + 128);
    *roStream = {DummyRead, nullptr, -1, 0, false};
    auto* roOut = reinterpret_cast<String*>(region.base + 256);
    *roOut = MakeInlineString("");
    region.MakeReadOnly();

    auto* unmappedVal = reinterpret_cast<Value*>(std::uintptr_t{0x10});
    auto* unmappedStream = reinterpret_cast<InputStream*>(std::uintptr_t{0x10});
    auto* unmappedText = reinterpret_cast<const char*>(std::uintptr_t{0x10});
    const long baseline = liveAllocations;

    RequireGuestFault([&] { _ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch(nullptr); },
                      "_ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch", "parseQuadHex null stream");
    RequireGuestFault([&] { _ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch(roStream); },
                      "_ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch", "parseQuadHex read-only stream");

    InputStream nullReadStream {nullptr, nullptr, -1, 0, false};
    RequireGuestFault([&] { _ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch(&nullReadStream); },
                      "_ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch", "parseQuadHex null read callback");

    RequireGuestFault([&] { _ZN3sce4Json6Parser14parseCodePointERSbIcSt11char_traitsIcENS0_8StlAllocIcEEERNS0_11InputStreamE_nid_no_patch(roOut, unmappedStream); },
                      "_ZN3sce4Json6Parser14parseCodePointERSbIcSt11char_traitsIcENS0_8StlAllocIcEEERNS0_11InputStreamE_nid_no_patch", "parseCodePoint read-only out");
    RequireGuestFault([&] { _ZN3sce4Json6Parser11parseStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEERNS0_11InputStreamE_nid_no_patch(roOut, roStream); },
                      "_ZN3sce4Json6Parser11parseStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEERNS0_11InputStreamE_nid_no_patch", "parseString read-only out");
    RequireGuestFault([&] { _ZN3sce4Json6Parser10parseValueERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(roVal, roStream, nullptr); },
                      "_ZN3sce4Json6Parser10parseValueERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch", "parseValue read-only value");

    Value value {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&value);
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch(nullptr, DummyRead, nullptr); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch", "parse(callback) null value");
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch(roVal, DummyRead, nullptr); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch", "parse(callback) read-only value");
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch(&value, nullptr, nullptr); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch", "parse(callback) null callback");

    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(unmappedVal, "{}", 2); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch", "parse(buffer) unmapped value");
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(roVal, "{}", 2); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch", "parse(buffer) read-only value");
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&value, nullptr, 4); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch", "parse(buffer) null text");
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&value, unmappedText, 4); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch", "parse(buffer) unmapped text");

    region.MakeReadWrite();
    const char partial[] = "{\"k\":[1,2,\"abc";
    const std::size_t prefixLen = sizeof(partial) - 1;
    char* boundaryJson = region.GuardPage() - prefixLen;
    std::memcpy(boundaryJson, partial, prefixLen);
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&value, boundaryJson, prefixLen + 16); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch", "parse(buffer) partial mapped text faults cleanly");
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&value) == TypeNull, "partial buffer fault resets value to null");

    region.MakeReadOnly();
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPKc_nid_no_patch(roVal, "missing.json"); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPKc_nid_no_patch", "parse(file) read-only value");
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPKc_nid_no_patch(&value, nullptr); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPKc_nid_no_patch", "parse(file) null path");
    RequireGuestFault([&] { _ZN3sce4Json6Parser5parseERNS0_5ValueEPKc_nid_no_patch(&value, unmappedText); },
                      "_ZN3sce4Json6Parser5parseERNS0_5ValueEPKc_nid_no_patch", "parse(file) unmapped path");

    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&value);
    region.MakeReadWrite();
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(roVal);
    Require(liveAllocations == baseline, "Parser fault tests leak no memory");
}

struct ReplacementStreamContext {
    const char* text;
    std::size_t index;
    int calls;
};

int APS5_VABI ReplacementRead(char& character, void* context) {
    auto* ctx = static_cast<ReplacementStreamContext*>(context);
    ++ctx->calls;
    if (ctx->text[ctx->index] == '\0') {
        character = '\0';
        return 0;
    }
    character = ctx->text[ctx->index++];
    return 0;
}

struct MutatingStreamContext {
    InputStream* stream;
    ReplacementStreamContext* replacement;
    int calls;
};

int APS5_VABI MutatingRead(char& character, void* context) {
    auto* ctx = static_cast<MutatingStreamContext*>(context);
    ++ctx->calls;
    ctx->stream->read = ReplacementRead;
    ctx->stream->context = ctx->replacement;
    character = '"';
    return 0;
}

void TestStreamCallbackMutationAndLargeStrings() {
    const long baseline = liveAllocations;
    ReplacementStreamContext replacementCtx {"hello\\nworld\"", 0, 0};
    InputStream guestStream {MutatingRead, nullptr, -1, 0, false};
    MutatingStreamContext ctx {&guestStream, &replacementCtx, 0};
    guestStream.context = &ctx;

    Value parsed {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&parsed);
    Require(_ZN3sce4Json6Parser10parseValueERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(&parsed, &guestStream, nullptr),
            "parseValue with mutating callback succeeds");
    Require(ctx.calls == 1, "initial callback invoked once before replacement");
    Require(replacementCtx.calls == 13, "replacement callback invoked for remaining characters");
    Require(guestStream.read == ReplacementRead && guestStream.context == &replacementCtx,
            "callback mutation to InputStream::read and context preserved");
    Require(guestStream.character == '"' && guestStream.status == 0 && !guestStream.pushedBack,
            "InputStream character/status/pushedBack committed");
    const String* parsedStr = _ZNK3sce4Json5Value9getStringEv_nid_no_patch(&parsed);
    const char* parsedData = parsedStr->capacity > 15 ? parsedStr->storage.pointer : parsedStr->storage.buffer;
    Require(std::string(parsedData, parsedStr->size) == "hello\nworld", "parsed string matches");
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&parsed);

    InputStream pushedStream {nullptr, nullptr, 'a', 0, true};
    RequireGuestFault([&] { _ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch(&pushedStream); },
                      "_ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch",
                      "parseQuadHex faults on null read after consuming pushedBack char");
    Require(!pushedStream.pushedBack && pushedStream.character == 'a' && pushedStream.status == 0,
            "parseQuadHex commits consumed pushedBack state on exception path");

    std::string largePayload = "{\"long_key_exceeding_inline_capacity\":\"";
    for (int i = 0; i < 400; ++i) {
        largePayload.append("ab\\\"\\n");
    }
    largePayload.append("\"}");
    Value doc {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&doc);
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&doc, largePayload.data(), largePayload.size()) == 0,
            "parse large escaped document");
    String out = MakeInlineString("");
    Require(_ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(&doc, &out) == 0,
            "serialize large escaped document");
    const char* outData = out.capacity > 15 ? out.storage.pointer : out.storage.buffer;
    Require(std::string(outData, out.size) == largePayload, "large escaped round-trip matches");
    if (out.capacity > 15) _ZN3sce4Json4FreeEPv_nid_no_patch(out.storage.pointer);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&doc);
    std::string longKey(700, 'k');
    std::string longKeyDoc = "{\"" + longKey + "\":42}";
    Value longKeyVal {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&longKeyVal);
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&longKeyVal, longKeyDoc.data(), longKeyDoc.size()) == 0,
            "parse long key document");
    const Value* foundLongKey = _ZNK3sce4Json5ValueixEPKc_nid_no_patch(&longKeyVal, longKey.c_str());
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(foundLongKey) == TypeUInteger &&
                *_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(foundLongKey) == 42,
            "operator[](const char*) finds long key via chunked comparison");
    std::string wrongLongKey = longKey;
    wrongLongKey.back() = 'z';
    const Value* missingLongKey = _ZNK3sce4Json5ValueixEPKc_nid_no_patch(&longKeyVal, wrongLongKey.c_str());
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(missingLongKey) == TypeNull,
            "operator[](const char*) misses non-matching long key");
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&longKeyVal);

    std::string longRealDoc = "0." + std::string(600, '0') + "125e600";
    Value longRealVal {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&longRealVal);
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&longRealVal, longRealDoc.data(), longRealDoc.size()) == 0,
            "parse long real number");
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&longRealVal) == TypeReal, "long real has TypeReal");
    const double parsedReal = *_ZNK3sce4Json5Value7getRealEv_nid_no_patch(&longRealVal);
    Require(parsedReal > 0.1249 && parsedReal < 0.1251, "long real parses accurately");
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&longRealVal);

    Require(liveAllocations == baseline, "stream mutation and large string tests leak no memory");
}

struct LiveProgressContext {
    InputStream* stream;
    const char* text;
    std::size_t index;
    int calls;
    bool allMatched;
};

int APS5_VABI LiveProgressRead(char& character, void* context) {
    auto* ctx = static_cast<LiveProgressContext*>(context);
    const std::int32_t expectedChar = ctx->calls == 0 ? -1 : static_cast<unsigned char>(ctx->text[ctx->index - 1]);
    const std::int32_t expectedStatus = ctx->calls == 0 ? 0 : ctx->calls;
    if (ctx->stream->character != expectedChar || ctx->stream->status != expectedStatus || ctx->stream->pushedBack) {
        ctx->allMatched = false;
    }
    ++ctx->calls;
    if (ctx->text[ctx->index] == '\0') {
        character = '\0';
        return ctx->calls;
    }
    character = ctx->text[ctx->index++];
    return ctx->calls;
}

void TestLiveInputStreamProgress() {
    const long baseline = liveAllocations;
    const char* json = "  [12,\"ab\"]";
    InputStream guestStream {LiveProgressRead, nullptr, -1, 0, false};
    LiveProgressContext ctx {&guestStream, json, 0, 0, true};
    guestStream.context = &ctx;

    Value parsed {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&parsed);
    Require(_ZN3sce4Json6Parser10parseValueERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(&parsed, &guestStream, nullptr),
            "parseValue with live progress observer succeeds");
    Require(ctx.allMatched, "guest callback observed live-updated character, status, and pushedBack");
    Require(ctx.calls == static_cast<int>(std::strlen(json)), "observer called for every input byte");
    Require(guestStream.character == ']' && guestStream.status == ctx.calls && !guestStream.pushedBack,
            "final InputStream state committed after parseValue");
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&parsed) == TypeArray &&
                _ZNK3sce4Json5Value5countEv_nid_no_patch(&parsed) == 2,
            "parsed array has expected elements");
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&parsed);
    Require(liveAllocations == baseline, "live progress test leaks no memory");
}

struct BudgetAllocatorContext {
    std::size_t maxBytes;
    std::size_t allocatedBytes;
    long live;
    long rejections;
    bool enforce;
};

void* APS5_VABI BudgetAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<BudgetAllocatorContext*>(userData);
    if (ctx->enforce && size > ctx->maxBytes - ctx->allocatedBytes) {
        ++ctx->rejections;
        return nullptr;
    }
    void* ptr = std::malloc(size);
    if (ptr == nullptr) return nullptr;
    ctx->allocatedBytes += size;
    ++ctx->live;
    return ptr;
}

void APS5_VABI BudgetDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<BudgetAllocatorContext*>(userData);
    if (pointer != nullptr) --ctx->live;
    std::free(pointer);
}

void* const budgetAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&BudgetAllocate),
    reinterpret_cast<void*>(&BudgetDeallocate),
};

struct CountingReadContext {
    const char* data;
    std::size_t size;
    std::size_t offset;
};

int APS5_VABI CountingRead(char& character, void* context) {
    auto* ctx = static_cast<CountingReadContext*>(context);
    if (ctx->offset >= ctx->size) {
        character = '\0';
        return 0;
    }
    character = ctx->data[ctx->offset++];
    return 0;
}

void TestBudgetCappedAllocator() {
    BudgetAllocatorContext ctx {1024, 0, 0, 0, false};
    MemAllocator budgetAlloc {budgetAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&budgetAlloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize with budget allocator");

    ctx.allocatedBytes = 0;
    ctx.rejections = 0;
    ctx.enforce = true;

    const std::string longStringJson = "\"" + std::string(4096, 'a') + "\"";
    CountingReadContext stringReader {longStringJson.data(), longStringJson.size(), 0};
    Value value {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&value);
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch(&value, CountingRead, &stringReader) == ErrorNoMemory,
            "budget-capped allocator rejects oversized string during chunked flushing");
    Require(ctx.rejections > 0, "string parse consulted budget allocator");
    Require(stringReader.offset < 2048, "chunked flushing rejected oversized string before reading full token");
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&value) == TypeNull, "rejected string resets value to null");

    ctx.allocatedBytes = 0;
    ctx.rejections = 0;
    const std::string longNumberJson = std::string(4096, '9');
    CountingReadContext numberReader {longNumberJson.data(), longNumberJson.size(), 0};
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch(&value, CountingRead, &numberReader) == ErrorNoMemory,
            "budget-capped allocator rejects oversized number during chunked flushing");
    Require(ctx.rejections > 0, "number parse consulted budget allocator");
    Require(numberReader.offset < 2048, "chunked flushing rejected oversized number before reading full token");
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&value) == TypeNull, "rejected number resets value to null");

    ctx.allocatedBytes = 0;
    ctx.rejections = 0;
    const std::string longKeyJson = "{\"" + std::string(4096, 'k') + "\":1}";
    CountingReadContext keyReader {longKeyJson.data(), longKeyJson.size(), 0};
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch(&value, CountingRead, &keyReader) == ErrorNoMemory,
            "budget-capped allocator rejects oversized object key during chunked flushing");
    Require(ctx.rejections > 0, "object key parse consulted budget allocator");
    Require(keyReader.offset < 2048, "chunked flushing rejected oversized object key before reading full token");
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&value) == TypeNull, "rejected object key resets value to null");

    ctx.enforce = false;
    std::string serializedInput = "\"";
    for (int i = 0; i < 600; ++i) serializedInput.append("\\n");
    serializedInput.push_back('"');
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&value, serializedInput.data(), serializedInput.size()) == 0,
            "parse escapable string before serialize budget check");
    ctx.allocatedBytes = 0;
    ctx.rejections = 0;
    ctx.enforce = true;
    String out = MakeInlineString("");
    bool serializeRejected = false;
    try {
        (void)_ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(&value, &out);
    } catch (int code) {
        serializeRejected = code == -1;
    }
    Require(serializeRejected && ctx.rejections > 0, "AppendEscaped chunked flushing consults budget allocator");
    ctx.enforce = false;
    if (out.capacity > 15) _ZN3sce4Json4FreeEPv_nid_no_patch(out.storage.pointer);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&value);
    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "terminate budget allocator");
    Require(ctx.live == 0, "zero leaked allocations in budget allocator test");
}

struct FlipReadOnlyAllocatorContext {
    GuardedRegion* region;
    long live;
    bool armed;
};

void* APS5_VABI FlipReadOnlyAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<FlipReadOnlyAllocatorContext*>(userData);
    if (ctx->armed && ctx->region != nullptr) {
        ctx->region->MakeReadOnly();
    }
    void* ptr = std::malloc(size);
    if (ptr != nullptr) ++ctx->live;
    return ptr;
}

void APS5_VABI FlipReadOnlyDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<FlipReadOnlyAllocatorContext*>(userData);
    if (pointer != nullptr) --ctx->live;
    std::free(pointer);
}

void* const flipReadOnlyAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&FlipReadOnlyAllocate),
    reinterpret_cast<void*>(&FlipReadOnlyDeallocate),
};

void TestSetTypeFinalWriteFaultCleanup() {
    GuardedRegion region;
    FlipReadOnlyAllocatorContext ctx {&region, 0, false};
    MemAllocator flipAlloc {flipReadOnlyAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&flipAlloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize with flip-read-only allocator");

    const ValueType types[] = {TypeString, TypeArray, TypeObject};
    for (const ValueType targetType : types) {
        region.MakeReadWrite();
        auto* value = reinterpret_cast<Value*>(region.base);
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(value);
        const long baseline = ctx.live;
        ctx.armed = true;
        RequireGuestFault(
            [&] { _ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch(value, targetType); },
            "_ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch",
            "SetType faults on final write after allocator makes destination read-only");
        ctx.armed = false;
        region.MakeReadWrite();
        Require(ctx.live == baseline, "SetType final write fault leaks no payload allocations");
        Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(value) == TypeNull,
                "SetType leaves value as TypeNull after final write fault");
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(value);
        Require(ctx.live == baseline, "destroying Value after SetType fault leaks no allocations");
    }

    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "terminate flip-read-only allocator");
    Require(ctx.live == 0, "zero leaked allocations in SetType final write fault test");
}

void TestReservePublicationFaultCleanup() {
    GuardedRegion region;
    FlipReadOnlyAllocatorContext ctx {&region, 0, false};
    MemAllocator flipAlloc {flipReadOnlyAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&flipAlloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize reserve publication fault test");

    auto* out = reinterpret_cast<String*>(region.base);
    *out = MakeInlineString("");
    Value initial {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&initial);
    const std::string initialJson = "\"01234567890123456789\"";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&initial, initialJson.data(), initialJson.size()) == 0,
            "parse initial string for reserve fault test");
    Require(_ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(&initial, out) == 0,
            "serialize initial heap-backed string");
    Require(out->capacity > 15 && out->storage.pointer != nullptr, "initial serialized string uses heap storage");
    char* const oldPtr = out->storage.pointer;
    const std::size_t oldSize = out->size;
    const std::size_t oldCap = out->capacity;

    Value bigger {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&bigger);
    const std::string biggerJson = "\"" + std::string(96, 'x') + "\"";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&bigger, biggerJson.data(), biggerJson.size()) == 0,
            "parse larger string for reserve fault test");

    const long baseline = ctx.live;
    ctx.armed = true;
    RequireGuestFault(
        [&] { (void)_ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(&bigger, out); },
        "_ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch",
        "Reserve faults when destination String header becomes read-only during allocation");
    ctx.armed = false;
    region.MakeReadWrite();
    Require(ctx.live == baseline, "Reserve publication fault releases fresh buffer and keeps old buffer live");
    Require(out->storage.pointer == oldPtr && out->size == oldSize && out->capacity == oldCap,
            "Reserve publication fault leaves guest String header pointing to intact old buffer");
    Require(std::memcmp(out->storage.pointer, initialJson.data(), oldSize) == 0,
            "Reserve publication fault preserves old buffer contents");

    _ZN3sce4Json4FreeEPv_nid_no_patch(out->storage.pointer);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&bigger);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&initial);
    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "terminate reserve fault test");
    Require(ctx.live == 0, "zero leaked allocations in Reserve publication fault test");
}

struct FailOnNthAllocatorContext {
    int failOnCall;
    int callCount;
    long live;
    bool armed;
};

void* APS5_VABI FailOnNthAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<FailOnNthAllocatorContext*>(userData);
    if (ctx->armed) {
        ++ctx->callCount;
        if (ctx->callCount == ctx->failOnCall) return nullptr;
    }
    void* ptr = std::malloc(size);
    if (ptr != nullptr) ++ctx->live;
    return ptr;
}

void APS5_VABI FailOnNthDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<FailOnNthAllocatorContext*>(userData);
    if (pointer != nullptr) --ctx->live;
    std::free(pointer);
}

void* const failOnNthAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&FailOnNthAllocate),
    reinterpret_cast<void*>(&FailOnNthDeallocate),
};

void TestInsertBeforeDeepCopyFaultCleanup() {
    FailOnNthAllocatorContext ctx {0, 0, 0, false};
    MemAllocator failAlloc {failOnNthAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&failAlloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize InsertBefore deep copy OOM test");

    Value src {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&src);
    const char* srcJson = "[{\"a\":1,\"b\":\"01234567890123456789\",\"c\":[1,2]}]";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&src, srcJson, std::strlen(srcJson)) == 0,
            "parse nested array source for InsertBefore OOM test");
    const long srcBaseline = ctx.live;

    int observedFailures = 0;
    for (int failAt = 1; failAt <= 12; ++failAt) {
        Value dst {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&dst);
        _ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch(&dst, TypeArray);
        ctx.failOnCall = failAt;
        ctx.callCount = 0;
        ctx.armed = true;
        bool threw = false;
        try {
            _ZN3sce4Json5Value3setERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch(&dst, _ZNK3sce4Json5Value8getArrayEv_nid_no_patch(&src));
        } catch (int code) {
            Require(code == -1, "InsertBefore deep copy OOM throws allocation failure code");
            threw = true;
            ++observedFailures;
        }
        ctx.armed = false;
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&dst);
        Require(ctx.live == srcBaseline, "InsertBefore deep copy OOM leaks zero allocations");
        if (!threw) break;
    }
    Require(observedFailures >= 5, "InsertBefore deep copy OOM exercised partial copy failures");

    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&src);
    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "terminate InsertBefore OOM test");
    Require(ctx.live == 0, "zero leaked allocations in InsertBefore deep copy OOM test");
}

struct RegionObjectAllocatorContext {
    GuardedRegion* region;
    std::size_t targetSize;
    long live;
    bool returnRegionOnce;
    bool flipOnAllocate;
};

void* APS5_VABI RegionObjectAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<RegionObjectAllocatorContext*>(userData);
    if (ctx->returnRegionOnce && size == ctx->targetSize) {
        ctx->returnRegionOnce = false;
        ++ctx->live;
        return ctx->region->base;
    }
    if (ctx->flipOnAllocate && ctx->region != nullptr) {
        ctx->region->MakeReadOnly();
    }
    void* ptr = std::malloc(size);
    if (ptr != nullptr) ++ctx->live;
    return ptr;
}

void APS5_VABI RegionObjectDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<RegionObjectAllocatorContext*>(userData);
    if (pointer == nullptr) return;
    --ctx->live;
    if (ctx->region != nullptr && pointer == ctx->region->base) return;
    std::free(pointer);
}

void* const regionObjectAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&RegionObjectAllocate),
    reinterpret_cast<void*>(&RegionObjectDeallocate),
};

void TestAssignObjectPublicationFaultCleanup() {
    for (int mode = 0; mode < 2; ++mode) {
        GuardedRegion region;
        const std::size_t targetSize = mode == 0 ? sizeof(Object) : sizeof(TreeNode);
        RegionObjectAllocatorContext ctx {&region, targetSize, 0, false, false};
        MemAllocator objAlloc {regionObjectAllocatorVtable};
        Initializer init {};
        _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
        InitParameter param {&objAlloc, &ctx, 16};
        Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
                "initialize AssignObject publication fault test");

        Value dst {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&dst);
        ctx.returnRegionOnce = true;
        _ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch(&dst, TypeObject);
        Require(!ctx.returnRegionOnce, "destination Object target placed in guarded region");

        Value src {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&src);
        const char* srcJson = "{\"a\":1,\"b\":\"01234567890123456789\",\"c\":3}";
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&src, srcJson, std::strlen(srcJson)) == 0,
                "parse source object for AssignObject publication fault test");

        const long baseline = ctx.live;
        ctx.flipOnAllocate = true;
        RequireGuestFault(
            [&] {
                _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(
                    &dst, _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(&src));
            },
            "_ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch",
            "AssignObject faults when destination header or sentinel becomes read-only");
        ctx.flipOnAllocate = false;
        Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 0,
                "AssignObject publication fault leaves destination count zero before restoring writability");
        region.MakeReadWrite();
        Require(ctx.live == baseline, "AssignObject publication fault reclaims copied subtree with zero leaks");
        Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 0, "AssignObject fault leaves destination empty");

        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&src);
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&dst);
        Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "terminate AssignObject fault test");
        Require(ctx.live == 0, "zero leaked allocations in AssignObject publication fault test");
    }
}

struct DualRegionRollbackAllocatorContext {
    GuardedRegion* headerRegion;
    GuardedRegion* sentinelRegion;
    long live;
    bool returnHeaderOnce;
    bool returnSentinelOnce;
    bool flipHeaderOnAllocate;
    bool flipSentinelOnDeallocate;
    bool sentinelFlippedOnDeallocate;
};

void* APS5_VABI DualRegionRollbackAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<DualRegionRollbackAllocatorContext*>(userData);
    if (ctx->returnHeaderOnce && size == sizeof(Object)) {
        ctx->returnHeaderOnce = false;
        ++ctx->live;
        return ctx->headerRegion->base;
    }
    if (ctx->returnSentinelOnce && size == sizeof(TreeNode)) {
        ctx->returnSentinelOnce = false;
        ++ctx->live;
        return ctx->sentinelRegion->base;
    }
    if (ctx->flipHeaderOnAllocate && ctx->headerRegion != nullptr) {
        ctx->headerRegion->MakeReadOnly();
    }
    void* ptr = std::malloc(size);
    if (ptr != nullptr) ++ctx->live;
    return ptr;
}

void APS5_VABI DualRegionRollbackDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<DualRegionRollbackAllocatorContext*>(userData);
    if (pointer == nullptr) return;
    if (ctx->flipSentinelOnDeallocate && ctx->sentinelRegion != nullptr) {
        ctx->sentinelRegion->MakeReadOnly();
        ctx->sentinelFlippedOnDeallocate = true;
    }
    --ctx->live;
    if (ctx->headerRegion != nullptr && pointer == ctx->headerRegion->base) return;
    if (ctx->sentinelRegion != nullptr && pointer == ctx->sentinelRegion->base) return;
    std::free(pointer);
}

void* const dualRegionRollbackAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&DualRegionRollbackAllocate),
    reinterpret_cast<void*>(&DualRegionRollbackDeallocate),
};

void TestAssignObjectRollbackSentinelReadOnly() {
    GuardedRegion headerRegion;
    GuardedRegion sentinelRegion;
    DualRegionRollbackAllocatorContext ctx {&headerRegion, &sentinelRegion, 0, false, false, false, false, false};
    MemAllocator alloc {dualRegionRollbackAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&alloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize AssignObject rollback sentinel read-only test");

    Value dst {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&dst);
    ctx.returnHeaderOnce = true;
    ctx.returnSentinelOnce = true;
    _ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch(&dst, TypeObject);
    Require(!ctx.returnHeaderOnce && !ctx.returnSentinelOnce,
            "destination Object header and sentinel placed in separate guarded regions");

    Value src {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&src);
    const char* srcJson = "{\"a\":1,\"b\":\"01234567890123456789\",\"c\":3}";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&src, srcJson, std::strlen(srcJson)) == 0,
            "parse source object for AssignObject rollback sentinel read-only test");

    const long baseline = ctx.live;
    ctx.flipHeaderOnAllocate = true;
    ctx.flipSentinelOnDeallocate = true;
    RequireGuestFault(
        [&] {
            _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(
                &dst, _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(&src));
        },
        "_ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch",
        "AssignObject faults on header write while deallocator makes sentinel read-only during rollback");
    ctx.flipHeaderOnAllocate = false;
    ctx.flipSentinelOnDeallocate = false;
    Require(ctx.sentinelFlippedOnDeallocate, "rollback deallocator made sentinel read-only");
    Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 0,
            "AssignObject rollback leaves destination count zero before restoring writability");

    headerRegion.MakeReadWrite();
    sentinelRegion.MakeReadWrite();
    Require(ctx.live == baseline, "AssignObject rollback reclaims copied subtree after detaching sentinel");
    Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 0, "AssignObject rollback leaves destination empty");
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "a")) == TypeNull,
            "AssignObject rollback leaves no dangling links for lookup");

    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&src);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&dst);
    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0,
            "terminate AssignObject rollback sentinel read-only test");
    Require(ctx.live == 0, "zero leaked allocations in AssignObject rollback sentinel read-only test");
}

struct MutatingBufferAllocatorContext {
    char* target;
    bool mutated;
    long live;
};

void* APS5_VABI MutatingBufferAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<MutatingBufferAllocatorContext*>(userData);
    if (!ctx->mutated && ctx->target != nullptr) {
        ctx->target[0] = '2';
        ctx->target[1] = '2';
        ctx->target[2] = '2';
        ctx->mutated = true;
    }
    void* ptr = std::malloc(size);
    if (ptr != nullptr) ++ctx->live;
    return ptr;
}

void APS5_VABI MutatingBufferDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<MutatingBufferAllocatorContext*>(userData);
    if (pointer != nullptr) --ctx->live;
    std::free(pointer);
}

void* const mutatingBufferAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&MutatingBufferAllocate),
    reinterpret_cast<void*>(&MutatingBufferDeallocate),
};

void TestBufferParseMutatedByAllocator() {
    std::string json = "{\"a\":\"hello\",\"b\":111}";
    const std::size_t pos = json.find("111");
    Require(pos != std::string::npos, "locate target digits in mutable buffer");
    MutatingBufferAllocatorContext ctx {nullptr, false, 0};
    MemAllocator mutAlloc {mutatingBufferAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&mutAlloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize buffer mutation test");
    Require(!ctx.mutated, "initialize did not mutate buffer before parse");
    ctx.target = json.data() + pos;

    Value val {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&val);
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&val, json.data(), json.size()) == 0,
            "parse mutable buffer across allocator callback");
    Require(ctx.mutated, "allocator callback mutated unconsumed buffer bytes");
    const Value* bVal = _ZNK3sce4Json5ValueixEPKc_nid_no_patch(&val, "b");
    Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(bVal) == TypeUInteger, "mutated field has TypeUInteger");
    Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(bVal) == 222,
            "buffer parse observes bytes mutated synchronously by allocator callback");

    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&val);
    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "terminate buffer mutation test");
    Require(ctx.live == 0, "zero leaked allocations in buffer mutation test");
}

void TestParseRealOpposingExponents() {
    const long baseline = liveAllocations;

    {
        std::string doc = "0." + std::string(1000005, '0') + "125e+1000004";
        Value val {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&val);
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&val, doc.data(), doc.size()) == 0,
                "parse tiny fractional real with large positive canceling exponent");
        Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&val) == TypeReal, "opposing fractional real has TypeReal");
        Require(*_ZNK3sce4Json5Value7getRealEv_nid_no_patch(&val) == 0.0125,
                "opposing fractional real cancels exponents exactly to 0.0125");
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&val);
    }

    {
        std::string doc = "125" + std::string(1000005, '0') + "e-1000006";
        Value val {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&val);
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&val, doc.data(), doc.size()) == 0,
                "parse huge integer real with large negative canceling exponent");
        Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&val) == TypeReal, "opposing integer real has TypeReal");
        Require(*_ZNK3sce4Json5Value7getRealEv_nid_no_patch(&val) == 12.5,
                "opposing integer real cancels exponents exactly to 12.5");
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&val);
    }

    {
        std::string doc = "-0." + std::string(600, '0') + "5e+600";
        Value val {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&val);
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&val, doc.data(), doc.size()) == 0,
                "parse negative real with >512 zeros and canceling exponent");
        Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&val) == TypeReal, "negative opposing real has TypeReal");
        Require(*_ZNK3sce4Json5Value7getRealEv_nid_no_patch(&val) == -0.5,
                "negative opposing real cancels exponents exactly to -0.5");
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&val);
    }

    Require(liveAllocations == baseline, "ParseReal opposing exponents test leaks no memory");
}

struct CopySubtreeFaultAllocatorContext {
    GuardedRegion* region;
    long live;
    bool armed;
    std::size_t treeNodeAllocs;
    std::size_t flipAtTreeNodeAlloc;
    bool flipped;
};

void* APS5_VABI CopySubtreeFaultAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<CopySubtreeFaultAllocatorContext*>(userData);
    if (ctx->armed && size == sizeof(TreeNode)) {
        ++ctx->treeNodeAllocs;
        if (ctx->treeNodeAllocs == 1) {
            ++ctx->live;
            return ctx->region->base;
        }
        if (ctx->treeNodeAllocs == ctx->flipAtTreeNodeAlloc && !ctx->flipped) {
            ctx->region->MakeReadOnly();
            ctx->flipped = true;
        }
    }
    void* ptr = std::malloc(size);
    if (ptr != nullptr) ++ctx->live;
    return ptr;
}

void APS5_VABI CopySubtreeFaultDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<CopySubtreeFaultAllocatorContext*>(userData);
    if (pointer == nullptr) return;
    --ctx->live;
    if (ctx->region != nullptr && pointer == ctx->region->base) return;
    std::free(pointer);
}

void* const copySubtreeFaultAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&CopySubtreeFaultAllocate),
    reinterpret_cast<void*>(&CopySubtreeFaultDeallocate),
};

void TestCopySubtreeUnwritableNodeFaultCleanup() {
    GuardedRegion region;
    CopySubtreeFaultAllocatorContext ctx {&region, 0, false, 0, 0, false};
    MemAllocator alloc {copySubtreeFaultAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&alloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize CopySubtree unwritable node fault test");

    Value src {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&src);
    const char* srcJson =
        "{\"a_01234567890123456789\":\"left_01234567890123456789\","
        "\"m_01234567890123456789\":\"root_01234567890123456789\","
        "\"z_01234567890123456789\":\"right_01234567890123456789\"}";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&src, srcJson, std::strlen(srcJson)) == 0,
            "parse 3-key source object for CopySubtree fault test");

    Value dst {};
    _ZN3sce4Json5ValueC1ENS0_9ValueTypeE_nid_no_patch(&dst, TypeObject);
    const long baseline = ctx.live;

    for (std::size_t flipAt : {std::size_t {2}, std::size_t {3}}) {
        region.MakeReadWrite();
        ctx.armed = true;
        ctx.treeNodeAllocs = 0;
        ctx.flipAtTreeNodeAlloc = flipAt;
        ctx.flipped = false;
        RequireGuestFault(
            [&] {
                _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(
                    &dst, _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(&src));
            },
            "_ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch",
            "CopySubtree faults when parent node becomes read-only before child publication");
        ctx.armed = false;
        Require(ctx.flipped, "CopySubtree fault test flipped parent node read-only");
        region.MakeReadWrite();
        Require(ctx.live == baseline, "CopySubtree unwritable-node fault reclaims children, key, value, and node");
        Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 0, "CopySubtree fault leaves destination empty");
    }

    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&dst);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&src);
    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "terminate CopySubtree fault test");
    Require(ctx.live == 0, "zero leaked allocations in CopySubtree fault test");
}

struct CallbackMutatingAllocatorContext {
    Value* target;
    const Value* source;
    bool armed;
    bool triggered;
    bool appendArray;
    long live;
};

void* APS5_VABI CallbackMutatingAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<CallbackMutatingAllocatorContext*>(userData);
    void* ptr = std::malloc(size);
    if (ptr != nullptr) ++ctx->live;
    return ptr;
}

void APS5_VABI CallbackMutatingDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<CallbackMutatingAllocatorContext*>(userData);
    if (pointer != nullptr) {
        --ctx->live;
        std::free(pointer);
    }
    if (!ctx->armed || ctx->triggered) return;
    ctx->triggered = true;
    ctx->armed = false;
    if (ctx->appendArray) {
        _ZN3sce4Json5Value3setERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch(
            ctx->target, _ZNK3sce4Json5Value8getArrayEv_nid_no_patch(ctx->source));
    } else {
        _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(
            ctx->target, _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(ctx->source));
    }
}

void* const callbackMutatingAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&CallbackMutatingAllocate),
    reinterpret_cast<void*>(&CallbackMutatingDeallocate),
};

void TestEraseLiveArrayCount() {
    CallbackMutatingAllocatorContext ctx {nullptr, nullptr, false, false, true, 0};
    MemAllocator alloc {callbackMutatingAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&alloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize Erase live array count test");

    Value dst {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&dst);
    const char* dstJson = "[10,20]";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&dst, dstJson, std::strlen(dstJson)) == 0,
            "parse dst array");

    Value src {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&src);
    const char* srcJson = "[1]";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&src, srcJson, std::strlen(srcJson)) == 0,
            "parse src array");

    Value grown {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&grown);
    const char* grownJson = "[1,99]";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&grown, grownJson, std::strlen(grownJson)) == 0,
            "parse grown array");

    ctx.target = &dst;
    ctx.source = &grown;
    ctx.armed = true;
    _ZN3sce4Json5Value3setERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch(
        &dst, _ZNK3sce4Json5Value8getArrayEv_nid_no_patch(&src));
    Require(ctx.triggered, "Erase dealloc callback fired and appended to array");
    Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 2,
            "Erase preserves live array count after dealloc callback append");
    Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEm_nid_no_patch(&dst, 0)) == 1,
            "Erase array element 0 preserved");
    Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEm_nid_no_patch(&dst, 1)) == 99,
            "Erase array callback-appended element 1 preserved");

    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&grown);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&src);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&dst);
    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "terminate Erase live array count test");
    Require(ctx.live == 0, "zero leaked allocations in Erase live array count test");
}

void TestAssignObjectLiveSourceCount() {
    CallbackMutatingAllocatorContext ctx {nullptr, nullptr, false, false, false, 0};
    MemAllocator alloc {callbackMutatingAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&alloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize AssignObject live source count test");

    Value dst {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&dst);
    const char* dstJson = "{\"old\":1}";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&dst, dstJson, std::strlen(dstJson)) == 0,
            "parse dst object");

    Value src {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&src);
    const char* srcJson = "{\"a\":1}";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&src, srcJson, std::strlen(srcJson)) == 0,
            "parse src object");

    Value grown {};
    _ZN3sce4Json5ValueC1Ev_nid_no_patch(&grown);
    const char* grownJson = "{\"a\":1,\"b\":2}";
    Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&grown, grownJson, std::strlen(grownJson)) == 0,
            "parse grown object");

    ctx.target = &src;
    ctx.source = &grown;
    ctx.armed = true;
    _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(
        &dst, _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(&src));
    Require(ctx.triggered, "AssignObject dealloc callback mutated source object");
    Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 2,
            "AssignObject records live source count after destination deallocation");
    Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "a")) == 1,
            "AssignObject copied original key");
    Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "b")) == 2,
            "AssignObject copied callback-added key");

    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&grown);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&src);
    _ZN3sce4Json5ValueD1Ev_nid_no_patch(&dst);
    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0, "terminate AssignObject live source count test");
    Require(ctx.live == 0, "zero leaked allocations in AssignObject live source count test");
}

struct MidCopyObjectMutatorContext {
    Value* sourceValue;
    const char* payload;
    bool armed;
    bool continuous;
    bool inCallback;
    std::size_t mutationCount;
    long live;
};

void* APS5_VABI MidCopyObjectMutatorAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<MidCopyObjectMutatorContext*>(userData);
    if (!ctx->inCallback && (ctx->armed || ctx->continuous)) {
        ctx->inCallback = true;
        ctx->armed = false;
        char generated[64]{};
        const char* payload = ctx->payload;
        if (ctx->continuous) {
            std::snprintf(generated, sizeof(generated), "\"k%zu\":%zu}", ctx->mutationCount, ctx->mutationCount + 10);
            payload = generated;
        }
        ++ctx->mutationCount;
        ReplacementStreamContext streamCtx {payload, 0, 0};
        InputStream stream {ReplacementRead, &streamCtx, -1, 0, false};
        const bool ok = _ZN3sce4Json6Parser11parseObjectERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(
            ctx->sourceValue, &stream, nullptr);
        ctx->inCallback = false;
        Require(ok, "mid-copy allocator callback inserts extra key into source object");
    }
    void* ptr = std::malloc(size);
    if (ptr != nullptr) ++ctx->live;
    return ptr;
}

void APS5_VABI MidCopyObjectMutatorDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<MidCopyObjectMutatorContext*>(userData);
    if (pointer != nullptr) {
        --ctx->live;
        std::free(pointer);
    }
}

void* const midCopyObjectMutatorAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&MidCopyObjectMutatorAllocate),
    reinterpret_cast<void*>(&MidCopyObjectMutatorDeallocate),
};

void TestAssignObjectMidCopySourceMutation() {
    MidCopyObjectMutatorContext ctx {nullptr, nullptr, false, false, false, 0, 0};
    MemAllocator alloc {midCopyObjectMutatorAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&alloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize AssignObject mid-copy source mutation test");

    {
        Value dst {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&dst);
        const char* dstJson = "{}";
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&dst, dstJson, std::strlen(dstJson)) == 0,
                "parse empty dst object for child-subtree rotation");

        Value src {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&src);
        const char* srcJson = "{\"a\":1,\"b\":2,\"d\":4,\"e\":5}";
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&src, srcJson, std::strlen(srcJson)) == 0,
                "parse 4-key src object for child-subtree rotation");

        ctx.sourceValue = &src;
        ctx.payload = "\"f\":6}";
        ctx.continuous = false;
        ctx.mutationCount = 0;
        ctx.armed = true;
        _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(
            &dst, _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(&src));
        Require(ctx.mutationCount == 1, "AssignObject child-subtree rotation callback fired");
        Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&src) == 5,
                "source object grew to 5 keys during child-subtree rotation");
        Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 5,
                "AssignObject preserved all members across child-subtree rotation");
        Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "a")) == 1,
                "AssignObject preserved key a");
        Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "b")) == 2,
                "AssignObject preserved key b");
        Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "d")) == 4,
                "AssignObject preserved key d");
        Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "e")) == 5,
                "AssignObject did not drop pre-existing rotated key e");
        Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "f")) == 6,
                "AssignObject copied inserted key f");

        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&src);
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&dst);
    }

    {
        Value dst {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&dst);
        const char* dstJson = "{}";
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&dst, dstJson, std::strlen(dstJson)) == 0,
                "parse empty dst object for root rotation");

        Value src {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&src);
        const char* srcJson = "{\"b\":2,\"c\":3}";
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&src, srcJson, std::strlen(srcJson)) == 0,
                "parse 2-key src object for root rotation");

        ctx.sourceValue = &src;
        ctx.payload = "\"d\":4}";
        ctx.continuous = false;
        ctx.mutationCount = 0;
        ctx.armed = true;
        _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(
            &dst, _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(&src));
        Require(ctx.mutationCount == 1, "AssignObject root rotation callback fired");
        Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&src) == 3,
                "source object grew to 3 keys during root rotation");
        Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 3,
                "AssignObject preserved all members across root rotation");
        Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "b")) == 2,
                "AssignObject preserved key b");
        Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "c")) == 3,
                "AssignObject did not drop pre-existing rotated key c");
        Require(*_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "d")) == 4,
                "AssignObject copied inserted key d");

        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&src);
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&dst);
    }

    {
        Value dst {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&dst);
        const char* dstJson = "{}";
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&dst, dstJson, std::strlen(dstJson)) == 0,
                "parse empty dst object for persistent mutation");

        Value src {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&src);
        const char* srcJson = "{\"b\":2,\"c\":3}";
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&src, srcJson, std::strlen(srcJson)) == 0,
                "parse 2-key src object for persistent mutation");

        ctx.sourceValue = &src;
        ctx.payload = nullptr;
        ctx.armed = false;
        ctx.mutationCount = 0;
        ctx.continuous = true;
        bool threw = false;
        try {
            _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(
                &dst, _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(&src));
        } catch (const std::runtime_error&) {
            threw = true;
        }
        ctx.continuous = false;
        Require(threw, "AssignObject fails cleanly when source mutates on every retry");
        Require(ctx.mutationCount >= 4, "AssignObject ran bounded retries on persistent source mutation");
        Require(_ZNK3sce4Json5Value5countEv_nid_no_patch(&dst) == 0,
                "AssignObject persistent mutation failure leaves destination empty");
        Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(_ZNK3sce4Json5ValueixEPKc_nid_no_patch(&dst, "b")) == TypeNull,
                "AssignObject persistent mutation failure publishes no partial keys");

        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&src);
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&dst);
    }

    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0,
            "terminate AssignObject mid-copy source mutation test");
    Require(ctx.live == 0, "zero leaked allocations in AssignObject mid-copy source mutation test");
}

struct ConstructHeaderFaultAllocatorContext {
    GuardedRegion* region;
    std::size_t headerSize;
    std::size_t sentinelSize;
    bool returnRegionOnce;
    bool flipOnSentinel;
    bool flipped;
    long live;
};

void* APS5_VABI ConstructHeaderFaultAllocate(MemAllocator*, std::size_t size, void* userData) {
    auto* ctx = static_cast<ConstructHeaderFaultAllocatorContext*>(userData);
    if (ctx->returnRegionOnce && size == ctx->headerSize) {
        ctx->returnRegionOnce = false;
        ++ctx->live;
        return ctx->region->base;
    }
    if (ctx->flipOnSentinel && size == ctx->sentinelSize && !ctx->flipped) {
        ctx->region->MakeReadOnly();
        ctx->flipped = true;
    }
    void* ptr = std::malloc(size);
    if (ptr != nullptr) ++ctx->live;
    return ptr;
}

void APS5_VABI ConstructHeaderFaultDeallocate(MemAllocator*, void* pointer, void* userData) {
    auto* ctx = static_cast<ConstructHeaderFaultAllocatorContext*>(userData);
    if (pointer == nullptr) return;
    --ctx->live;
    if (ctx->region != nullptr && pointer == ctx->region->base) return;
    std::free(pointer);
}

void* const constructHeaderFaultAllocatorVtable[] = {
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&ConstructHeaderFaultAllocate),
    reinterpret_cast<void*>(&ConstructHeaderFaultDeallocate),
};

void TestConstructArrayAndObjectFinalWriteFaultCleanup() {
    GuardedRegion region;
    ConstructHeaderFaultAllocatorContext ctx {&region, 0, 0, false, false, false, 0};
    MemAllocator alloc {constructHeaderFaultAllocatorVtable};
    Initializer init {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&init);
    InitParameter param {&alloc, &ctx, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&init, &param) == 0,
            "initialize ConstructArray/ConstructObject final write fault test");

    {
        Value val {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&val);
        region.MakeReadWrite();
        ctx.headerSize = sizeof(Array);
        ctx.sentinelSize = sizeof(ListNode);
        ctx.returnRegionOnce = true;
        ctx.flipOnSentinel = true;
        ctx.flipped = false;
        const long baseline = ctx.live;
        RequireGuestFault(
            [&] { _ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch(&val, TypeArray); },
            "_ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch",
            "ConstructArray faults when array header becomes read-only before sentinel transfer");
        Require(ctx.flipped, "ConstructArray test flipped header read-only during sentinel allocation");
        region.MakeReadWrite();
        Require(ctx.live == baseline, "ConstructArray final header write fault releases unpublished sentinel");
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&val);
    }

    {
        Value val {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&val);
        region.MakeReadWrite();
        ctx.headerSize = sizeof(Object);
        ctx.sentinelSize = sizeof(TreeNode);
        ctx.returnRegionOnce = true;
        ctx.flipOnSentinel = true;
        ctx.flipped = false;
        const long baseline = ctx.live;
        RequireGuestFault(
            [&] { _ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch(&val, TypeObject); },
            "_ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch",
            "ConstructObject faults when object header becomes read-only before sentinel transfer");
        Require(ctx.flipped, "ConstructObject test flipped header read-only during sentinel allocation");
        region.MakeReadWrite();
        Require(ctx.live == baseline, "ConstructObject final header write fault releases unpublished sentinel");
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&val);
    }

    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&init) == 0,
            "terminate ConstructArray/ConstructObject final write fault test");
    Require(ctx.live == 0, "zero leaked allocations in ConstructArray/ConstructObject final write fault test");
}

struct HandoffStageContext {
    InputStream* stream;
    const char* text;
    std::size_t index;
    int calls;
    ParserReadCallback nextRead;
    void* nextContext;
};

int APS5_VABI HandoffStageRead(char& character, void* context) {
    auto* ctx = static_cast<HandoffStageContext*>(context);
    ++ctx->calls;
    if (ctx->text[ctx->index] == '\0') {
        character = '\0';
        return 0;
    }
    character = ctx->text[ctx->index++];
    if (ctx->text[ctx->index] == '\0') {
        ctx->stream->read = ctx->nextRead;
        ctx->stream->context = ctx->nextContext;
    }
    return 0;
}

void TestCallbackHandoffAndLargeTree() {
    const long baseline = liveAllocations;

    {
        InputStream stream {HandoffStageRead, nullptr, -1, 0, false};
        HandoffStageContext stage3 {&stream, ",3]}", 0, 0, nullptr, nullptr};
        HandoffStageContext stage2 {&stream, "\"b\":[2", 0, 0, HandoffStageRead, &stage3};
        HandoffStageContext stage1 {&stream, "{\"a\":1,", 0, 0, HandoffStageRead, &stage2};
        stream.context = &stage1;

        Value parsed {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&parsed);
        Require(_ZN3sce4Json6Parser10parseValueERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(&parsed, &stream, nullptr),
                "parseValue with multi-stage mid-parse callback handoff succeeds");
        Require(stage1.calls == 7 && stage2.calls == 6 && stage3.calls == 4,
                "each handoff stage served its exact segment");
        Require(stream.read == nullptr && stream.context == nullptr,
                "final callback swap preserved on guest InputStream");
        Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(&parsed) == TypeObject &&
                    _ZNK3sce4Json5Value5countEv_nid_no_patch(&parsed) == 2,
                "multi-stage handoff produced expected object");
        const Value* aVal = _ZNK3sce4Json5ValueixEPKc_nid_no_patch(&parsed, "a");
        const Value* bVal = _ZNK3sce4Json5ValueixEPKc_nid_no_patch(&parsed, "b");
        Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(aVal) == TypeUInteger &&
                    *_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(aVal) == 1,
                "stage 1 key/value parsed");
        Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(bVal) == TypeArray &&
                    _ZNK3sce4Json5Value5countEv_nid_no_patch(bVal) == 2 &&
                    *_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEm_nid_no_patch(bVal, 0)) == 2 &&
                    *_ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(_ZNK3sce4Json5ValueixEm_nid_no_patch(bVal, 1)) == 3,
                "stage 2 and stage 3 array elements parsed");
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&parsed);
    }

    {
        InputStream stream {HandoffStageRead, nullptr, -1, 0, false};
        HandoffStageContext stage1 {&stream, "[1,", 0, 0, nullptr, nullptr};
        stream.context = &stage1;
        Value parsed {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&parsed);
        RequireGuestFault(
            [&] { _ZN3sce4Json6Parser10parseValueERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(&parsed, &stream, nullptr); },
            "_ZN3sce4Json6Parser10parseValueERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch",
            "parseValue faults cleanly when callback swaps read pointer to nullptr mid-parse");
        Require(stage1.calls == 3 && stream.read == nullptr,
                "mid-parse swap to nullptr observed before next refill fault");
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&parsed);
    }

    {
        std::string payload = "{\"items\":[";
        for (int i = 0; i < 200; ++i) {
            if (i != 0) payload.push_back(',');
            payload.append("{\"id\":");
            payload.append(std::to_string(i));
            payload.append(",\"name\":\"entry_");
            payload.append(std::to_string(i));
            payload.append("\"}");
        }
        payload.append("]}");

        Value doc {};
        _ZN3sce4Json5ValueC1Ev_nid_no_patch(&doc);
        Require(_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(&doc, payload.data(), payload.size()) == 0,
                "parse 200-object array document");

        Value copy {};
        _ZN3sce4Json5ValueC1ERKS1__nid_no_patch(&copy, &doc);
        const Value* items = _ZNK3sce4Json5ValueixEPKc_nid_no_patch(&copy, "items");
        Require(_ZNK3sce4Json5Value7getTypeEv_nid_no_patch(items) == TypeArray &&
                    _ZNK3sce4Json5Value5countEv_nid_no_patch(items) == 200,
                "copied document has 200 items");

        String serialized = MakeInlineString("");
        Require(_ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(&copy, &serialized) == 0,
                "serialize 200-object array document");
        const char* outData = serialized.capacity > 15 ? serialized.storage.pointer : serialized.storage.buffer;
        Require(std::string(outData, serialized.size) == payload,
                "serialized 200-object array document matches input");
        if (serialized.capacity > 15) _ZN3sce4Json4FreeEPv_nid_no_patch(serialized.storage.pointer);
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&copy);
        _ZN3sce4Json5ValueD1Ev_nid_no_patch(&doc);
    }

    Require(liveAllocations == baseline, "callback handoff and large tree tests leak no memory");
}

}

int main() {
    TestInitializerFaults();
    TestBudgetCappedAllocator();
    TestSetTypeFinalWriteFaultCleanup();
    TestReservePublicationFaultCleanup();
    TestInsertBeforeDeepCopyFaultCleanup();
    TestAssignObjectPublicationFaultCleanup();
    TestAssignObjectRollbackSentinelReadOnly();
    TestCopySubtreeUnwritableNodeFaultCleanup();
    TestEraseLiveArrayCount();
    TestAssignObjectLiveSourceCount();
    TestAssignObjectMidCopySourceMutation();
    TestConstructArrayAndObjectFinalWriteFaultCleanup();
    TestBufferParseMutatedByAllocator();

    Initializer initializer {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&initializer);
    InitParameter parameter {&allocator, &liveAllocations, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&initializer, &parameter) == 0, "initialize");

    TestRootParamFaults();
    TestValueFaults();
    TestParserFaults();
    TestStreamCallbackMutationAndLargeStrings();
    TestLiveInputStreamProgress();
    TestParseRealOpposingExponents();
    TestCallbackHandoffAndLargeTree();

    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&initializer) == 0, "terminate");
    Require(liveAllocations == 0, "zero leaked allocations at exit");
    return 0;
}
