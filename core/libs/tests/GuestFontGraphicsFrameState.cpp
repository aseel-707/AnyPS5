#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libkernel/Pthread/include/Mutex.hpp"
#include "prx/libSceFont/libSceFont.hpp"
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <thread>
#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr int Uninitialized = static_cast<int>(0x80460001);
constexpr int InvalidParameter = static_cast<int>(0x80460002);
constexpr int AllocationFailed = static_cast<int>(0x80460010);
constexpr int Sealed = static_cast<int>(0x8046005c);
constexpr int InvalidDevice = static_cast<int>(0x80460081);
constexpr int InvalidObject = static_cast<int>(0x80460084);
constexpr int InvalidFill = static_cast<int>(0x80460086);
constexpr int InvalidRegion = static_cast<int>(0x80460087);
constexpr int InvalidFillPlot = static_cast<int>(0x80460088);
constexpr int InvalidFillRates = static_cast<int>(0x80460089);
constexpr int Sticky = static_cast<int>(0x804600a9);
constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
constexpr float Inf = std::numeric_limits<float>::infinity();

int g_lastError = 0;
int g_errorCount = 0;

void APS5_VABI RecordError(int error) {
    g_lastError = error;
    ++g_errorCount;
}

void Require(bool condition) {
    if (!condition) std::abort();
}

void RequireError(int actual, int expected) {
    Require(actual == expected);
    Require(g_lastError == expected);
    g_lastError = 0;
}

struct TestDrawupObject {
    std::uint64_t reserved0;
    void* owner;
    void* resource;
    std::uint64_t reserved18[2];
    void* head;
    void* tail;
};

struct TestDrawupFrame {
    std::uint16_t tag;
    std::uint16_t reserved2;
    int error;
    TestDrawupObject* object;
    std::uint32_t unitSize;
    std::uint32_t unitUsed;
    void* unitHead;
    std::uint8_t* unit;
    std::uint32_t sequence;
};

struct TestPoolEntry {
    std::uint8_t* memory;
    std::uint32_t reserved8;
    std::uint32_t slotSize;
    std::uint32_t total;
    std::uint32_t used;
    std::uint16_t* nodes;
    std::uint16_t* scan;
    std::uint64_t reserved28;
};

struct TestPool {
    PthreadMutex* mutex;
    std::uint32_t span;
    std::uint32_t entryCount;
    std::uint32_t used;
    std::uint32_t maximum;
    std::uint8_t* limit;
    TestPoolEntry entries[2];
};

struct TestServiceData {
    std::uint16_t tag;
    std::uint16_t revision;
    std::uint8_t reserved4[0xc];
    FontMemory memory;
    FontMemoryInterface iface;
    void** instanceSlot;
    std::uint8_t reserved88[0x78];
};

struct TestDeviceData {
    std::uint16_t tag;
    std::uint8_t reserved2[0x76];
    TestServiceData* service;
    std::uint8_t reserved80[0xd0];
    PthreadMutex* surfaceMutex;
    std::uint8_t reserved158[8];
    TestPool* pool;
    TestPool* payloadPool;
};

TestDrawupFrame MakeFrame(TestDrawupObject& obj) {
    TestDrawupFrame frame{};
    frame.tag = 0xf53;
    frame.error = 0;
    frame.object = &obj;
    frame.sequence = 1;
    return frame;
}

void TestFrameLifecycleAndExchange() {
    TestDrawupObject obj{};
    TestDrawupFrame frame = MakeFrame(obj);
    auto* apiFrame = reinterpret_cast<FontGraphicsFrame*>(&frame);

    FontGraphicsResource* resA = nullptr;
    FontGraphicsResource* resB = nullptr;
    Require(sceFontGraphicsBeginFrame(apiFrame, 0x10, &resA) == 0);
    Require(resA != nullptr);
    Require(sceFontGraphicsBeginFrame(apiFrame, 0x20, &resB) == 0);
    Require(resB != nullptr && resB != resA);

    Require(sceFontGraphicsSetFramePolicy(resB, 0, 1) == 0);
    Require(sceFontGraphicsSetFramePolicy(resB, 3, 42) == 0);
    RequireError(sceFontGraphicsSetFramePolicy(resB, -1, 0), InvalidParameter);
    frame.error = 0;
    RequireError(sceFontGraphicsSetFramePolicy(resB, 4, 0), InvalidParameter);
    frame.error = 0;

    int designAStorage = 1;
    int designBStorage = 2;
    auto* designA = reinterpret_cast<FontGraphicsDesignResource*>(&designAStorage);
    auto* designB = reinterpret_cast<FontGraphicsDesignResource*>(&designBStorage);
    FontGraphicsDesignResource* prev = designB;
    Require(sceFontGraphicsExchangeResource(resB, designA, &prev) == 0);
    Require(prev == nullptr);

    errno = 55;
    RequireError(sceFontGraphicsExchangeResource(resB, designB, reinterpret_cast<FontGraphicsDesignResource**>(0x10)), InvalidParameter);
    Require(errno == 55);
    frame.error = 0;

    Require(sceFontGraphicsExchangeResource(resB, designB, &prev) == 0);
    Require(prev == designA);
    Require(sceFontGraphicsExchangeResource(resB, nullptr, nullptr) == 0);

    FontGraphicsFrame* finishPtr = apiFrame;
    RequireError(sceFontGraphicsDrawingFinish(&finishPtr, nullptr), Uninitialized);
    Require(finishPtr == apiFrame);
    Require(frame.error == 0);

    Require(sceFontGraphicsEndFrame(apiFrame) == 0);
    RequireError(sceFontGraphicsSetupLocation(resB, 1.0f, 2.0f), InvalidObject);
    Require(sceFontGraphicsSetupLocation(resA, 3.0f, 4.0f) == 0);
    Require(sceFontGraphicsEndFrame(apiFrame) == 0);
    RequireError(sceFontGraphicsEndFrame(apiFrame), Uninitialized);
    frame.error = 0;

    TestDeviceData badDevice{};
    RequireError(sceFontGraphicsDrawingFinish(&finishPtr, reinterpret_cast<FontGraphicsDevice*>(&badDevice)), InvalidDevice);
    Require(finishPtr == apiFrame);

    TestDeviceData goodDevice{};
    goodDevice.tag = 0xf50;
    Require(sceFontGraphicsDrawingFinish(&finishPtr, reinterpret_cast<FontGraphicsDevice*>(&goodDevice)) == 0);
    Require(finishPtr == nullptr);
    Require(frame.sequence == 0xffffffffu);
    RequireError(sceFontGraphicsSetupLocation(resA, 1.0f, 1.0f), InvalidObject);

    TestDrawupFrame cancelFrame = MakeFrame(obj);
    auto* cancelApi = reinterpret_cast<FontGraphicsFrame*>(&cancelFrame);
    FontGraphicsResource* cancelRes = nullptr;
    Require(sceFontGraphicsBeginFrame(cancelApi, 0, &cancelRes) == 0);
    FontGraphicsFrame* cancelPtr = cancelApi;
    Require(sceFontGraphicsDrawingCancel(&cancelPtr) == 0);
    Require(cancelPtr == nullptr);
    Require(cancelFrame.tag == 0);
    RequireError(sceFontGraphicsSetupLocation(cancelRes, 0.0f, 0.0f), InvalidObject);

    errno = 73;
    RequireError(sceFontGraphicsBeginFrame(apiFrame, 0, reinterpret_cast<FontGraphicsResource**>(0x10)), InvalidParameter);
    Require(errno == 73);
    RequireError(sceFontGraphicsDrawingCancel(reinterpret_cast<FontGraphicsFrame**>(0x10)), InvalidParameter);
    Require(errno == 73);
    RequireError(sceFontGraphicsDrawingFinish(reinterpret_cast<FontGraphicsFrame**>(0x10), nullptr), InvalidParameter);
    Require(errno == 73);

    TestDrawupFrame stickyFrame = MakeFrame(obj);
    stickyFrame.error = InvalidParameter;
    RequireError(sceFontGraphicsBeginFrame(reinterpret_cast<FontGraphicsFrame*>(&stickyFrame), 0, &resA), Sticky);
    TestDrawupFrame sealedFrame = MakeFrame(obj);
    sealedFrame.sequence = 0xffffffffu;
    RequireError(sceFontGraphicsBeginFrame(reinterpret_cast<FontGraphicsFrame*>(&sealedFrame), 0, &resA), Sealed);
}

void TestSetupAndUpdateFamilies() {
    TestDrawupObject obj{};
    TestDrawupFrame frame = MakeFrame(obj);
    auto* apiFrame = reinterpret_cast<FontGraphicsFrame*>(&frame);
    FontGraphicsResource* res = nullptr;
    Require(sceFontGraphicsBeginFrame(apiFrame, 0, &res) == 0);

    FontGraphicsRegion region{};
    Require(sceFontGraphicsRegionInit(&region, 1.0f, 2.0f, 30.0f, 40.0f) == 0);
    FontGraphicsRegion badRegion{};

    FontGraphicsFillMethod method{};
    Require(sceFontGraphicsFillMethodInit(&method, 0x20, 3) == 0);
    FontGraphicsFillMethod badMethod{};

    std::array<std::uint8_t, 8> validFillBytes{0x10};
    std::array<std::uint8_t, 8> badFillBytes{0x11};
    const auto* validFill = reinterpret_cast<const FontGraphicsFill*>(validFillBytes.data());
    const auto* badFill = reinterpret_cast<const FontGraphicsFill*>(badFillBytes.data());

    FontGraphicsFillPlot plot{};
    Require(sceFontGraphicsFillPlotInit(&plot, &region) == 0);
    FontGraphicsFillPlot badPlot{};

    FontGraphicsFillRates rates{};
    Require(sceFontGraphicsFillRatesInit(&rates, validFill, 4) == 0);
    FontGraphicsFillRates badRates{};

    Require(sceFontGraphicsSetupClipping(res, &region) == 0);
    Require(sceFontGraphicsSetupClipping(res, nullptr) == 0);
    Require(sceFontGraphicsSetupClipping(res, reinterpret_cast<const FontGraphicsRegion*>(std::intptr_t{-1})) == 0);
    Require(sceFontGraphicsUpdateClipping(res, &region) == 0);
    Require(sceFontGraphicsUpdateClipping(res, nullptr) == 0);
    errno = 41;
    RequireError(sceFontGraphicsSetupClipping(res, reinterpret_cast<const FontGraphicsRegion*>(0x10)), InvalidRegion);
    Require(errno == 41);
    RequireError(sceFontGraphicsSetupClipping(res, &region), Sticky);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateClipping(res, &badRegion), InvalidRegion);
    frame.error = 0;

    Require(sceFontGraphicsSetupColorRates(res, 0.25f, 0.5f, 0.75f, 1.0f) == 0);
    Require(sceFontGraphicsUpdateColorRates(res, 1.0f, 0.0f, 0.5f, 0.25f) == 0);
    RequireError(sceFontGraphicsSetupColorRates(res, -0.1f, 0.5f, 0.5f, 1.0f), InvalidParameter);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateColorRates(res, 0.5f, 1.2f, 0.5f, 1.0f), InvalidParameter);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateColorRates(res, NaN, 0.5f, 0.5f, 1.0f), InvalidParameter);
    frame.error = 0;

    Require(sceFontGraphicsSetupFillMethod(res, &method) == 0);
    Require(sceFontGraphicsSetupFillMethod(res, nullptr) == 0);
    Require(sceFontGraphicsUpdateFillMethod(res, &method) == 0);
    Require(sceFontGraphicsUpdateFillMethod(res, nullptr) == 0);
    errno = 42;
    RequireError(sceFontGraphicsSetupFillMethod(res, reinterpret_cast<const FontGraphicsFillMethod*>(0x10)), InvalidParameter);
    Require(errno == 42);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateFillMethod(res, &badMethod), InvalidParameter);
    frame.error = 0;

    Require(sceFontGraphicsSetupFillRates(res, &rates) == 0);
    Require(sceFontGraphicsSetupFillRates(res, nullptr) == 0);
    Require(sceFontGraphicsUpdateFillRates(res, &rates) == 0);
    Require(sceFontGraphicsUpdateFillRates(res, nullptr) == 0);
    errno = 43;
    RequireError(sceFontGraphicsSetupFillRates(res, reinterpret_cast<const FontGraphicsFillRates*>(0x10)), InvalidFillRates);
    Require(errno == 43);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateFillRates(res, &badRates), InvalidFillRates);
    frame.error = 0;

    Require(sceFontGraphicsSetupGlyphFill(res, validFill) == 0);
    Require(sceFontGraphicsSetupGlyphFill(res, nullptr) == 0);
    Require(sceFontGraphicsUpdateGlyphFill(res, validFill) == 0);
    Require(sceFontGraphicsSetupShapeFill(res, validFill) == 0);
    Require(sceFontGraphicsUpdateShapeFill(res, validFill) == 0);
    errno = 44;
    RequireError(sceFontGraphicsSetupGlyphFill(res, reinterpret_cast<const FontGraphicsFill*>(0x10)), InvalidFill);
    Require(errno == 44);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateGlyphFill(res, badFill), InvalidFill);
    frame.error = 0;
    RequireError(sceFontGraphicsSetupShapeFill(res, badFill), InvalidFill);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateShapeFill(res, reinterpret_cast<const FontGraphicsFill*>(0x10)), InvalidFill);
    Require(errno == 44);
    frame.error = 0;

    Require(sceFontGraphicsSetupGlyphFillPlot(res, &plot) == 0);
    Require(sceFontGraphicsSetupGlyphFillPlot(res, nullptr) == 0);
    Require(sceFontGraphicsUpdateGlyphFillPlot(res, &plot) == 0);
    Require(sceFontGraphicsSetupShapeFillPlot(res, &plot) == 0);
    Require(sceFontGraphicsSetupShapeFillPlot(res, nullptr) == 0);
    Require(sceFontGraphicsUpdateShapeFillPlot(res, &plot) == 0);
    errno = 45;
    RequireError(sceFontGraphicsSetupGlyphFillPlot(res, reinterpret_cast<const FontGraphicsFillPlot*>(0x10)), InvalidFillPlot);
    Require(errno == 45);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateGlyphFillPlot(res, &badPlot), InvalidFillPlot);
    frame.error = 0;
    RequireError(sceFontGraphicsSetupShapeFillPlot(res, &badPlot), InvalidFillPlot);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateShapeFillPlot(res, reinterpret_cast<const FontGraphicsFillPlot*>(0x10)), InvalidFillPlot);
    Require(errno == 45);
    frame.error = 0;

    Require(sceFontGraphicsSetupLocation(res, 10.0f, 20.0f) == 0);
    Require(sceFontGraphicsUpdateLocation(res, -5.0f, 15.0f) == 0);
    RequireError(sceFontGraphicsSetupLocation(res, Inf, 0.0f), InvalidParameter);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateLocation(res, 0.0f, NaN), InvalidParameter);
    frame.error = 0;

    Require(sceFontGraphicsSetupPositioning(res, 0x3, 4.0f, 8.0f) == 0);
    Require(sceFontGraphicsUpdatePositioning(res, 0x7, -2.0f, 6.0f) == 0);
    RequireError(sceFontGraphicsSetupPositioning(res, 0, NaN, 1.0f), InvalidParameter);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdatePositioning(res, 0, 1.0f, Inf), InvalidParameter);
    frame.error = 0;

    Require(sceFontGraphicsSetupRotation(res, 0.5f, 10.0f, 20.0f) == 0);
    Require(sceFontGraphicsUpdateRotation(res, -1.5f, 0.0f, 0.0f) == 0);
    RequireError(sceFontGraphicsSetupRotation(res, NaN, 0.0f, 0.0f), InvalidParameter);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateRotation(res, 0.0f, Inf, 0.0f), InvalidParameter);
    frame.error = 0;

    Require(sceFontGraphicsSetupScaling(res, 2.0f, 3.0f, 5.0f, 6.0f) == 0);
    Require(sceFontGraphicsUpdateScaling(res, 0.5f, 0.5f, 1.0f, 1.0f) == 0);
    RequireError(sceFontGraphicsSetupScaling(res, NaN, 1.0f, 0.0f, 0.0f), InvalidParameter);
    frame.error = 0;
    RequireError(sceFontGraphicsUpdateScaling(res, 1.0f, 1.0f, 0.0f, Inf), InvalidParameter);
    frame.error = 0;

    Require(sceFontGraphicsSetupHandleDefault(res, 0x5) == 0);
    Require(sceFontGraphicsSetupHandleDefault(res, 0) == 0);

    Require(sceFontGraphicsEndFrame(apiFrame) == 0);
    FontGraphicsFrame* finishPtr = apiFrame;
    Require(sceFontGraphicsDrawingFinish(&finishPtr, nullptr) == 0);
    Require(finishPtr == nullptr);
}

void TestDeviceUsage() {
    std::array<std::uint8_t, 512> poolMem{};
    std::array<std::uint8_t, 256> payloadMem{};
    TestPool pool{};
    pool.entryCount = 1;
    pool.used = 3;
    pool.maximum = 5;
    pool.entries[0].memory = poolMem.data();
    pool.entries[0].slotSize = 64;
    pool.entries[0].total = 8;
    pool.entries[0].used = 3;

    TestPool payloadPool{};
    payloadPool.entryCount = 1;
    payloadPool.used = 2;
    payloadPool.maximum = 4;
    payloadPool.entries[0].memory = payloadMem.data();
    payloadPool.entries[0].slotSize = 32;
    payloadPool.entries[0].total = 8;
    payloadPool.entries[0].used = 2;

    int dummyInstance = 1;
    void* instanceSlot = &dummyInstance;
    TestServiceData service{};
    service.tag = 0xf0e;
    service.instanceSlot = &instanceSlot;

    TestDeviceData device{};
    device.tag = 0xf50;
    device.service = &service;
    device.pool = &pool;
    device.payloadPool = &payloadPool;

    FontGraphicsDeviceUsage usage{};
    Require(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage) == 0);
    Require(usage.first.storage.capacity == 512);
    Require(usage.first.storage.used == 192);
    Require(usage.first.storage.available == 320);
    Require(usage.first.storage.peak == 320);
    Require(usage.first.allocations.capacity == 8);
    Require(usage.first.allocations.used == 3);
    Require(usage.first.allocations.available == 5);
    Require(usage.first.allocations.peak == 5);
    Require(usage.first.address == poolMem.data());

    Require(usage.second.storage.capacity == 256);
    Require(usage.second.storage.used == 64);
    Require(usage.second.storage.available == 192);
    Require(usage.second.storage.peak == 128);
    Require(usage.second.allocations.capacity == 8);
    Require(usage.second.allocations.used == 2);
    Require(usage.second.allocations.available == 6);
    Require(usage.second.allocations.peak == 4);
    Require(usage.second.address == payloadMem.data());

    errno = 88;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), reinterpret_cast<FontGraphicsDeviceUsage*>(0x10)), InvalidParameter);
    Require(errno == 88);
    RequireError(sceFontGraphicsGetDeviceUsage(nullptr, &usage), InvalidDevice);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);

    instanceSlot = nullptr;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), Uninitialized);

    instanceSlot = &dummyInstance;
    device.payloadPool = nullptr;
    Require(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage) == 0);
    Require(usage.first.storage.capacity == 512 && usage.second.storage.capacity == 0);
    device.payloadPool = &payloadPool;

    service.instanceSlot = reinterpret_cast<void**>(0x10);
    errno = 89;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), InvalidDevice);
    Require(errno == 89);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);

    void* lockedSlot = reinterpret_cast<void*>(~std::uintptr_t{0});
    service.instanceSlot = &lockedSlot;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), Uninitialized);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);
    service.instanceSlot = &instanceSlot;

    PthreadMutex destroyedMutex = nullptr;
    Require(scePthreadMutexInit(&destroyedMutex, nullptr, "TestPoolMutex") == 0);
    Require(scePthreadMutexDestroy(&destroyedMutex) == 0);
    pool.mutex = &destroyedMutex;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), InvalidDevice);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);

    PthreadMutex forgedMutex = reinterpret_cast<PthreadMutex>(std::uintptr_t{0x12345678});
    pool.mutex = &forgedMutex;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), InvalidDevice);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);

    PthreadMutex lazyNullMutex = nullptr;
    pool.mutex = &lazyNullMutex;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), InvalidDevice);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);
    Require(lazyNullMutex == nullptr);

    PthreadMutex lazyAdaptiveMutex = reinterpret_cast<PthreadMutex>(std::uintptr_t{1});
    pool.mutex = &lazyAdaptiveMutex;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), InvalidDevice);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);
    Require(lazyAdaptiveMutex == reinterpret_cast<PthreadMutex>(std::uintptr_t{1}));

    PthreadMutex validPoolMutex = nullptr;
    Require(scePthreadMutexInit(&validPoolMutex, nullptr, "ValidPoolMutex") == 0);
    pool.mutex = &validPoolMutex;
    Require(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage) == 0);
    Require(usage.first.storage.capacity == 512 && usage.first.storage.used == 192);
    pool.mutex = nullptr;
    Require(scePthreadMutexDestroy(&validPoolMutex) == 0);

    std::array<std::uint8_t, 512> secondEntryMem{};
    TestPool heteroPool{};
    heteroPool.entryCount = 2;
    heteroPool.used = 3;
    heteroPool.maximum = 3;
    heteroPool.entries[0].memory = poolMem.data();
    heteroPool.entries[0].slotSize = 32;
    heteroPool.entries[0].total = 4;
    heteroPool.entries[0].used = 1;
    heteroPool.entries[1].memory = secondEntryMem.data();
    heteroPool.entries[1].slotSize = 128;
    heteroPool.entries[1].total = 4;
    heteroPool.entries[1].used = 2;
    device.pool = &heteroPool;
    Require(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage) == 0);
    Require(usage.first.storage.used == 288);
    Require(usage.first.storage.peak >= usage.first.storage.used);
    device.pool = &pool;

    pool.entryCount = 257;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), InvalidDevice);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);
    pool.entryCount = 1;

    std::size_t pageSize = 4096;
#if defined(_WIN32)
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    pageSize = static_cast<std::size_t>(sysInfo.dwPageSize);
    auto* guardPages = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, pageSize * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    Require(guardPages != nullptr);
    DWORD oldGuardProtect = 0;
    Require(VirtualProtect(guardPages + pageSize, pageSize, PAGE_NOACCESS, &oldGuardProtect) != 0);
    auto* roMutexPage = static_cast<PthreadMutex*>(VirtualAlloc(nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    Require(roMutexPage != nullptr);
#else
    const long sysPage = sysconf(_SC_PAGESIZE);
    if (sysPage > 0) pageSize = static_cast<std::size_t>(sysPage);
    auto* guardPages = static_cast<std::uint8_t*>(mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(guardPages != MAP_FAILED);
    Require(mprotect(guardPages + pageSize, pageSize, PROT_NONE) == 0);
    auto* roMutexPage = static_cast<PthreadMutex*>(mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(roMutexPage != MAP_FAILED);
#endif
    roMutexPage[0] = nullptr;
    roMutexPage[1] = reinterpret_cast<PthreadMutex>(std::uintptr_t{1});
#if defined(_WIN32)
    DWORD oldMutexProtect = 0;
    Require(VirtualProtect(roMutexPage, pageSize, PAGE_READONLY, &oldMutexProtect) != 0);
#else
    Require(mprotect(roMutexPage, pageSize, PROT_READ) == 0);
#endif
    pool.mutex = &roMutexPage[0];
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), InvalidDevice);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);
    pool.mutex = &roMutexPage[1];
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), InvalidDevice);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);
    pool.mutex = nullptr;
#if defined(_WIN32)
    Require(VirtualFree(roMutexPage, 0, MEM_RELEASE) != 0);
#else
    Require(munmap(roMutexPage, pageSize) == 0);
#endif
    auto* truncatedPool = reinterpret_cast<TestPool*>(guardPages + pageSize - (sizeof(TestPool) - sizeof(TestPoolEntry)));
    std::memset(truncatedPool, 0, sizeof(TestPool) - sizeof(TestPoolEntry));
    truncatedPool->entryCount = 2;
    truncatedPool->entries[0].memory = poolMem.data();
    truncatedPool->entries[0].slotSize = 64;
    truncatedPool->entries[0].total = 8;
    truncatedPool->entries[0].used = 3;
    device.pool = truncatedPool;
    RequireError(sceFontGraphicsGetDeviceUsage(reinterpret_cast<FontGraphicsDevice*>(&device), &usage), InvalidDevice);
    Require(usage.first.storage.capacity == 0 && usage.second.storage.capacity == 0);
    device.pool = &pool;
#if defined(_WIN32)
    Require(VirtualFree(guardPages, 0, MEM_RELEASE) != 0);
#else
    Require(munmap(guardPages, pageSize * 2) == 0);
#endif
}

FontGraphicsFrame* g_reentrantCancelFrame = nullptr;
int g_reentrantCancelResult = -1;

void APS5_VABI CancelFrameOnError(int error) {
    RecordError(error);
    if (g_reentrantCancelFrame != nullptr) {
        FontGraphicsFrame* framePtr = g_reentrantCancelFrame;
        g_reentrantCancelFrame = nullptr;
        g_reentrantCancelResult = sceFontGraphicsDrawingCancel(&framePtr);
        Require(framePtr == nullptr);
    }
}

void TestReentrantCallbackAndReadOnlyFrameWrites() {
    TestDrawupObject obj{};
    TestDrawupFrame frame = MakeFrame(obj);
    auto* apiFrame = reinterpret_cast<FontGraphicsFrame*>(&frame);
    FontGraphicsResource* res = nullptr;
    Require(sceFontGraphicsBeginFrame(apiFrame, 0, &res) == 0);

    g_reentrantCancelFrame = apiFrame;
    g_reentrantCancelResult = -1;
    sceFontSetGraphicsErrorCallback(CancelFrameOnError);
    FontGraphicsRegion badRegion{};
    RequireError(sceFontGraphicsSetupClipping(res, &badRegion), InvalidRegion);
    Require(g_reentrantCancelResult == 0);
    Require(frame.tag == 0);
    sceFontSetGraphicsErrorCallback(RecordError);
    RequireError(sceFontGraphicsSetupLocation(res, 1.0f, 2.0f), InvalidObject);

    TestDrawupFrame missFrame = MakeFrame(obj);
    auto* missApiFrame = reinterpret_cast<FontGraphicsFrame*>(&missFrame);
    FontGraphicsResource* retiredRes = nullptr;
    FontGraphicsResource* liveRes = nullptr;
    Require(sceFontGraphicsBeginFrame(missApiFrame, 0, &retiredRes) == 0);
    Require(sceFontGraphicsEndFrame(missApiFrame) == 0);
    Require(sceFontGraphicsBeginFrame(missApiFrame, 0, &liveRes) == 0);
    g_reentrantCancelFrame = missApiFrame;
    g_reentrantCancelResult = -1;
    sceFontSetGraphicsErrorCallback(CancelFrameOnError);
    RequireError(sceFontGraphicsSetupLocation(retiredRes, 1.0f, 2.0f), InvalidObject);
    Require(g_reentrantCancelResult == 0);
    Require(missFrame.tag == 0);
    sceFontSetGraphicsErrorCallback(RecordError);
    RequireError(sceFontGraphicsSetupLocation(liveRes, 1.0f, 2.0f), InvalidObject);

    std::size_t pageSize = 4096;
#if defined(_WIN32)
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    pageSize = static_cast<std::size_t>(sysInfo.dwPageSize);
    void* roMem = VirtualAlloc(nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    Require(roMem != nullptr);
#else
    const long sysPage = sysconf(_SC_PAGESIZE);
    if (sysPage > 0) pageSize = static_cast<std::size_t>(sysPage);
    void* roMem = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(roMem != MAP_FAILED);
#endif
    auto* roFrame = static_cast<TestDrawupFrame*>(roMem);
    *roFrame = MakeFrame(obj);
#if defined(_WIN32)
    DWORD oldProtect = 0;
    Require(VirtualProtect(roMem, pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
    Require(mprotect(roMem, pageSize, PROT_READ) == 0);
#endif
    auto* roApiFrame = reinterpret_cast<FontGraphicsFrame*>(roFrame);
    FontGraphicsFrame* cancelPtr = roApiFrame;
    errno = 91;
    RequireError(sceFontGraphicsDrawingCancel(&cancelPtr), InvalidParameter);
    Require(errno == 91);
    Require(cancelPtr == roApiFrame);

    FontGraphicsFrame* finishPtr = roApiFrame;
    errno = 92;
    RequireError(sceFontGraphicsDrawingFinish(&finishPtr, nullptr), InvalidParameter);
    Require(errno == 92);
    Require(finishPtr == roApiFrame);

#if defined(_WIN32)
    Require(VirtualProtect(roMem, pageSize, PAGE_READWRITE, &oldProtect) != 0);
#else
    Require(mprotect(roMem, pageSize, PROT_READ | PROT_WRITE) == 0);
#endif
    *roFrame = MakeFrame(obj);
    FontGraphicsResource* roStickyRes = nullptr;
    Require(sceFontGraphicsBeginFrame(roApiFrame, 0, &roStickyRes) == 0);
#if defined(_WIN32)
    Require(VirtualProtect(roMem, pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
    Require(mprotect(roMem, pageSize, PROT_READ) == 0);
#endif
    FontGraphicsRegion validRegion{};
    Require(sceFontGraphicsRegionInit(&validRegion, 0.0f, 0.0f, 16.0f, 16.0f) == 0);
    RequireError(sceFontGraphicsSetupClipping(roStickyRes, &badRegion), InvalidRegion);
    RequireError(sceFontGraphicsSetupClipping(roStickyRes, &validRegion), Sticky);
#if defined(_WIN32)
    Require(VirtualProtect(roMem, pageSize, PAGE_READWRITE, &oldProtect) != 0);
#else
    Require(mprotect(roMem, pageSize, PROT_READ | PROT_WRITE) == 0);
#endif
    void* drawupOut = nullptr;
    const float flatColor[4] = {1.0f, 0.5f, 0.25f, 1.0f};
    Require(roFrame->error == 0);
    RequireError(sceFontGraphicsDrawupFillFlatColor(roApiFrame, flatColor, &drawupOut), Sticky);
    Require(drawupOut == nullptr);
    FontGraphicsFrame* roStickyCancelPtr = roApiFrame;
    Require(sceFontGraphicsDrawingCancel(&roStickyCancelPtr) == 0);
    Require(roStickyCancelPtr == nullptr);

    *roFrame = MakeFrame(obj);
#if defined(_WIN32)
    Require(VirtualProtect(roMem, pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
    Require(mprotect(roMem, pageSize, PROT_READ) == 0);
#endif
    RequireError(sceFontGraphicsEndFrame(roApiFrame), Uninitialized);
#if defined(_WIN32)
    Require(VirtualProtect(roMem, pageSize, PAGE_READWRITE, &oldProtect) != 0);
#else
    Require(mprotect(roMem, pageSize, PROT_READ | PROT_WRITE) == 0);
#endif
    FontGraphicsResource* afterRoEndRes = nullptr;
    RequireError(sceFontGraphicsBeginFrame(roApiFrame, 0, &afterRoEndRes), Sticky);
    Require(afterRoEndRes == nullptr);
    FontGraphicsFrame* roEndCancelPtr = roApiFrame;
    Require(sceFontGraphicsDrawingCancel(&roEndCancelPtr) == 0);
    Require(roEndCancelPtr == nullptr);

    TestDrawupFrame writableFrame = MakeFrame(obj);
    auto* writableApiFrame = reinterpret_cast<FontGraphicsFrame*>(&writableFrame);
    FontGraphicsResource* writableRes = nullptr;
    Require(sceFontGraphicsBeginFrame(writableApiFrame, 0, &writableRes) == 0);
#if defined(_WIN32)
    Require(VirtualProtect(roMem, pageSize, PAGE_READWRITE, &oldProtect) != 0);
#else
    Require(mprotect(roMem, pageSize, PROT_READ | PROT_WRITE) == 0);
#endif
    auto* roFrameSlot = static_cast<FontGraphicsFrame**>(roMem);
    *roFrameSlot = writableApiFrame;
#if defined(_WIN32)
    Require(VirtualProtect(roMem, pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
    Require(mprotect(roMem, pageSize, PROT_READ) == 0);
#endif
    errno = 93;
    RequireError(sceFontGraphicsDrawingCancel(roFrameSlot), InvalidParameter);
    Require(errno == 93);
    Require(writableFrame.tag == 0xf53);
    Require(sceFontGraphicsSetupLocation(writableRes, 2.0f, 3.0f) == 0);
    Require(sceFontGraphicsEndFrame(writableApiFrame) == 0);
    errno = 94;
    RequireError(sceFontGraphicsDrawingFinish(roFrameSlot, nullptr), InvalidParameter);
    Require(errno == 94);
    Require(writableFrame.sequence != 0xffffffffu);
    FontGraphicsFrame* retryFinishPtr = writableApiFrame;
    Require(sceFontGraphicsDrawingFinish(&retryFinishPtr, nullptr) == 0);
    Require(retryFinishPtr == nullptr && writableFrame.sequence == 0xffffffffu);
#if defined(_WIN32)
    Require(VirtualFree(roMem, 0, MEM_RELEASE) != 0);
#else
    Require(munmap(roMem, pageSize) == 0);
#endif
}

struct TestGradientLink {
    std::uint8_t type;
    std::uint8_t reserved1[3];
    std::uint32_t epoch;
    TestGradientLink* next;
};

void TestOpaqueHandlesAndSealedAppend() {
    TestDrawupObject obj{};
    TestDrawupFrame frame = MakeFrame(obj);
    auto* apiFrame = reinterpret_cast<FontGraphicsFrame*>(&frame);

    FontGraphicsResource* first = nullptr;
    Require(sceFontGraphicsBeginFrame(apiFrame, 0, &first) == 0);
    Require(sceFontGraphicsEndFrame(apiFrame) == 0);
    for (int i = 0; i < 16; ++i) {
        FontGraphicsResource* next = nullptr;
        Require(sceFontGraphicsBeginFrame(apiFrame, 0, &next) == 0);
        Require(next != first);
        RequireError(sceFontGraphicsSetupLocation(first, 1.0f, 2.0f), InvalidObject);
        Require(sceFontGraphicsEndFrame(apiFrame) == 0);
    }

    FontGraphicsFrame* finishPtr = apiFrame;
    Require(sceFontGraphicsDrawingFinish(&finishPtr, nullptr) == 0);
    Require(finishPtr == nullptr && frame.sequence == 0xffffffffu);

    TestGradientLink gradient{};
    gradient.type = 0x20;
    gradient.epoch = 1;
    gradient.next = nullptr;
    const float rgba[4] = {1.0f, 0.5f, 0.25f, 1.0f};
    RequireError(sceFontGraphicsAppendGradientSegment(apiFrame, &gradient, 0.5f, rgba), Sealed);
    Require(gradient.next == nullptr);

    TestDrawupFrame boundedFrame = MakeFrame(obj);
    auto* boundedApi = reinterpret_cast<FontGraphicsFrame*>(&boundedFrame);
    for (int i = 0; i < 1024; ++i) {
        FontGraphicsResource* res = nullptr;
        Require(sceFontGraphicsBeginFrame(boundedApi, 0, &res) == 0);
        Require(res != nullptr);
    }
    FontGraphicsResource* overflowRes = nullptr;
    RequireError(sceFontGraphicsBeginFrame(boundedApi, 0, &overflowRes), AllocationFailed);
    Require(overflowRes == nullptr);
    FontGraphicsFrame* boundedCancelPtr = boundedApi;
    Require(sceFontGraphicsDrawingCancel(&boundedCancelPtr) == 0);
    Require(boundedCancelPtr == nullptr);
}

void TestContendedDrawupDoesNotBlockUnrelatedFrame() {
    PthreadMutex poolMutex = nullptr;
    Require(scePthreadMutexInit(&poolMutex, nullptr, "ContendedPoolMutex") == 0);
    std::array<std::uint8_t, 256> poolMem{};
    std::array<std::uint16_t, 8> poolNodes{};
    TestPool contendedPool{};
    contendedPool.mutex = &poolMutex;
    contendedPool.entryCount = 1;
    contendedPool.entries[0].memory = poolMem.data();
    contendedPool.entries[0].slotSize = 64;
    contendedPool.entries[0].total = 4;
    contendedPool.entries[0].used = 0;
    contendedPool.entries[0].nodes = poolNodes.data();
    contendedPool.entries[0].scan = poolNodes.data();

    TestDeviceData deviceA{};
    deviceA.tag = 0xf50;
    deviceA.pool = &contendedPool;

    TestDrawupObject objA{};
    objA.owner = &deviceA;
    TestDrawupFrame frameA = MakeFrame(objA);
    auto* apiFrameA = reinterpret_cast<FontGraphicsFrame*>(&frameA);

    Require(scePthreadMutexLock(&poolMutex) == 0);
    std::atomic<bool> workerStarted{false};
    std::atomic<int> drawupResult{-1};
    void* drawupOut = nullptr;
    const float color[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    std::thread worker([&]() {
        workerStarted.store(true, std::memory_order_release);
        drawupResult.store(sceFontGraphicsDrawupFillFlatColor(apiFrameA, color, &drawupOut), std::memory_order_release);
    });
    while (!workerStarted.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(15));

    TestDrawupObject objB{};
    TestDrawupFrame frameB = MakeFrame(objB);
    auto* apiFrameB = reinterpret_cast<FontGraphicsFrame*>(&frameB);
    FontGraphicsResource* resB = nullptr;
    Require(sceFontGraphicsBeginFrame(apiFrameB, 0, &resB) == 0);
    Require(sceFontGraphicsSetupLocation(resB, 5.0f, 6.0f) == 0);
    Require(sceFontGraphicsEndFrame(apiFrameB) == 0);
    FontGraphicsFrame* cancelPtrB = apiFrameB;
    Require(sceFontGraphicsDrawingCancel(&cancelPtrB) == 0);
    Require(cancelPtrB == nullptr);

    Require(scePthreadMutexUnlock(&poolMutex) == 0);
    worker.join();
    Require(drawupResult.load(std::memory_order_acquire) == 0);
    Require(drawupOut != nullptr);
    Require(scePthreadMutexDestroy(&poolMutex) == 0);
}

}

int main() {
    sceFontSetGraphicsErrorCallback(RecordError);
    TestFrameLifecycleAndExchange();
    TestSetupAndUpdateFamilies();
    TestDeviceUsage();
    TestReentrantCallbackAndReadOnlyFrameWrites();
    TestOpaqueHandlesAndSealedAppend();
    TestContendedDrawupDoesNotBlockUnrelatedFrame();
    Require(g_errorCount > 0);
    sceFontSetGraphicsErrorCallback(nullptr);
    return 0;
}
