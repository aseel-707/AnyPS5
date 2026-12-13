#include "prx/libSceNpUniversalDataSystem/include/Api.hpp"
#include "prx/libSceNpUniversalDataSystem/src/NpUniversalDataSystem.hpp"
#include "SceTypes.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr int kInvalidArgument = static_cast<int>(0x80553102u);
constexpr int kInvalidName = static_cast<int>(0x8055310Du);
constexpr int kInvalidKey = static_cast<int>(0x80553114u);
constexpr int kNullValue = static_cast<int>(0x80553115u);
constexpr int kNullObject = static_cast<int>(0x80553119u);

void Require(bool condition, int line) {
    if (condition) return;
    std::fprintf(stderr, "UDS guest pointer check failed at line %d\n", line);
    std::abort();
}

#define CHECK(condition) Require((condition), __LINE__)

std::size_t PageBytes() {
#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return static_cast<std::size_t>(info.dwPageSize);
#else
    const long size = ::sysconf(_SC_PAGESIZE);
    return size > 0 ? static_cast<std::size_t>(size) : std::size_t{4096};
#endif
}

struct GuardedRegion {
    std::uint8_t* base = nullptr;
    std::size_t pageSize = 0;

    GuardedRegion() : pageSize(PageBytes()) {
#ifdef _WIN32
        base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, pageSize * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        CHECK(base != nullptr);
        DWORD oldProtect = 0;
        CHECK(VirtualProtect(base + pageSize, pageSize, PAGE_NOACCESS, &oldProtect) != 0);
#else
        void* mapped = ::mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        CHECK(mapped != MAP_FAILED);
        base = static_cast<std::uint8_t*>(mapped);
        CHECK(::mprotect(base + pageSize, pageSize, PROT_NONE) == 0);
#endif
    }

    ~GuardedRegion() {
        if (base == nullptr) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        ::munmap(base, pageSize * 2);
#endif
    }

    GuardedRegion(const GuardedRegion&) = delete;
    GuardedRegion& operator=(const GuardedRegion&) = delete;

    std::uint8_t* NearBoundary(std::size_t bytesBeforeGuard) const {
        return base + pageSize - bytesBeforeGuard;
    }
};

struct ReadOnlyPage {
    std::uint8_t* base = nullptr;
    std::size_t pageSize = 0;

    ReadOnlyPage() : pageSize(PageBytes()) {
#ifdef _WIN32
        base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, pageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        CHECK(base != nullptr);
        std::memset(base, 0xA5, pageSize);
        DWORD oldProtect = 0;
        CHECK(VirtualProtect(base, pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
        void* mapped = ::mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        CHECK(mapped != MAP_FAILED);
        base = static_cast<std::uint8_t*>(mapped);
        std::memset(base, 0xA5, pageSize);
        CHECK(::mprotect(base, pageSize, PROT_READ) == 0);
#endif
    }

    ~ReadOnlyPage() {
        if (base == nullptr) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        ::munmap(base, pageSize);
#endif
    }

    ReadOnlyPage(const ReadOnlyPage&) = delete;
    ReadOnlyPage& operator=(const ReadOnlyPage&) = delete;
};

template <typename Call>
bool FaultsWithErrnoPreserved(Call&& call) {
    errno = EBUSY;
    try {
        call();
    } catch (const std::runtime_error& error) {
        return errno == EBUSY &&
               std::strstr(error.what(), "called with an input the console module faults on") != nullptr;
    }
    return false;
}

void TestPublicEventAndPropertyFaults(const GuardedRegion& guarded, const ReadOnlyPage& readOnly) {
    const NpUniversalDataSystemInitParam init{sizeof(NpUniversalDataSystemInitParam), 0x10000};
    CHECK(sceNpUniversalDataSystemInitialize(&init) == 0);

    auto* unmappedStr = reinterpret_cast<const char*>(std::uintptr_t{0x10});
    auto* unmappedPtr = reinterpret_cast<const void*>(std::uintptr_t{0x10});
    std::uint8_t* boundary = guarded.NearBoundary(4);
    boundary[0] = 'a';
    boundary[1] = 'b';
    boundary[2] = 'c';
    boundary[3] = 'd';
    const auto* crossingStr = reinterpret_cast<const char*>(boundary);

    NpUniversalDataSystemEventPropertyArray* array = nullptr;
    CHECK(sceNpUniversalDataSystemCreateEventPropertyArray(&array) == 0 && array != nullptr);
    NpUniversalDataSystemEventPropertyObject* object = nullptr;
    CHECK(sceNpUniversalDataSystemCreateEventPropertyObject(&object) == 0 && object != nullptr);

    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyArraySetString(array, unmappedStr); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyArraySetString(array, crossingStr); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyArraySetBinary(array, unmappedPtr, 16); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyArraySetBinary(array, boundary, 16); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyArraySetBinary(array, boundary, std::size_t{1} << 40); }));
    CHECK(array->values.empty());

    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyObjectSetInt32(object, unmappedStr, 1); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyObjectSetInt32(object, crossingStr, 1); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyObjectSetString(object, unmappedStr, "v"); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyObjectSetString(object, crossingStr, "v"); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyObjectSetString(object, "k", unmappedStr); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyObjectSetString(object, "k", crossingStr); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyObjectSetBinary(object, "k", unmappedPtr, 8); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyObjectSetBinary(object, "k", boundary, 16); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemEventPropertyObjectSetBinary(object, "k", boundary, std::size_t{1} << 40); }));
    CHECK(object->properties.empty());

    const std::string longValue(600, 'z');
    CHECK(sceNpUniversalDataSystemEventPropertyArraySetString(array, longValue.c_str()) == 0);
    CHECK(sceNpUniversalDataSystemEventPropertyObjectSetString(object, "long", longValue.c_str()) == 0);
    CHECK(array->values.size() == 1 && object->properties.size() == 1);

    CHECK(sceNpUniversalDataSystemEventPropertyObjectSetInt32(object, nullptr, 1) == kInvalidKey);
    CHECK(sceNpUniversalDataSystemEventPropertyObjectSetString(object, "k", nullptr) == kNullValue);
    CHECK(sceNpUniversalDataSystemEventPropertyArraySetString(array, nullptr) == kNullValue);
    CHECK(sceNpUniversalDataSystemEventPropertyArraySetBinary(array, nullptr, 0) == kNullValue);

    auto* forgedProp = reinterpret_cast<const NpUniversalDataSystemEventPropertyObject*>(std::uintptr_t{0x10});
    NpUniversalDataSystemEvent* event = nullptr;
    CHECK(sceNpUniversalDataSystemCreateEvent("E", forgedProp, &event, nullptr) == kNullObject);
    CHECK(event == nullptr);

    auto* sentinel = reinterpret_cast<NpUniversalDataSystemEvent*>(std::uintptr_t{0x1234});
    event = sentinel;
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemCreateEvent(
              "E",
              object,
              &event,
              reinterpret_cast<NpUniversalDataSystemEventPropertyObject**>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY && event == sentinel);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemCreateEvent(
              "E",
              nullptr,
              reinterpret_cast<NpUniversalDataSystemEvent**>(readOnly.base),
              nullptr) == kInvalidArgument);
    CHECK(errno == EBUSY);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemCreateEvent(
              "E",
              nullptr,
              reinterpret_cast<NpUniversalDataSystemEvent**>(guarded.NearBoundary(4)),
              nullptr) == kInvalidArgument);
    CHECK(errno == EBUSY);

    event = nullptr;
    CHECK(sceNpUniversalDataSystemCreateEvent("E", object, &event, nullptr) == 0 && event != nullptr);

    char outBuf[16]{};
    std::memset(outBuf, 'x', sizeof(outBuf));
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemEventToString(
              event,
              outBuf,
              sizeof(outBuf),
              reinterpret_cast<std::size_t*>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    for (const char ch : outBuf) CHECK(ch == 'x');

    std::uint8_t* strBoundary = guarded.NearBoundary(2);
    strBoundary[0] = 'q';
    strBoundary[1] = 'r';
    std::size_t outLen = 0x99;
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemEventToString(
              event,
              reinterpret_cast<char*>(strBoundary),
              8,
              &outLen) == kInvalidArgument);
    CHECK(errno == EBUSY && strBoundary[0] == 'q' && strBoundary[1] == 'r' && outLen == 0x99);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemEventToString(
              event,
              reinterpret_cast<char*>(readOnly.base),
              8,
              &outLen) == kInvalidArgument);
    CHECK(errno == EBUSY && outLen == 0x99);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemEventEstimateSize(event, reinterpret_cast<std::size_t*>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemCreateEventPropertyArray(
              reinterpret_cast<NpUniversalDataSystemEventPropertyArray**>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemCreateEventPropertyArray(
              reinterpret_cast<NpUniversalDataSystemEventPropertyArray**>(guarded.NearBoundary(4))) == kInvalidArgument);
    CHECK(errno == EBUSY);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemCreateEventPropertyObject(
              reinterpret_cast<NpUniversalDataSystemEventPropertyObject**>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemCreateEventPropertyObject(
              reinterpret_cast<NpUniversalDataSystemEventPropertyObject**>(guarded.NearBoundary(4))) == kInvalidArgument);
    CHECK(errno == EBUSY);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemEventPropertyArraySetObject(
              array,
              object,
              reinterpret_cast<NpUniversalDataSystemEventPropertyObject**>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY && array->values.size() == 1);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemEventPropertyArraySetArray(
              array,
              array,
              reinterpret_cast<NpUniversalDataSystemEventPropertyArray**>(guarded.NearBoundary(4))) == kInvalidArgument);
    CHECK(errno == EBUSY && array->values.size() == 1);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemEventPropertyObjectSetObject(
              object,
              "child",
              object,
              reinterpret_cast<NpUniversalDataSystemEventPropertyObject**>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY && object->properties.size() == 1);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemEventPropertyObjectSetArray(
              object,
              "list",
              array,
              reinterpret_cast<NpUniversalDataSystemEventPropertyArray**>(guarded.NearBoundary(4))) == kInvalidArgument);
    CHECK(errno == EBUSY && object->properties.size() == 1);

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemCreateContext(reinterpret_cast<int*>(readOnly.base), 1, 0, 0) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemCreateHandle(reinterpret_cast<int*>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemGetMemoryStat(reinterpret_cast<NpUniversalDataSystemMemoryStat*>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemGetStorageStat(1, reinterpret_cast<NpUniversalDataSystemStorageStat*>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);

    CHECK(sceNpUniversalDataSystemDestroyEvent(event) == 0);
    CHECK(sceNpUniversalDataSystemDestroyEventPropertyArray(array) == 0);
    CHECK(sceNpUniversalDataSystemDestroyEventPropertyObject(object) == 0);
    CHECK(sceNpUniversalDataSystemTerminate() == 0);
}

void TestIntRecordFaults(const GuardedRegion& guarded, const ReadOnlyPage& readOnly) {
    std::uint8_t memory[16]{};
    const NpUniversalDataSystemIntInitParam param{sizeof(NpUniversalDataSystemIntInitParam), memory};
    CHECK(sceNpUniversalDataSystemIntInitialize(&param) == 0);

    auto* unmappedStr = reinterpret_cast<const char*>(std::uintptr_t{0x10});
    auto* unmappedPtr = reinterpret_cast<const void*>(std::uintptr_t{0x10});
    std::uint8_t* boundary = guarded.NearBoundary(4);
    boundary[0] = 'x';
    boundary[1] = 'y';
    boundary[2] = 'z';
    boundary[3] = 'w';
    const auto* crossingStr = reinterpret_cast<const char*>(boundary);

    void* array = nullptr;
    void* object = nullptr;
    CHECK(sceNpUniversalDataSystemIntCreateRecordArray(&array) == 0 && array != nullptr);
    CHECK(sceNpUniversalDataSystemIntCreateRecordObject(&object) == 0 && object != nullptr);

    NpUniversalDataSystemMemoryStat before{};
    CHECK(sceNpUniversalDataSystemIntGetMemoryStat(&before) == 0);

    void* recordData = nullptr;
    CHECK(sceNpUniversalDataSystemIntCreateRecordData(nullptr, &recordData) == kInvalidName);
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntCreateRecordData(unmappedStr, &recordData); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntCreateRecordData(crossingStr, &recordData); }));
    CHECK(recordData == nullptr);

    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordArraySetString(array, unmappedStr); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordArraySetString(array, crossingStr); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordArraySetBinary(array, unmappedPtr, 16); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordArraySetBinary(array, boundary, 16); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordArraySetBinary(array, boundary, std::size_t{1} << 40); }));

    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordObjectSetInt32(object, unmappedStr, 1); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordObjectSetInt32(object, crossingStr, 1); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordObjectSetString(object, "k", unmappedStr); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordObjectSetString(object, "k", crossingStr); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordObjectSetBinary(object, "k", unmappedPtr, 16); }));
    CHECK(FaultsWithErrnoPreserved([&] { sceNpUniversalDataSystemIntRecordObjectSetBinary(object, "k", boundary, 16); }));

    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemIntCreateRecordArray(reinterpret_cast<void**>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemIntCreateRecordObject(reinterpret_cast<void**>(guarded.NearBoundary(4))) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemIntCreateRecordData("type", reinterpret_cast<void**>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemIntRecordArraySetObject(array, object, reinterpret_cast<void**>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemIntRecordArraySetArray(array, array, reinterpret_cast<void**>(guarded.NearBoundary(4))) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemIntRecordObjectSetObject(object, "c", object, reinterpret_cast<void**>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemIntRecordObjectSetArray(object, "a", array, reinterpret_cast<void**>(guarded.NearBoundary(4))) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemIntRecordDataEstimateSize(object, reinterpret_cast<std::size_t*>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);
    errno = EBUSY;
    CHECK(sceNpUniversalDataSystemIntGetMemoryStat(reinterpret_cast<NpUniversalDataSystemMemoryStat*>(readOnly.base)) == kInvalidArgument);
    CHECK(errno == EBUSY);

    NpUniversalDataSystemMemoryStat after{};
    CHECK(sceNpUniversalDataSystemIntGetMemoryStat(&after) == 0);
    CHECK(after.current_inuse_size == before.current_inuse_size);
    CHECK(after.max_inuse_size == before.max_inuse_size);

    CHECK(sceNpUniversalDataSystemIntTerminate() == 0);
}

}

int main() {
    GuardedRegion guarded;
    ReadOnlyPage readOnly;
    TestPublicEventAndPropertyFaults(guarded, readOnly);
    TestIntRecordFaults(guarded, readOnly);
    std::puts("UDS guest pointer tests passed");
    return 0;
}
