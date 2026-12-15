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
#ifdef __linux__
#include <dirent.h>
#endif
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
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
#ifndef _WIN32
    struct stat originalRaceStat{};
    Check(::stat(racePath.string().c_str(), &originalRaceStat) == 0);
    const auto hasDistinctOpenOriginalFd = [&] {
#ifdef __linux__
        DIR* dir = ::opendir("/proc/self/fd");
        if (dir == nullptr) return false;
        bool matched = false;
        while (const dirent* entry = ::readdir(dir)) {
            if (entry->d_name[0] == '.') continue;
            char* endPtr = nullptr;
            const long parsed = std::strtol(entry->d_name, &endPtr, 10);
            if (endPtr == entry->d_name || *endPtr != '\0' || parsed < 0 || parsed == holderFd) continue;
            struct stat fdStat{};
            if (::fstat(static_cast<int>(parsed), &fdStat) == 0 &&
                fdStat.st_dev == originalRaceStat.st_dev &&
                fdStat.st_ino == originalRaceStat.st_ino) {
                matched = true;
                break;
            }
        }
        ::closedir(dir);
        return matched;
#else
        for (int candidate = 0; candidate < 1024; ++candidate) {
            if (candidate == holderFd) continue;
            struct stat fdStat{};
            if (::fstat(candidate, &fdStat) == 0 &&
                fdStat.st_dev == originalRaceStat.st_dev &&
                fdStat.st_ino == originalRaceStat.st_ino) {
                return true;
            }
        }
        return false;
#endif
    };
#endif
    std::atomic<bool> openerStarted{false};
    int racedFd = -1;
    std::thread opener([&] {
        openerStarted.store(true);
        racedFd = open_nid_postfix(racePath.string().c_str(), 0x0000 | 0x0400 | 0x0020, 0);
    });
    while (!openerStarted.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
#ifndef _WIN32
    const auto raceDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool openerHeldOriginal = false;
    while (std::chrono::steady_clock::now() < raceDeadline) {
        if (hasDistinctOpenOriginalFd()) {
            openerHeldOriginal = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!openerHeldOriginal) {
        std::fprintf(stderr, "GuestKernelSlice1 rename race timed out waiting for opener to open original inode\n");
        std::abort();
    }
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
#endif
    Check(sceKernelRename(replacementPath.string().c_str(), racePath.string().c_str()) == 0);
    Check(sceKernelClose(holderFd) == 0);
    opener.join();
    if (racedFd < 0) {
        std::fprintf(stderr, "GuestKernelSlice1 rename race opener failed before lock acquisition\n");
        std::abort();
    }
    if (sceKernelLseek(racedFd, 0, 2) != 0) {
        std::fprintf(stderr, "GuestKernelSlice1 rename race failed to truncate locked descriptor\n");
        std::abort();
    }
    Check(sceKernelClose(racedFd) == 0);
    {
        std::ifstream in(racePath, std::ios::binary);
        std::string contents;
        in >> contents;
        if (contents != "replacement") {
            std::fprintf(stderr, "GuestKernelSlice1 rename race observed unexpected replacement contents '%s'\n", contents.c_str());
            std::abort();
        }
    }

    const auto readOnlyCreatePath = base / "readonly-empty.bin";
    const int roEmptyFd = open_nid_postfix(readOnlyCreatePath.string().c_str(), 0x0000 | 0x0200 | 0x0400 | 0x0020, 0444);
    Check(roEmptyFd >= 0);
    Check(sceKernelLseek(roEmptyFd, 0, 2) == 0);
    Check(sceKernelClose(roEmptyFd) == 0);
    std::filesystem::permissions(readOnlyCreatePath, std::filesystem::perms::owner_write, std::filesystem::perm_options::add);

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

    int transferredConnWait = -1;
    std::uint32_t transferredConnLen = sizeof(transferredConnWait);
    Check(getsockopt_nid_postfix(transferredFd, 0, 4, &transferredConnWait, &transferredConnLen) == 0);
    Check(transferredConnWait == 1 && transferredConnLen == sizeof(transferredConnWait));
    int disableConnWait = 0;
    Check(setsockopt_nid_postfix(transferredFd, 0, 4, &disableConnWait, sizeof(disableConnWait)) == 0);
    outLen = sizeof(outVal);
    outVal = -1;
    Check(getsockopt_nid_postfix(streamPair[0], 0, 4, &outVal, &outLen) == 0);
    Check(outVal == 0);

    Check(close_nid_postfix(transferredFd) == 0);
    Check(close_nid_postfix(carrier[0]) == 0);
    Check(close_nid_postfix(carrier[1]) == 0);

    auto sendPassedFd = [](int carrierFd, char tag, int fdToPass) {
        std::vector<unsigned char> ctrl(24, 0);
        const std::uint32_t len = 20;
        const int level = 0xffff;
        const int type = 1;
        std::memcpy(ctrl.data(), &len, sizeof(len));
        std::memcpy(ctrl.data() + 4, &level, sizeof(level));
        std::memcpy(ctrl.data() + 8, &type, sizeof(type));
        std::memcpy(ctrl.data() + 16, &fdToPass, sizeof(fdToPass));
        KernelIovec vec{&tag, 1};
        GuestMsghdr hdr{};
        hdr.iov = &vec;
        hdr.iovLength = 1;
        hdr.control = ctrl.data();
        hdr.controlLength = static_cast<std::uint32_t>(ctrl.size());
        for (;;) {
            *__error_nid_postfix() = 0;
            const auto sent = sendmsg_nid_postfix(carrierFd, &hdr, 0);
            if (sent == 1) break;
            Check(sent == -1 && *__error_nid_postfix() == 55);
            std::this_thread::yield();
        }
    };

    int noCtrlCarrier[2]{-1, -1};
    Check(socketpair_nid_postfix(1, 2, 0, noCtrlCarrier) == 0);
    int droppedPair[2]{-1, -1};
    int keptPair[2]{-1, -1};
    Check(socketpair_nid_postfix(1, 1, 0, droppedPair) == 0);
    Check(socketpair_nid_postfix(1, 1, 0, keptPair) == 0);
    int enableDropped = 1;
    Check(setsockopt_nid_postfix(droppedPair[0], 0, 4, &enableDropped, sizeof(enableDropped)) == 0);
    unsigned char keptCred[76]{};
    std::uint32_t keptCredLen = sizeof(keptCred);
    Check(getsockopt_nid_postfix(keptPair[0], 0, 1, keptCred, &keptCredLen) == 0);
    Check(keptCredLen == sizeof(keptCred));

    sendPassedFd(noCtrlCarrier[0], 'd', droppedPair[0]);
    char droppedTag = 0;
    KernelIovec noCtrlVec{&droppedTag, 1};
    GuestMsghdr noCtrlHdr{};
    noCtrlHdr.iov = &noCtrlVec;
    noCtrlHdr.iovLength = 1;
    Check(recvmsg_nid_postfix(noCtrlCarrier[1], &noCtrlHdr, 0) == 1 && droppedTag == 'd');

    sendPassedFd(noCtrlCarrier[0], 'k', keptPair[0]);
    char keptTag = 0;
    std::vector<unsigned char> keptRecvCtrl(64, 0);
    KernelIovec keptRecvVec{&keptTag, 1};
    GuestMsghdr keptRecvHdr{};
    keptRecvHdr.iov = &keptRecvVec;
    keptRecvHdr.iovLength = 1;
    keptRecvHdr.control = keptRecvCtrl.data();
    keptRecvHdr.controlLength = static_cast<std::uint32_t>(keptRecvCtrl.size());
    Check(recvmsg_nid_postfix(noCtrlCarrier[1], &keptRecvHdr, 0) == 1 && keptTag == 'k');
    Check(keptRecvHdr.controlLength >= 20);
    int receivedKeptFd = -1;
    std::memcpy(&receivedKeptFd, keptRecvCtrl.data() + 16, sizeof(receivedKeptFd));
    Check(receivedKeptFd >= 0);

    int receivedKeptConnWait = -1;
    std::uint32_t receivedKeptConnLen = sizeof(receivedKeptConnWait);
    Check(getsockopt_nid_postfix(receivedKeptFd, 0, 4, &receivedKeptConnWait, &receivedKeptConnLen) == 0);
    Check(receivedKeptConnWait == 0 && receivedKeptConnLen == sizeof(receivedKeptConnWait));
    unsigned char receivedKeptCred[76]{};
    std::uint32_t receivedKeptCredLen = sizeof(receivedKeptCred);
    Check(getsockopt_nid_postfix(receivedKeptFd, 0, 1, receivedKeptCred, &receivedKeptCredLen) == 0);
    Check(receivedKeptCredLen == sizeof(receivedKeptCred) && std::memcmp(keptCred, receivedKeptCred, sizeof(keptCred)) == 0);

    int enableKept = 1;
    Check(setsockopt_nid_postfix(receivedKeptFd, 0, 4, &enableKept, sizeof(enableKept)) == 0);
    int keptSourceConnWait = -1;
    std::uint32_t keptSourceConnLen = sizeof(keptSourceConnWait);
    Check(getsockopt_nid_postfix(keptPair[0], 0, 4, &keptSourceConnWait, &keptSourceConnLen) == 0);
    Check(keptSourceConnWait == 1);
    int disableKept = 0;
    Check(setsockopt_nid_postfix(receivedKeptFd, 0, 4, &disableKept, sizeof(disableKept)) == 0);
    int droppedSourceConnWait = -1;
    std::uint32_t droppedSourceConnLen = sizeof(droppedSourceConnWait);
    Check(getsockopt_nid_postfix(droppedPair[0], 0, 4, &droppedSourceConnWait, &droppedSourceConnLen) == 0);
    Check(droppedSourceConnWait == 1);

    Check(close_nid_postfix(receivedKeptFd) == 0);
    Check(close_nid_postfix(droppedPair[0]) == 0);
    Check(close_nid_postfix(droppedPair[1]) == 0);
    Check(close_nid_postfix(keptPair[0]) == 0);
    Check(close_nid_postfix(keptPair[1]) == 0);
    Check(close_nid_postfix(noCtrlCarrier[0]) == 0);
    Check(close_nid_postfix(noCtrlCarrier[1]) == 0);

    int concurrentCarrier[2]{-1, -1};
    Check(socketpair_nid_postfix(1, 2, 0, concurrentCarrier) == 0);
    int pairA[2]{-1, -1};
    int pairB[2]{-1, -1};
    Check(socketpair_nid_postfix(1, 1, 0, pairA) == 0);
    Check(socketpair_nid_postfix(1, 2, 0, pairB) == 0);
    int enableA = 1;
    Check(setsockopt_nid_postfix(pairA[0], 0, 4, &enableA, sizeof(enableA)) == 0);
    unsigned char pairACred[76]{};
    std::uint32_t pairACredLen = sizeof(pairACred);
    Check(getsockopt_nid_postfix(pairA[0], 0, 1, pairACred, &pairACredLen) == 0);
    Check(pairACredLen == sizeof(pairACred));

    constexpr int perSenderCount = 32;
    std::atomic<int> readySenders{0};
    std::atomic<bool> startSenders{false};
    auto senderWorker = [&](char tag, int fdToPass) {
        readySenders.fetch_add(1, std::memory_order_acq_rel);
        while (!startSenders.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (int i = 0; i < perSenderCount; ++i) {
            sendPassedFd(concurrentCarrier[0], tag, fdToPass);
        }
    };
    std::thread senderA(senderWorker, 'A', pairA[0]);
    std::thread senderB(senderWorker, 'B', pairB[0]);
    while (readySenders.load(std::memory_order_acquire) < 2) {
        std::this_thread::yield();
    }
    startSenders.store(true, std::memory_order_release);

    int seenA = 0;
    int seenB = 0;
    for (int i = 0; i < perSenderCount * 2; ++i) {
        char tag = 0;
        std::vector<unsigned char> msgCtrl(64, 0);
        KernelIovec msgVec{&tag, 1};
        GuestMsghdr msgHdr{};
        msgHdr.iov = &msgVec;
        msgHdr.iovLength = 1;
        msgHdr.control = msgCtrl.data();
        msgHdr.controlLength = static_cast<std::uint32_t>(msgCtrl.size());
        Check(recvmsg_nid_postfix(concurrentCarrier[1], &msgHdr, 0) == 1);
        Check(msgHdr.controlLength >= 20);
        int rxFd = -1;
        std::memcpy(&rxFd, msgCtrl.data() + 16, sizeof(rxFd));
        Check(rxFd >= 0);
        int rxConnWait = -1;
        std::uint32_t rxConnLen = sizeof(rxConnWait);
        Check(getsockopt_nid_postfix(rxFd, 0, 4, &rxConnWait, &rxConnLen) == 0);
        Check(rxConnLen == sizeof(rxConnWait));
        unsigned char rxCred[76]{};
        std::uint32_t rxCredLen = sizeof(rxCred);
        if (tag == 'A') {
            Check(rxConnWait == 1);
            Check(getsockopt_nid_postfix(rxFd, 0, 1, rxCred, &rxCredLen) == 0);
            Check(rxCredLen == sizeof(rxCred) && std::memcmp(pairACred, rxCred, sizeof(pairACred)) == 0);
            ++seenA;
        } else {
            Check(tag == 'B');
            Check(rxConnWait == 0);
            *__error_nid_postfix() = 0;
            Check(getsockopt_nid_postfix(rxFd, 0, 1, rxCred, &rxCredLen) == -1 && *__error_nid_postfix() == 22);
            ++seenB;
        }
        Check(close_nid_postfix(rxFd) == 0);
    }
    senderA.join();
    senderB.join();
    Check(seenA == perSenderCount && seenB == perSenderCount);

    Check(close_nid_postfix(pairA[0]) == 0);
    Check(close_nid_postfix(pairA[1]) == 0);
    Check(close_nid_postfix(pairB[0]) == 0);
    Check(close_nid_postfix(pairB[1]) == 0);
    Check(close_nid_postfix(concurrentCarrier[0]) == 0);
    Check(close_nid_postfix(concurrentCarrier[1]) == 0);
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
