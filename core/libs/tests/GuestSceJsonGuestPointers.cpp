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
    Require(liveAllocations == baseline, "stream mutation and large string tests leak no memory");
}

}

int main() {
    TestInitializerFaults();

    Initializer initializer {};
    _ZN3sce4Json11InitializerC1Ev_nid_no_patch(&initializer);
    InitParameter parameter {&allocator, &liveAllocations, 16};
    Require(_ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(&initializer, &parameter) == 0, "initialize");

    TestRootParamFaults();
    TestValueFaults();
    TestParserFaults();
    TestStreamCallbackMutationAndLargeStrings();

    Require(_ZN3sce4Json11Initializer9terminateEv_nid_no_patch(&initializer) == 0, "terminate");
    Require(liveAllocations == 0, "zero leaked allocations at exit");
    return 0;
}
