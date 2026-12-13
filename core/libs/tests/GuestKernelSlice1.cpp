#include "prx/libkernel/include/Api.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libkernel/File/include/FileFlags.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#include "SceTypes.hpp"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

static void Require(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "GuestKernelSlice1 failed at line %d\n", line);
        std::abort();
    }
}

#define Check(value) Require((value), __LINE__)

static std::string UniqueTag() {
    return std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

static std::uint64_t ThreadCpuNanos() {
#ifdef _WIN32
    FILETIME creation{};
    FILETIME exitTime{};
    FILETIME kernel{};
    FILETIME user{};
    if (!GetThreadTimes(GetCurrentThread(), &creation, &exitTime, &kernel, &user)) {
        return 0;
    }
    const auto to100ns = [](const FILETIME& ft) -> std::uint64_t {
        return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    };
    return (to100ns(kernel) + to100ns(user)) * 100ULL;
#else
    timespec ts{};
    if (::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) {
        return 0;
    }
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000000000ULL + static_cast<std::uint64_t>(ts.tv_nsec);
#endif
}

static void CheckAioExports() {
    KernelAioResult results[2]{{-1, 0}, {-1, 0}};
    KernelAioRwRequest requests[2]{{0, 0, nullptr, &results[0], -1}, {0, 0, nullptr, &results[1], -1}};
    std::int32_t ids[2]{0, 0};
    Check(sceKernelAioSubmitReadCommandsMultiple(requests, 2, 1, ids) == 0);
    Check(ids[0] > 0 && ids[1] > 0 && ids[0] != ids[1]);

    std::int32_t states[2]{0, 0};
    Check(sceKernelAioPollRequests(ids, 2, states) == 0);
    Check(states[0] == 3 && states[1] == 3);

    std::int32_t singleCancel = 0;
    Check(sceKernelAioCancelRequest(ids[0], &singleCancel) == 0);
    Check(singleCancel == 3);

    std::int32_t batchCancel[2]{0, 0};
    Check(sceKernelAioCancelRequests(ids, 2, batchCancel) == 0);
    Check(batchCancel[0] == 3 && batchCancel[1] == 3);

    std::int32_t singleDelete = -1;
    Check(sceKernelAioDeleteRequest(ids[0], &singleDelete) == 0);
    Check(singleDelete == 0);

    std::int32_t batchDelete[2]{-1, -1};
    Check(sceKernelAioDeleteRequests(ids, 2, batchDelete) == 0);
    Check(batchDelete[0] == SCE_KERNEL_ERROR_ESRCH && batchDelete[1] == 0);

    std::int32_t missingState = 0;
    Check(sceKernelAioPollRequests(ids, 1, &missingState) == 0);
    Check(missingState == SCE_KERNEL_ERROR_ESRCH);
}

static void CheckFileOpenAndSeek() {
    const auto base = std::filesystem::path("anyps5-slice1-" + UniqueTag());
    std::filesystem::create_directories(base);
    const auto filePath = base / "data.bin";
    const auto createdPath = base / "created.bin";

    const int createdFd = creat_nid_postfix(createdPath.string().c_str(), 0644);
    Check(createdFd >= 0);
    Check(close_nid_postfix(createdFd) == 0);

    {
        std::ofstream out(filePath, std::ios::binary);
        out << "hello world";
        Check(static_cast<bool>(out));
    }

    const int readFd = _open_nid_postfix(filePath.string().c_str(), 0x0000);
    Check(readFd >= 0);
    Check(sceKernelLseek(readFd, 0, 3) == 0);
    Check(sceKernelLseek(readFd, 0, 4) == 11);
    Check(lseek_nid_postfix(readFd, 5, 3) == 5);
    Check(lseek_nid_postfix(readFd, 5, 4) == 11);
    Check(sceKernelLseek(readFd, 11, 3) == SCE_KERNEL_ERROR_ENXIO);
    Check(sceKernelLseek(readFd, 11, 4) == SCE_KERNEL_ERROR_ENXIO);
    Check(sceKernelLseek(readFd, -1, 3) == SCE_KERNEL_ERROR_ENXIO);
    *__error_nid_postfix() = 0;
    Check(lseek_nid_postfix(readFd, 11, 3) == -1 && *__error_nid_postfix() == 6);
    Check(sceKernelClose(readFd) == 0);

    const int truncLockFd = open_nid_postfix(filePath.string().c_str(), 0x0000 | 0x0400 | 0x0020, 0);
    Check(truncLockFd >= 0);
    Check(sceKernelLseek(truncLockFd, 0, 2) == 0);
    Check(sceKernelClose(truncLockFd) == 0);

    const auto racePath = base / "race-a.bin";
    const auto replacementPath = base / "race-b.bin";
    {
        std::ofstream out(racePath, std::ios::binary);
        out << "original-data";
        Check(static_cast<bool>(out));
    }
    {
        std::ofstream out(replacementPath, std::ios::binary);
        out << "replacement";
        Check(static_cast<bool>(out));
    }
    const int holderFd = open_nid_postfix(racePath.string().c_str(), 0x0000 | 0x0020, 0);
    Check(holderFd >= 0);
    std::atomic<bool> openerStarted{false};
    int racedFd = -1;
    std::thread opener([&] {
        openerStarted.store(true);
        racedFd = open_nid_postfix(racePath.string().c_str(), 0x0000 | 0x0400 | 0x0020, 0);
    });
    while (!openerStarted.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    Check(sceKernelRename(replacementPath.string().c_str(), racePath.string().c_str()) == 0);
    Check(sceKernelClose(holderFd) == 0);
    opener.join();
    Check(racedFd >= 0);
    Check(sceKernelLseek(racedFd, 0, 2) == 0);
    Check(sceKernelClose(racedFd) == 0);
    {
        std::ifstream in(racePath, std::ios::binary);
        std::string contents;
        in >> contents;
        Check(contents == "replacement");
    }

    const int randFd = sceKernelOpen("/dev/urandom", 0x0000 | 0x0010, 0);
    Check(randFd >= 0);
    const int randSharedFd = sceKernelOpen("/dev/urandom", 0x0000 | 0x0010 | 0x0004, 0);
    Check(randSharedFd >= 0);
    Check(sceKernelOpen("/dev/urandom", 0x0000 | 0x0020 | 0x0004, 0) == SCE_KERNEL_ERROR_EAGAIN);
    Check(sceKernelLseek(randFd, 0, 3) == SCE_KERNEL_ERROR_ENOTTY);
    Check(sceKernelClose(randSharedFd) == 0);
    Check(sceKernelClose(randFd) == 0);
    const int randExFd = sceKernelOpen("/dev/urandom", 0x0000 | 0x0020 | 0x0004, 0);
    Check(randExFd >= 0);
    Check(sceKernelClose(randExFd) == 0);

    const int dirFd = sceKernelOpen(base.string().c_str(), 0x0000 | 0x20000, 0);
    Check(dirFd >= 0);
    Check(sceKernelLseek(dirFd, 0, 3) == SCE_KERNEL_ERROR_ENOTTY);
    Check(sceKernelLseek(dirFd, 0, 4) == SCE_KERNEL_ERROR_ENOTTY);
    Check(sceKernelClose(dirFd) == 0);

    const int nullFd = sceKernelOpen("/dev/null", 0x0000, 0);
    Check(nullFd >= 0);
    Check(sceKernelLseek(nullFd, 0, 3) == SCE_KERNEL_ERROR_ENOTTY);
    Check(sceKernelClose(nullFd) == 0);

    std::filesystem::remove_all(base);
}

static void CheckSocketOptionsAndPoll() {
    int streamPair[2]{-1, -1};
    Check(socketpair_nid_postfix(1, 1, 0, streamPair) == 0);

    int enable = 1;
    bool localCredsSetThrew = false;
    try {
        setsockopt_nid_postfix(streamPair[0], 0, 2, &enable, sizeof(enable));
    } catch (const std::runtime_error&) {
        localCredsSetThrew = true;
    }
    Check(localCredsSetThrew);

    int outVal = -1;
    std::uint32_t outLen = sizeof(outVal);
    Check(getsockopt_nid_postfix(streamPair[0], 0, 2, &outVal, &outLen) == 0);
    Check(outVal == 0 && outLen == sizeof(outVal));

    enable = 1;
    Check(_setsockopt_nid_postfix(streamPair[0], 0, 4, &enable, sizeof(enable)) == 0);
    outLen = sizeof(outVal);
    Check(_getsockopt_nid_postfix(streamPair[0], 0, 4, &outVal, &outLen) == 0);
    Check(outVal == 1);

    unsigned char xucred[76]{};
    std::uint32_t xucredLen = sizeof(xucred);
    Check(getsockopt_nid_postfix(streamPair[0], 0, 1, xucred, &xucredLen) == 0);
    Check(xucredLen == sizeof(xucred));

#ifndef _WIN32
    int carrier[2]{-1, -1};
    Check(socketpair_nid_postfix(1, 1, 0, carrier) == 0);
    std::vector<unsigned char> control(24, 0);
    const std::uint32_t cmsgLen = 20;
    const int cmsgLevel = 0xffff;
    const int cmsgType = 1;
    std::memcpy(control.data(), &cmsgLen, sizeof(cmsgLen));
    std::memcpy(control.data() + 4, &cmsgLevel, sizeof(cmsgLevel));
    std::memcpy(control.data() + 8, &cmsgType, sizeof(cmsgType));
    std::memcpy(control.data() + 16, &streamPair[0], sizeof(streamPair[0]));
    char token = 'p';
    KernelIovec sendVec{&token, 1};
    GuestMsghdr sendHdr{};
    sendHdr.iov = &sendVec;
    sendHdr.iovLength = 1;
    sendHdr.control = control.data();
    sendHdr.controlLength = static_cast<std::uint32_t>(control.size());
    Check(sendmsg_nid_postfix(carrier[0], &sendHdr, 0) == 1);

    char recvToken = 0;
    std::vector<unsigned char> recvControl(64, 0);
    KernelIovec recvVec{&recvToken, 1};
    GuestMsghdr recvHdr{};
    recvHdr.iov = &recvVec;
    recvHdr.iovLength = 1;
    recvHdr.control = recvControl.data();
    recvHdr.controlLength = static_cast<std::uint32_t>(recvControl.size());
    Check(recvmsg_nid_postfix(carrier[1], &recvHdr, 0) == 1 && recvToken == 'p');
    Check(recvHdr.controlLength >= 20);
    int transferredFd = -1;
    std::memcpy(&transferredFd, recvControl.data() + 16, sizeof(transferredFd));
    Check(transferredFd >= 0);

    unsigned char transferredCred[76]{};
    std::uint32_t transferredCredLen = sizeof(transferredCred);
    Check(getsockopt_nid_postfix(transferredFd, 0, 1, transferredCred, &transferredCredLen) == 0);
    Check(transferredCredLen == sizeof(transferredCred) && std::memcmp(xucred, transferredCred, sizeof(xucred)) == 0);
    Check(close_nid_postfix(transferredFd) == 0);
    Check(close_nid_postfix(carrier[0]) == 0);
    Check(close_nid_postfix(carrier[1]) == 0);
#endif

    Check(close_nid_postfix(streamPair[0]) == 0);
    Check(close_nid_postfix(streamPair[1]) == 0);

    int dgramPair[2]{-1, -1};
    Check(socketpair_nid_postfix(1, 2, 0, dgramPair) == 0);

    xucredLen = sizeof(xucred);
    *__error_nid_postfix() = 0;
    Check(getsockopt_nid_postfix(dgramPair[0], 0, 1, xucred, &xucredLen) == -1 && *__error_nid_postfix() == 22);

    int lowat = 4;
    Check(setsockopt_nid_postfix(dgramPair[0], 0xffff, 0x1004, &lowat, sizeof(lowat)) == 0);

    const char twoBytes[2]{'a', 'b'};
    Check(sendto_nid_postfix(dgramPair[1], twoBytes, 2, 0, nullptr, 0) == 2);

    GuestPollDescriptor pfd{dgramPair[0], 0x2001, 0};
    bool dgramPollThrew = false;
    try {
        poll_nid_postfix(&pfd, 1, 0);
    } catch (const std::runtime_error&) {
        dgramPollThrew = true;
    }
    Check(dgramPollThrew);

    Check(close_nid_postfix(dgramPair[0]) == 0);
    Check(close_nid_postfix(dgramPair[1]) == 0);
}

static void CheckEqueueReadWrite() {
    const auto base = std::filesystem::path("anyps5-slice1-eq-" + UniqueTag());
    std::filesystem::create_directories(base);
    const auto filePath = base / "file.bin";
    {
        std::ofstream out(filePath, std::ios::binary);
        out << "abcdef";
        Check(static_cast<bool>(out));
    }

    KernelEqueue eq = 0;
    Check(sceKernelCreateEqueue(&eq, "slice1") == 0 && eq != 0);

    const int fileFd = sceKernelOpen(filePath.string().c_str(), SCE_KERNEL_O_RDWR, 0);
    Check(fileFd >= 0);
    Check(sceKernelAddReadEvent(eq, fileFd, 64, reinterpret_cast<void*>(0x100)) == 0);
    Check(sceKernelAddWriteEvent(eq, fileFd, 64, reinterpret_cast<void*>(0x200)) == 0);

    KernelEvent events[4]{};
    int count = 0;
    KernelUseconds timeout = 50000;
    Check(sceKernelWaitEqueue(eq, events, 4, &count, &timeout) == 0 && count >= 1);

    const int dirFd = sceKernelOpen(base.string().c_str(), 0x0000 | 0x20000, 0);
    Check(dirFd >= 0);
    Check(sceKernelAddReadEvent(eq, dirFd, 1, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Check(sceKernelAddWriteEvent(eq, dirFd, 1, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Check(sceKernelAddReadEvent(0, dirFd, 1, nullptr) == SCE_KERNEL_ERROR_EBADF);
    Check(sceKernelClose(dirFd) == 0);

    int streamPair[2]{-1, -1};
    Check(socketpair_nid_postfix(1, 1, 0, streamPair) == 0);
    Check(sceKernelAddReadEvent(eq, streamPair[0], 4, reinterpret_cast<void*>(0x300)) == 0);
    const auto hugeSize = static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()) + 100u;
    Check(sceKernelAddWriteEvent(eq, streamPair[0], hugeSize, reinterpret_cast<void*>(0x400)) == 0);
    KernelEqueue streamEq = 0;
    Check(sceKernelCreateEqueue(&streamEq, "slice1-stream") == 0 && streamEq != 0);
    Check(sceKernelAddWriteEvent(streamEq, streamPair[0], hugeSize, reinterpret_cast<void*>(0x401)) == 0);
    KernelEvent streamEvents[2]{};
    int streamCount = 0;
    KernelUseconds streamSpinTimeout = 80000;
    const auto streamWallStart = std::chrono::steady_clock::now();
    const std::uint64_t streamCpuStart = ThreadCpuNanos();
    Check(sceKernelWaitEqueue(streamEq, streamEvents, 2, &streamCount, &streamSpinTimeout) == SCE_KERNEL_ERROR_ETIMEDOUT);
    const std::uint64_t streamCpuElapsed = ThreadCpuNanos() - streamCpuStart;
    const auto streamWallElapsed = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - streamWallStart).count());
    Check(streamWallElapsed >= 60000000ULL);
    Check(streamCpuElapsed * 2 < streamWallElapsed);
    Check(sceKernelDeleteWriteEvent(streamEq, streamPair[0]) == 0);
    Check(sceKernelDeleteEqueue(streamEq) == 0);
    Check(close_nid_postfix(streamPair[0]) == 0);
    Check(close_nid_postfix(streamPair[1]) == 0);

    int dgramPair[2]{-1, -1};
    Check(socketpair_nid_postfix(1, 2, 0, dgramPair) == 0);
    bool dgramReadThrew = false;
    try {
        sceKernelAddReadEvent(eq, dgramPair[0], 4, reinterpret_cast<void*>(0x500));
    } catch (const std::runtime_error&) {
        dgramReadThrew = true;
    }
    Check(dgramReadThrew);
    KernelEqueue dgramEq = 0;
    Check(sceKernelCreateEqueue(&dgramEq, "slice1-dgram") == 0 && dgramEq != 0);
    Check(sceKernelAddWriteEvent(dgramEq, dgramPair[0], 4, reinterpret_cast<void*>(0x501)) == 0);
    KernelEvent dgramEvents[2]{};
    int dgramCount = 0;
    KernelUseconds dgramTimeout = 50000;
    Check(sceKernelWaitEqueue(dgramEq, dgramEvents, 2, &dgramCount, &dgramTimeout) == 0);
    Check(dgramCount == 1 && dgramEvents[0].ident == static_cast<std::uintptr_t>(dgramPair[0]) && dgramEvents[0].data >= 4 && dgramEvents[0].udata == reinterpret_cast<void*>(0x501));
    Check(sceKernelAddWriteEvent(dgramEq, dgramPair[0], hugeSize, reinterpret_cast<void*>(0x502)) == 0);
    KernelUseconds spinTimeout = 80000;
    const auto wallStart = std::chrono::steady_clock::now();
    const std::uint64_t cpuStart = ThreadCpuNanos();
    Check(sceKernelWaitEqueue(dgramEq, dgramEvents, 2, &dgramCount, &spinTimeout) == SCE_KERNEL_ERROR_ETIMEDOUT);
    const std::uint64_t cpuElapsed = ThreadCpuNanos() - cpuStart;
    const auto wallElapsed = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - wallStart).count());
    Check(wallElapsed >= 60000000ULL);
    Check(cpuElapsed * 2 < wallElapsed);
    std::atomic<bool> waiterReady{false};
    std::thread updater([&] {
        while (!waiterReady.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        Check(sceKernelAddWriteEvent(dgramEq, dgramPair[0], 4, reinterpret_cast<void*>(0x503)) == 0);
    });
    KernelUseconds wakeTimeout = 500000;
    waiterReady.store(true);
    Check(sceKernelWaitEqueue(dgramEq, dgramEvents, 2, &dgramCount, &wakeTimeout) == 0);
    updater.join();
    Check(dgramCount == 1 && dgramEvents[0].ident == static_cast<std::uintptr_t>(dgramPair[0]) && dgramEvents[0].data >= 4 && dgramEvents[0].udata == reinterpret_cast<void*>(0x503));
    Check(sceKernelDeleteWriteEvent(dgramEq, dgramPair[0]) == 0);
    Check(sceKernelDeleteEqueue(dgramEq) == 0);
    Check(close_nid_postfix(dgramPair[0]) == 0);
    Check(close_nid_postfix(dgramPair[1]) == 0);

    Check(sceKernelClose(fileFd) == 0);
    Check(sceKernelDeleteEqueue(eq) == 0);
    std::filesystem::remove_all(base);
}

static void CheckCpusetGetid() {
    int setid = 99;
    *__error_nid_postfix() = 0;
    Check(cpuset_getid_nid_postfix(2, 5, -1, &setid) == -1 && *__error_nid_postfix() == 3);
    Check(setid == 99);
    *__error_nid_postfix() = 0;
    Check(cpuset_getid_nid_postfix(1, 5, 1, &setid) == -1 && *__error_nid_postfix() == 3);
}

int main() {
    CheckAioExports();
    CheckFileOpenAndSeek();
    CheckSocketOptionsAndPoll();
    CheckEqueueReadWrite();
    CheckCpusetGetid();
    return 0;
}
