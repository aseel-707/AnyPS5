#include "prx/libSceUlt/include/Api.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "SceTypes.hpp"
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

constexpr int Ok = 0;
constexpr int Null = -2139029503;
constexpr int Alignment = -2139029502;
constexpr int Range = -2139029501;
constexpr int Invalid = -2139029500;
constexpr int State = -2139029498;
constexpr int Busy = -2139029497;

void Require(bool value, int line) {
    if (value) return;
    std::fprintf(stderr, "ULT factory check failed at line %d\n", line);
    std::abort();
}

#define CHECK(value) Require((value), __LINE__)

struct alignas(8) FactoryBuffer {
    std::uint8_t bytes[256]{};
};

struct alignas(8) MutexBuffer {
    std::uint8_t bytes[256]{};
};

struct alignas(8) RuntimeBuffer {
    std::uint8_t bytes[4096]{};
};

struct alignas(8) ThreadBuffer {
    std::uint8_t bytes[512]{};
};

std::atomic<bool> gStarted{false};
std::atomic<bool> gRelease{false};

std::int32_t APS5_VABI ComputeEntry(std::uint64_t arg) {
    return static_cast<std::int32_t>(arg * 3 + 7);
}

std::int32_t APS5_VABI ParkedEntry(std::uint64_t arg) {
    gStarted.store(true, std::memory_order_release);
    while (!gRelease.load(std::memory_order_acquire)) std::this_thread::yield();
    return static_cast<std::int32_t>(arg);
}

struct SelfJoinArgs {
    void* factory = nullptr;
    std::atomic<void*>* threadHandle = nullptr;
    std::atomic<bool>* selfJoinDone = nullptr;
};

std::int32_t APS5_VABI SelfJoinEntry(std::uint64_t rawArg) {
    auto* args = reinterpret_cast<SelfJoinArgs*>(static_cast<std::uintptr_t>(rawArg));
    void* handle = nullptr;
    while ((handle = args->threadHandle->load(std::memory_order_acquire)) == nullptr) {
        std::this_thread::yield();
    }
    std::int32_t status = -1;
    CHECK(sceUltAbstractThreadFactoryJoinThread(args->factory, handle, &status) == State);
    CHECK(status == -1);
    args->selfJoinDone->store(true, std::memory_order_release);
    return 55;
}

struct CancelJoinArgs {
    void* factory = nullptr;
    void* thread = nullptr;
    std::atomic<bool>* entered = nullptr;
};

void* APS5_VABI CancelJoinerEntry(void* rawArg) {
    auto* args = static_cast<CancelJoinArgs*>(rawArg);
    args->entered->store(true, std::memory_order_release);
    (void)sceUltAbstractThreadFactoryJoinThread(args->factory, args->thread, nullptr);
    return nullptr;
}

std::int32_t APS5_VABI UlthreadOpsEntry(std::uint64_t arg) {
    void* self = nullptr;
    CHECK(sceUltUlthreadGetSelf(&self) == Ok);
    CHECK(self != nullptr);
    CHECK(sceUltUlthreadYield() == Ok);
    if (arg == 1) {
        sceUltUlthreadExit(99);
    }
    return static_cast<std::int32_t>(arg + 10);
}

void ModuleLifecycle() {
    CHECK(sceUltModuleFinalize() == State);
    CHECK(sceUltModuleInitialize() == Ok);
    CHECK(sceUltModuleInitialize() == Ok);

    MutexBuffer mutex{};
    CHECK(sceUltMutexCreate(&mutex, "mod-mutex", nullptr, nullptr, 0) == Ok);
    CHECK(sceUltFinalize() == Busy);
    CHECK(sceUltModuleFinalize() == Ok);
    CHECK(sceUltFinalize() == Busy);
    CHECK(sceUltMutexTryLock(&mutex) == Ok);
    CHECK(sceUltMutexUnlock(&mutex) == Ok);

    FactoryBuffer kernelFactory{};
    CHECK(sceUltKernelThreadFactoryInitialize(&kernelFactory, "mod-kf", 1, 0, nullptr) == Ok);
    void* abstractFactory = nullptr;
    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(&kernelFactory, &abstractFactory) == Ok);

    gStarted.store(false, std::memory_order_release);
    gRelease.store(false, std::memory_order_release);
    void* thread = nullptr;
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractFactory, &thread, "parked", ParkedEntry, 42) == Ok);
    while (!gStarted.load(std::memory_order_acquire)) std::this_thread::yield();

    CHECK(sceUltModuleFinalize() == Busy);
    CHECK(sceUltFinalize() == Busy);

    gRelease.store(true, std::memory_order_release);
    std::int32_t status = 0;
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractFactory, thread, &status) == Ok);
    CHECK(status == 42);

    CHECK(sceUltModuleFinalize() == Ok);
    CHECK(sceUltModuleFinalize() == State);
    CHECK(sceUltMutexTryLock(&mutex) == State);
    CHECK(sceUltKernelThreadFactoryFinalize(&kernelFactory) == State);

    CHECK(sceUltModuleInitialize() == Ok);
    RuntimeBuffer runtime{};
    ThreadBuffer ulthread{};
    CHECK(sceUltUlthreadRuntimeCreate(&runtime, "rt", 1, 1, nullptr, nullptr, 0) == Ok);
    gStarted.store(false, std::memory_order_release);
    gRelease.store(false, std::memory_order_release);
    CHECK(sceUltUlthreadCreate(&ulthread, "ut", ParkedEntry, 13, nullptr, 0, &runtime, nullptr, 0) == Ok);
    while (!gStarted.load(std::memory_order_acquire)) std::this_thread::yield();
    CHECK(sceUltModuleFinalize() == Busy);
    gRelease.store(true, std::memory_order_release);
    CHECK(sceUltUlthreadJoin(&ulthread, &status) == Ok && status == 13);
    CHECK(sceUltModuleFinalize() == Ok);
    CHECK(sceUltModuleFinalize() == State);
}

void KernelFactory() {
    CHECK(sceUltModuleInitialize() == Ok);
    FactoryBuffer factoryA{};
    FactoryBuffer factoryB{};
    CHECK(sceUltKernelThreadFactoryInitialize(&factoryA, "kernel-a", 2, 65536, nullptr) == Ok);
    CHECK(sceUltKernelThreadFactoryInitialize(&factoryB, "kernel-b", 1, 0, nullptr) == Ok);

    void* abstractA = nullptr;
    void* abstractB = nullptr;
    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(&factoryA, &abstractA) == Ok);
    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(&factoryB, &abstractB) == Ok);
    CHECK(abstractA != nullptr && abstractB != nullptr && abstractA != abstractB);

    std::uint32_t maxThreads = 0;
    CHECK(sceUltAbstractThreadFactoryGetNumMaxThreads(abstractA, &maxThreads) == Ok && maxThreads == 2);
    CHECK(sceUltAbstractThreadFactoryGetNumMaxThreads(abstractB, &maxThreads) == Ok && maxThreads == 1);

    gStarted.store(false, std::memory_order_release);
    gRelease.store(false, std::memory_order_release);
    void* t1 = nullptr;
    void* t2 = nullptr;
    void* t3 = nullptr;
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractA, &t1, "k1", ParkedEntry, 101) == Ok);
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractA, &t2, "k2", ComputeEntry, 10) == Ok);
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractA, &t3, "k3", ComputeEntry, 20) == Busy);
    CHECK(t3 == nullptr);

    CHECK(sceUltKernelThreadFactoryFinalize(&factoryA) == Busy);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractB, t1, nullptr) == State);

    std::int32_t status = 0;
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractA, t2, &status) == Ok && status == 37);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractA, t2, &status) == State);

    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractA, &t3, "k3-reuse", ComputeEntry, 20) == Ok);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractA, t3, &status) == Ok && status == 67);

    gRelease.store(true, std::memory_order_release);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractA, t1, &status) == Ok && status == 101);

    std::atomic<void*> selfHandle{nullptr};
    std::atomic<bool> selfJoinDone{false};
    SelfJoinArgs selfArgs{abstractB, &selfHandle, &selfJoinDone};
    void* selfThread = nullptr;
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractB, &selfThread, "self", SelfJoinEntry, reinterpret_cast<std::uintptr_t>(&selfArgs)) == Ok);
    selfHandle.store(selfThread, std::memory_order_release);
    while (!selfJoinDone.load(std::memory_order_acquire)) std::this_thread::yield();
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractB, selfThread, &status) == Ok && status == 55);

    CHECK(sceUltKernelThreadFactoryFinalize(&factoryA) == Ok);
    CHECK(sceUltKernelThreadFactoryFinalize(&factoryA) == State);
    CHECK(sceUltKernelThreadFactoryFinalize(&factoryB) == Ok);
    CHECK(sceUltAbstractThreadFactoryGetNumMaxThreads(abstractA, &maxThreads) == State);
    CHECK(sceUltModuleFinalize() == Ok);
}

void UlthreadFactory() {
    CHECK(sceUltModuleInitialize() == Ok);

    const std::uint64_t zeroSize = sceUltUlthreadFactoryGetWorkAreaSize(0, 0, 0);
    CHECK(zeroSize == 4096ull + sceUltUlthreadRuntimeGetWorkAreaSize(0, 0));

    bool threw = false;
    try {
        (void)sceUltUlthreadFactoryGetWorkAreaSize(2, 1, std::numeric_limits<std::uint64_t>::max());
    } catch (const std::out_of_range&) {
        threw = true;
    }
    CHECK(threw);

    constexpr std::uint32_t maxThreads = 2;
    constexpr std::uint32_t workers = 1;
    constexpr std::uint64_t contextSize = 4096;
    const std::uint64_t workAreaSize = sceUltUlthreadFactoryGetWorkAreaSize(maxThreads, workers, contextSize);
    CHECK(workAreaSize > 4096);

    std::vector<std::uint64_t> workArea((workAreaSize + 7) / 8, 0);
    FactoryBuffer factory{};
    CHECK(sceUltUlthreadFactoryInitialize(&factory, "ut-factory", maxThreads, workers, contextSize, workArea.data(), nullptr) == Ok);

    void* abstractFactory = nullptr;
    CHECK(sceUltUlthreadFactoryGetFactoryPointer(&factory, &abstractFactory) == Ok && abstractFactory != nullptr);

    std::uint32_t reportedMax = 0;
    CHECK(sceUltAbstractThreadFactoryGetNumMaxThreads(abstractFactory, &reportedMax) == Ok && reportedMax == maxThreads);

    gStarted.store(false, std::memory_order_release);
    gRelease.store(false, std::memory_order_release);
    void* t1 = nullptr;
    void* t2 = nullptr;
    void* t3 = nullptr;
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractFactory, &t1, "u1", ParkedEntry, 77) == Ok);
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractFactory, &t2, "u2", UlthreadOpsEntry, 1) == Ok);
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractFactory, &t3, "u3", UlthreadOpsEntry, 5) == Busy);

    CHECK(sceUltUlthreadFactoryFinalize(&factory) == Busy);
    CHECK(sceUltUlthreadTryJoin(t1, nullptr) == State);
    CHECK(sceUltUlthreadJoin(t1, nullptr) == State);

    std::int32_t status = 0;
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractFactory, t2, &status) == Ok && status == 99);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractFactory, t2, &status) == State);

    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractFactory, &t3, "u3-reuse", UlthreadOpsEntry, 5) == Ok);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractFactory, t3, &status) == Ok && status == 15);

    std::atomic<bool> joinerEntered{false};
    CancelJoinArgs cancelArgs{abstractFactory, t1, &joinerEntered};
    Pthread joiner = nullptr;
    CHECK(scePthreadCreate(&joiner, nullptr, CancelJoinerEntry, &cancelArgs, "u-cancel-join") == 0);
    while (!joinerEntered.load(std::memory_order_acquire)) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(scePthreadCancel(joiner) == 0);
    void* joinerResult = nullptr;
    CHECK(scePthreadJoin(joiner, &joinerResult) == 0);

    gRelease.store(true, std::memory_order_release);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractFactory, t1, &status) == Ok && status == 77);

    std::atomic<void*> selfHandle{nullptr};
    std::atomic<bool> selfJoinDone{false};
    SelfJoinArgs selfArgs{abstractFactory, &selfHandle, &selfJoinDone};
    void* selfThread = nullptr;
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractFactory, &selfThread, "u-self", SelfJoinEntry, reinterpret_cast<std::uintptr_t>(&selfArgs)) == Ok);
    selfHandle.store(selfThread, std::memory_order_release);
    while (!selfJoinDone.load(std::memory_order_acquire)) std::this_thread::yield();
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractFactory, selfThread, &status) == Ok && status == 55);

    CHECK(sceUltUlthreadFactoryFinalize(&factory) == Ok);
    CHECK(sceUltUlthreadFactoryFinalize(&factory) == State);
    CHECK(sceUltAbstractThreadFactoryGetNumMaxThreads(abstractFactory, &reportedMax) == State);
    CHECK(sceUltModuleFinalize() == Ok);
}

void Validation() {
    CHECK(sceUltModuleInitialize() == Ok);
    FactoryBuffer kf{};
    FactoryBuffer uf{};
    alignas(8) std::uint8_t misaligned[300]{};
    alignas(8) std::uint32_t optParam[32]{};
    std::vector<std::uint64_t> workArea((sceUltUlthreadFactoryGetWorkAreaSize(1, 1, 1024) + 7) / 8, 0);

    CHECK(sceUltKernelThreadFactoryInitialize(nullptr, "kf", 1, 0, nullptr) == Null);
    CHECK(sceUltKernelThreadFactoryInitialize(misaligned + 1, "kf", 1, 0, nullptr) == Alignment);
    CHECK(sceUltKernelThreadFactoryInitialize(&kf, "kf", 0, 0, nullptr) == Range);
    CHECK(sceUltKernelThreadFactoryInitialize(&kf, "kf", 1, 4096, nullptr) == Range);
    CHECK(sceUltKernelThreadFactoryInitialize(&kf, "kf", 1, static_cast<std::uint64_t>(std::numeric_limits<unsigned>::max()), nullptr) == Range);
    CHECK(sceUltKernelThreadFactoryInitialize(&kf, "kf", 1, 0, optParam) == Invalid);
    optParam[0] = 0x6C696275;
    optParam[1] = 0x6C746D61;
    optParam[2] = 0x67696300;
    CHECK(sceUltKernelThreadFactoryInitialize(&kf, "kf", 1, 0, reinterpret_cast<std::uint8_t*>(optParam) + 1) == Alignment);
    CHECK(sceUltKernelThreadFactoryInitialize(&kf, "kf", 1, 0, optParam) == Ok);

    kf.bytes[0] = 0x5A;
    CHECK(sceUltKernelThreadFactoryInitialize(&kf, "dup", 2, 0, nullptr) == State);
    CHECK(kf.bytes[0] == 0x5A);

    void* ptr = nullptr;
    CHECK(sceUltUlthreadFactoryGetFactoryPointer(&kf, &ptr) == State);
    CHECK(sceUltUlthreadFactoryFinalize(&kf) == State);

    CHECK(sceUltUlthreadFactoryInitialize(nullptr, "uf", 1, 1, 1024, workArea.data(), nullptr) == Null);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "uf", 1, 1, 1024, nullptr, nullptr) == Null);
    CHECK(sceUltUlthreadFactoryInitialize(misaligned + 1, "uf", 1, 1, 1024, workArea.data(), nullptr) == Alignment);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "uf", 1, 1, 1024, misaligned + 1, nullptr) == Alignment);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "uf", 0, 1, 1024, workArea.data(), nullptr) == Range);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "uf", 1, 0, 1024, workArea.data(), nullptr) == Range);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "uf", 1, 1, 1024, reinterpret_cast<void*>(std::numeric_limits<std::uintptr_t>::max() - 15u), nullptr) == Range);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "uf", 1, 1, 1024, workArea.data(), optParam) == Ok);

    uf.bytes[0] = 0x3C;
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "dup", 1, 1, 1024, workArea.data(), nullptr) == State);
    CHECK(uf.bytes[0] == 0x3C);

    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(&uf, &ptr) == State);
    CHECK(sceUltKernelThreadFactoryFinalize(&uf) == State);

    void* abstractKf = nullptr;
    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(&kf, &abstractKf) == Ok);
    void* thread = nullptr;
    std::uint32_t maxThreads = 0;
    CHECK(sceUltAbstractThreadFactoryGetNumMaxThreads(nullptr, &maxThreads) == Null);
    CHECK(sceUltAbstractThreadFactoryGetNumMaxThreads(abstractKf, nullptr) == Null);
    CHECK(sceUltAbstractThreadFactoryGetNumMaxThreads(misaligned + 1, &maxThreads) == Alignment);
    CHECK(sceUltAbstractThreadFactoryCreateThread(nullptr, &thread, "t", ComputeEntry, 1) == Null);
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractKf, nullptr, "t", ComputeEntry, 1) == Null);
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractKf, &thread, "t", nullptr, 1) == Null);
    CHECK(sceUltAbstractThreadFactoryCreateThread(misaligned + 1, &thread, "t", ComputeEntry, 1) == Alignment);
    CHECK(sceUltAbstractThreadFactoryJoinThread(nullptr, &thread, nullptr) == Null);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractKf, nullptr, nullptr) == Null);
    CHECK(sceUltAbstractThreadFactoryJoinThread(misaligned + 1, &thread, nullptr) == Alignment);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractKf, &thread, nullptr) == State);

    CHECK(sceUltKernelThreadFactoryFinalize(nullptr) == Null);
    CHECK(sceUltKernelThreadFactoryFinalize(misaligned + 1) == Alignment);
    CHECK(sceUltUlthreadFactoryFinalize(nullptr) == Null);
    CHECK(sceUltUlthreadFactoryFinalize(misaligned + 1) == Alignment);
    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(nullptr, &ptr) == Null);
    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(&kf, nullptr) == Null);
    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(misaligned + 1, &ptr) == Alignment);
    CHECK(sceUltUlthreadFactoryGetFactoryPointer(nullptr, &ptr) == Null);
    CHECK(sceUltUlthreadFactoryGetFactoryPointer(&uf, nullptr) == Null);
    CHECK(sceUltUlthreadFactoryGetFactoryPointer(misaligned + 1, &ptr) == Alignment);

    CHECK(sceUltKernelThreadFactoryFinalize(&kf) == Ok);
    CHECK(sceUltUlthreadFactoryFinalize(&uf) == Ok);
    CHECK(sceUltModuleFinalize() == Ok);
}

void GuestPointers() {
    CHECK(sceUltModuleInitialize() == Ok);
    auto* badPtr = reinterpret_cast<void*>(0x10);
    auto* badName = reinterpret_cast<const char*>(0x10);
    auto* badOutPtr = reinterpret_cast<void**>(0x10);
    auto* badMax = reinterpret_cast<std::uint32_t*>(0x10);
    auto* badStatus = reinterpret_cast<std::int32_t*>(0x10);

    FactoryBuffer kf{};
    FactoryBuffer uf{};
    std::vector<std::uint64_t> workArea((sceUltUlthreadFactoryGetWorkAreaSize(1, 1, 1024) + 7) / 8, 0);

    errno = 71;
    CHECK(sceUltKernelThreadFactoryInitialize(badPtr, "kf", 1, 0, nullptr) == Null);
    CHECK(errno == 71);
    CHECK(sceUltKernelThreadFactoryInitialize(&kf, badName, 1, 0, nullptr) == Null);
    CHECK(errno == 71);
    CHECK(sceUltKernelThreadFactoryInitialize(&kf, "kf", 1, 0, badPtr) == Null);
    CHECK(errno == 71);

    CHECK(sceUltUlthreadFactoryInitialize(badPtr, "uf", 1, 1, 1024, workArea.data(), nullptr) == Null);
    CHECK(errno == 71);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "uf", 1, 1, 1024, badPtr, nullptr) == Null);
    CHECK(errno == 71);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, badName, 1, 1, 1024, workArea.data(), nullptr) == Null);
    CHECK(errno == 71);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "uf", 1, 1, 1024, workArea.data(), badPtr) == Null);
    CHECK(errno == 71);

    CHECK(sceUltKernelThreadFactoryInitialize(&kf, "kf", 1, 0, nullptr) == Ok);
    CHECK(sceUltUlthreadFactoryInitialize(&uf, "uf", 1, 1, 1024, workArea.data(), nullptr) == Ok);

    errno = 71;
    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(&kf, badOutPtr) == Null);
    CHECK(errno == 71);
    CHECK(sceUltUlthreadFactoryGetFactoryPointer(&uf, badOutPtr) == Null);
    CHECK(errno == 71);

    void* abstractKf = nullptr;
    void* abstractUf = nullptr;
    CHECK(sceUltKernelThreadFactoryGetFactoryPointer(&kf, &abstractKf) == Ok);
    CHECK(sceUltUlthreadFactoryGetFactoryPointer(&uf, &abstractUf) == Ok);

    errno = 71;
    CHECK(sceUltAbstractThreadFactoryGetNumMaxThreads(abstractKf, badMax) == Null);
    CHECK(errno == 71);
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractKf, badOutPtr, "t", ComputeEntry, 1) == Null);
    CHECK(errno == 71);
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractKf, &abstractUf, badName, ComputeEntry, 1) == Null);
    CHECK(errno == 71);
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractUf, badOutPtr, "t", ComputeEntry, 1) == Null);
    CHECK(errno == 71);

    void* kThread = nullptr;
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractKf, &kThread, "k-unwritable", ComputeEntry, 3) == Ok);
    errno = 71;
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractKf, kThread, badStatus) == Null);
    CHECK(errno == 71);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractKf, kThread, nullptr) == State);

    void* uThread = nullptr;
    CHECK(sceUltAbstractThreadFactoryCreateThread(abstractUf, &uThread, "u-unwritable", ComputeEntry, 4) == Ok);
    errno = 71;
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractUf, uThread, badStatus) == Null);
    CHECK(errno == 71);
    CHECK(sceUltAbstractThreadFactoryJoinThread(abstractUf, uThread, nullptr) == State);

    CHECK(sceUltKernelThreadFactoryFinalize(&kf) == Ok);
    CHECK(sceUltUlthreadFactoryFinalize(&uf) == Ok);
    CHECK(sceUltModuleFinalize() == Ok);
}

}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    if (std::strcmp(argv[1], "module-lifecycle") == 0) ModuleLifecycle();
    else if (std::strcmp(argv[1], "kernel-factory") == 0) KernelFactory();
    else if (std::strcmp(argv[1], "ulthread-factory") == 0) UlthreadFactory();
    else if (std::strcmp(argv[1], "validation") == 0) Validation();
    else if (std::strcmp(argv[1], "guest-pointers") == 0) GuestPointers();
    else CHECK(false);
    return 0;
}
