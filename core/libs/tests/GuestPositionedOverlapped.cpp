#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libkernel/File/include/FileFlags.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#include "prx/libc/include/PreciseWait.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "SceTypes.hpp"
#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace {

void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "Positioned overlapped check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

void DeleteAioRequest(std::int32_t id) {
    std::int32_t removed = -1;
    Require(sceKernelAioDeleteRequest(id, &removed) == 0 && removed == 0);
}

void CheckConcurrentPositionedAndAio(const std::filesystem::path& root) {
    const auto file = root / "concurrent.bin";
    constexpr std::size_t BlockBytes = 4096;
    constexpr std::size_t TotalBlocks = 16;
    {
        std::ofstream stream(file, std::ios::binary);
        Require(static_cast<bool>(stream));
        for (std::size_t block = 0; block < TotalBlocks; ++block) {
            stream << std::string(BlockBytes, static_cast<char>('A' + block));
        }
        Require(stream.good());
    }
    const int fd = sceKernelOpen(file.string().c_str(), SCE_KERNEL_O_RDWR, 0);
    Require(fd >= 0);

    std::atomic<bool> failed{false};
    std::barrier start(5);

    std::thread preadWorker([&] {
        std::array<char, BlockBytes> buf{};
        start.arrive_and_wait();
        for (int iter = 0; iter < 400 && !failed.load(); ++iter) {
            const std::size_t block = static_cast<std::size_t>(iter % 4);
            const auto got = sceKernelPread(fd, buf.data(), buf.size(), static_cast<std::int64_t>(block * BlockBytes));
            if (got != static_cast<std::int64_t>(buf.size())) {
                failed = true;
                return;
            }
            const char expected = static_cast<char>('A' + block);
            for (char c : buf) {
                if (c != expected) {
                    failed = true;
                    return;
                }
            }
        }
    });

    std::thread pwriteWorker([&] {
        std::array<char, BlockBytes> out{};
        std::array<char, BlockBytes> verify{};
        start.arrive_and_wait();
        for (int iter = 0; iter < 200 && !failed.load(); ++iter) {
            const std::size_t block = 4 + static_cast<std::size_t>(iter % 4);
            const char marker = static_cast<char>('a' + (iter % 26));
            out.fill(marker);
            const auto off = static_cast<std::int64_t>(block * BlockBytes);
            if (sceKernelPwrite(fd, out.data(), out.size(), off) != static_cast<std::int64_t>(out.size())) {
                failed = true;
                return;
            }
            if (sceKernelPread(fd, verify.data(), verify.size(), off) != static_cast<std::int64_t>(verify.size()) ||
                std::memcmp(verify.data(), out.data(), out.size()) != 0) {
                failed = true;
                return;
            }
        }
    });

    std::thread aioReadWorker([&] {
        std::array<char, BlockBytes> buf{};
        start.arrive_and_wait();
        for (int iter = 0; iter < 300 && !failed.load(); ++iter) {
            const std::size_t block = static_cast<std::size_t>(iter % 4);
            KernelAioResult res{-1, 0};
            KernelAioRwRequest req{static_cast<std::int64_t>(block * BlockBytes), buf.size(), buf.data(), &res, fd};
            std::int32_t id = 0;
            if (sceKernelAioSubmitReadCommands(&req, 1, 2, &id) != 0 || res.state != 3 ||
                res.return_value != static_cast<std::int64_t>(buf.size())) {
                failed = true;
                return;
            }
            DeleteAioRequest(id);
            const char expected = static_cast<char>('A' + block);
            for (char c : buf) {
                if (c != expected) {
                    failed = true;
                    return;
                }
            }
        }
    });

    std::thread aioWriteWorker([&] {
        std::array<char, BlockBytes> out{};
        std::array<char, BlockBytes> verify{};
        start.arrive_and_wait();
        for (int iter = 0; iter < 200 && !failed.load(); ++iter) {
            const std::size_t block = 8 + static_cast<std::size_t>(iter % 4);
            const char marker = static_cast<char>('0' + (iter % 10));
            out.fill(marker);
            const auto off = static_cast<std::int64_t>(block * BlockBytes);
            KernelAioResult res{-1, 0};
            KernelAioRwRequest req{off, out.size(), out.data(), &res, fd};
            std::int32_t id = 0;
            if (sceKernelAioSubmitWriteCommands(&req, 1, 2, &id) != 0 || res.state != 3 ||
                res.return_value != static_cast<std::int64_t>(out.size())) {
                failed = true;
                return;
            }
            DeleteAioRequest(id);
            if (sceKernelPread(fd, verify.data(), verify.size(), off) != static_cast<std::int64_t>(verify.size()) ||
                std::memcmp(verify.data(), out.data(), out.size()) != 0) {
                failed = true;
                return;
            }
        }
    });

    std::array<char, 64> seqBuf{};
    std::array<char, 64> expectedSeq{};
    expectedSeq.fill(static_cast<char>('A' + 15));
    start.arrive_and_wait();
    for (int iter = 0; iter < 1500 && !failed.load(); ++iter) {
        const auto target = static_cast<std::int64_t>(15 * BlockBytes);
        if (sceKernelLseek(fd, target, SEEK_SET) != target) {
            failed = true;
            break;
        }
        if (sceKernelRead(fd, seqBuf.data(), seqBuf.size()) != static_cast<std::int64_t>(seqBuf.size()) ||
            std::memcmp(seqBuf.data(), expectedSeq.data(), expectedSeq.size()) != 0 ||
            sceKernelLseek(fd, 0, SEEK_CUR) != target + static_cast<std::int64_t>(seqBuf.size())) {
            failed = true;
            break;
        }
    }

    preadWorker.join();
    pwriteWorker.join();
    aioReadWorker.join();
    aioWriteWorker.join();
    Require(!failed.load());
    Require(sceKernelClose(fd) == 0);
}

void CheckPosixSemantics(const std::filesystem::path& root) {
    const auto appendFile = root / "append.bin";
    {
        std::ofstream stream(appendFile, std::ios::binary);
        stream << "HEAD";
        Require(stream.good());
    }
    const int appendFd = sceKernelOpen(appendFile.string().c_str(), SCE_KERNEL_O_RDWR | SCE_KERNEL_O_APPEND, 0);
    Require(appendFd >= 0);
    Require(sceKernelLseek(appendFd, 2, SEEK_SET) == 2);
    Require(sceKernelPwrite(appendFd, "TAIL", 4, 0) == 4);
    Require(sceKernelLseek(appendFd, 0, SEEK_CUR) == 2);
    char appendBuf[8]{};
    Require(sceKernelPread(appendFd, appendBuf, 8, 0) == 8);
    Require(std::memcmp(appendBuf, "HEADTAIL", 8) == 0);
    Require(sceKernelLseek(appendFd, 0, SEEK_CUR) == 2);
    Require(sceKernelClose(appendFd) == 0);

    int pipes[2]{-1, -1};
    Require(pipe_nid_postfix(pipes) == 0);
    char pipeByte = 'x';
    Require(sceKernelPread(pipes[0], &pipeByte, 1, 0) == SCE_KERNEL_ERROR_ESPIPE);
    Require(sceKernelPwrite(pipes[1], &pipeByte, 1, 0) == SCE_KERNEL_ERROR_ESPIPE);
    Require(sceKernelClose(pipes[0]) == 0);
    Require(sceKernelClose(pipes[1]) == 0);

    const auto subDir = root / "subdir";
    Require(std::filesystem::create_directory(subDir));
    const int dirFd = sceKernelOpen(subDir.string().c_str(), SCE_KERNEL_O_RDONLY | SCE_KERNEL_O_DIRECTORY, 0);
    Require(dirFd >= 0);
    char dirByte = 0;
    Require(sceKernelPread(dirFd, &dirByte, 1, 0) == SCE_KERNEL_ERROR_EISDIR);
    Require(sceKernelPwrite(dirFd, &dirByte, 1, 0) == SCE_KERNEL_ERROR_EBADF);
    Require(sceKernelClose(dirFd) == 0);

    const int nullFd = sceKernelOpen("/dev/null", SCE_KERNEL_O_RDWR, 0);
    Require(nullFd >= 0);
    char nullBuf[16]{};
    Require(sceKernelPread(nullFd, nullBuf, sizeof(nullBuf), 0) == 0);
    Require(sceKernelPwrite(nullFd, nullBuf, sizeof(nullBuf), 0) == static_cast<std::int64_t>(sizeof(nullBuf)));
    Require(sceKernelClose(nullFd) == 0);

    const int shmFd = shm_open_nid_postfix(reinterpret_cast<const char*>(std::uintptr_t{1}), SCE_KERNEL_O_RDWR | SCE_KERNEL_O_CREAT, 0600);
    Require(shmFd >= 0);
    Require(ftruncate_nid_postfix(shmFd, 8) == 0);
    Require(sceKernelLseek(shmFd, 3, SEEK_SET) == 3);
    char shmOut[8]{};
    Require(sceKernelPread(shmFd, shmOut, 4, 0) == 4);
    const char shmData[12] = "0123456789A";
    Require(sceKernelPwrite(shmFd, shmData, 10, 4) == 4);
    Require(sceKernelPwrite(shmFd, shmData, 4, 8) == 0);
    Require(sceKernelLseek(shmFd, 0, SEEK_CUR) == 3);
    Require(sceKernelLseek(shmFd, 0, SEEK_END) == 8);
    Require(sceKernelPread(shmFd, shmOut, 8, 4) == 4);
    Require(std::memcmp(shmOut, "0123", 4) == 0);
    char shmAioBuf[6]{'a', 'b', 'c', 'd', 'e', 'f'};
    KernelAioResult shmAioRes{-1, 0};
    KernelAioRwRequest shmAioReq{4, sizeof(shmAioBuf), shmAioBuf, &shmAioRes, shmFd};
    std::int32_t shmAioId = 0;
    Require(sceKernelAioSubmitWriteCommands(&shmAioReq, 1, 1, &shmAioId) == 0);
    Require(shmAioRes.state == 3 && shmAioRes.return_value == 4);
    DeleteAioRequest(shmAioId);
    Require(sceKernelLseek(shmFd, 0, SEEK_END) == 8);
    Require(sceKernelPread(shmFd, shmOut, 8, 4) == 4);
    Require(std::memcmp(shmOut, "abcd", 4) == 0);
    Require(sceKernelClose(shmFd) == 0);

    const std::string namedShmName = "/anyps5-pos-ovl-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const int namedShmFd = shm_open_nid_postfix(namedShmName.c_str(), SCE_KERNEL_O_RDWR | SCE_KERNEL_O_CREAT | SCE_KERNEL_O_EXCL, 0600);
    Require(namedShmFd >= 0);
    Require(ftruncate_nid_postfix(namedShmFd, 8) == 0);
    Require(sceKernelLseek(namedShmFd, 2, SEEK_SET) == 2);
    Require(sceKernelPread(namedShmFd, shmOut, 4, 0) == 4);
    Require(sceKernelPwrite(namedShmFd, shmData, 10, 4) == 4);
    Require(sceKernelPwrite(namedShmFd, shmData, 4, 8) == 0);
    Require(sceKernelLseek(namedShmFd, 0, SEEK_CUR) == 2);
    Require(sceKernelLseek(namedShmFd, 0, SEEK_END) == 8);
    Require(sceKernelPread(namedShmFd, shmOut, 8, 4) == 4);
    Require(std::memcmp(shmOut, "0123", 4) == 0);
    Require(sceKernelClose(namedShmFd) == 0);
    Require(shm_unlink_nid_postfix(namedShmName.c_str()) == 0);
}

void CheckDupAndConcurrentClose(const std::filesystem::path& root) {
    const auto file = root / "dup.bin";
    const std::string payload(1u << 20, 'Z');
    {
        std::ofstream stream(file, std::ios::binary);
        stream.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        Require(stream.good());
    }
    const int orig = sceKernelOpen(file.string().c_str(), SCE_KERNEL_O_RDWR, 0);
    Require(orig >= 0);
    char probe[16]{};
    Require(sceKernelPread(orig, probe, sizeof(probe), 0) == static_cast<std::int64_t>(sizeof(probe)));

    const int duplicated = dup_nid_postfix(orig);
    Require(duplicated >= 0);
    const int target = sceKernelOpen(file.string().c_str(), SCE_KERNEL_O_RDONLY, 0);
    Require(target >= 0);
    Require(dup2_nid_postfix(orig, target) == target);
    Require(sceKernelClose(orig) == 0);

    std::atomic<bool> failed{false};
    std::thread t1([&] {
        std::array<char, 256> buf{};
        for (int i = 0; i < 200; ++i) {
            if (sceKernelPread(duplicated, buf.data(), buf.size(), i * 256) != static_cast<std::int64_t>(buf.size()) || buf[0] != 'Z') {
                failed = true;
                return;
            }
        }
    });
    std::thread t2([&] {
        std::array<char, 256> buf{};
        for (int i = 0; i < 200; ++i) {
            if (sceKernelPread(target, buf.data(), buf.size(), i * 256) != static_cast<std::int64_t>(buf.size()) || buf[0] != 'Z') {
                failed = true;
                return;
            }
        }
    });
    t1.join();
    t2.join();
    Require(!failed.load());
    Require(sceKernelClose(duplicated) == 0);
    Require(sceKernelClose(target) == 0);

    std::vector<char> largeBuf(512u << 10);
    for (int round = 0; round < 30; ++round) {
        const int fd = sceKernelOpen(file.string().c_str(), SCE_KERNEL_O_RDONLY, 0);
        Require(fd >= 0);
        Require(sceKernelPread(fd, probe, sizeof(probe), 0) == static_cast<std::int64_t>(sizeof(probe)));
        std::atomic<int> started{0};
        std::atomic<bool> threw{false};
        std::int64_t preadResult = 0;
        std::int64_t aioResult = 0;
        std::thread reader([&] {
            started.fetch_add(1);
            try {
                preadResult = sceKernelPread(fd, largeBuf.data(), largeBuf.size(), 0);
            } catch (const std::exception&) {
                threw = true;
            }
        });
        std::thread aioReader([&] {
            std::array<char, 4096> chunk{};
            started.fetch_add(1);
            try {
                KernelAioResult res{-1, 0};
                KernelAioRwRequest req{0, chunk.size(), chunk.data(), &res, fd};
                std::int32_t id = 0;
                if (sceKernelAioSubmitReadCommands(&req, 1, 1, &id) == 0) {
                    aioResult = res.return_value;
                    DeleteAioRequest(id);
                } else {
                    threw = true;
                }
            } catch (const std::exception&) {
                threw = true;
            }
        });
        while (started.load() < 2) std::this_thread::yield();
        PreciseSleepUs(50);
        Require(sceKernelClose(fd) == 0);
        reader.join();
        aioReader.join();
        Require(!threw.load());
        Require(preadResult == static_cast<std::int64_t>(largeBuf.size()) || preadResult == SCE_KERNEL_ERROR_EBADF);
        Require(aioResult == 4096 || aioResult == SCE_KERNEL_ERROR_EBADF);
    }
}

#ifdef _WIN32
void CheckReopenFallback(const std::filesystem::path& root) {
    const auto file = root / "exclusive.bin";
    {
        std::ofstream stream(file, std::ios::binary);
        stream << "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
        Require(stream.good());
    }
    const HANDLE handle = ::CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Require(handle != INVALID_HANDLE_VALUE);
    const HANDLE reopened = ::ReOpenFile(handle, FILE_READ_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_FLAG_OVERLAPPED);
    Require(reopened == INVALID_HANDLE_VALUE);

    const int fd = ::_open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_RDWR | _O_BINARY);
    Require(fd >= 0);
    Require(sceKernelLseek(fd, 17, SEEK_SET) == 17);

    char readBuf[8]{};
    Require(sceKernelPread(fd, readBuf, 8, 2) == 8);
    Require(std::memcmp(readBuf, "23456789", 8) == 0);
    Require(sceKernelLseek(fd, 0, SEEK_CUR) == 17);

    Require(sceKernelPwrite(fd, "abcd", 4, 10) == 4);
    Require(sceKernelLseek(fd, 0, SEEK_CUR) == 17);

    KernelAioResult res{-1, 0};
    KernelAioRwRequest req{10, 4, readBuf, &res, fd};
    std::int32_t id = 0;
    Require(sceKernelAioSubmitReadCommands(&req, 1, 1, &id) == 0);
    Require(res.state == 3 && res.return_value == 4);
    DeleteAioRequest(id);
    Require(std::memcmp(readBuf, "abcd", 4) == 0);
    Require(sceKernelLseek(fd, 0, SEEK_CUR) == 17);

    Require(sceKernelClose(fd) == 0);

    const auto rawDir = root / "raw-close-dir";
    Require(std::filesystem::create_directory(rawDir));
    const auto rawFile = rawDir / "backing.bin";
    {
        std::ofstream stream(rawFile, std::ios::binary);
        stream << "RAWBACKING";
        Require(stream.good());
    }
    const HANDLE rawHandle = ::CreateFileW(rawFile.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    Require(rawHandle != INVALID_HANDLE_VALUE);
    const int rawFd = ::_open_osfhandle(reinterpret_cast<std::intptr_t>(rawHandle), _O_RDONLY | _O_BINARY);
    Require(rawFd >= 0);
    char rawBuf[10]{};
    Require(sceKernelPread(rawFd, rawBuf, sizeof(rawBuf), 0) == 10);
    Require(std::memcmp(rawBuf, "RAWBACKING", 10) == 0);
    Require(::_close(rawFd) == 0);
    Require(std::filesystem::is_empty(rawDir));
    Require(std::filesystem::remove_all(rawDir) > 0);
}
#endif

void CheckDescriptorReuseAndHandleSwap(const std::filesystem::path& root) {
    const auto firstFile = root / "reuse-first.bin";
    const auto secondFile = root / "reuse-second.bin";
    {
        std::ofstream stream(firstFile, std::ios::binary);
        stream << "FIRST12345";
        Require(stream.good());
    }
    {
        std::ofstream stream(secondFile, std::ios::binary);
        stream << "SECOND6789";
        Require(stream.good());
    }
    const int fd = sceKernelOpen(firstFile.string().c_str(), SCE_KERNEL_O_RDWR, 0);
    Require(fd >= 0);
    char buf[10]{};
    Require(sceKernelPread(fd, buf, 5, 0) == 5 && std::memcmp(buf, "FIRST", 5) == 0);

    constexpr int FSetfl = 4;
    Require(fcntl_nid_postfix(fd, FSetfl, SCE_KERNEL_O_APPEND) == 0);
    Require(sceKernelPread(fd, buf, 10, 0) == 10 && std::memcmp(buf, "FIRST12345", 10) == 0);
    Require(fcntl_nid_postfix(fd, FSetfl, 0) == 0);
    Require(sceKernelPread(fd, buf, 10, 0) == 10 && std::memcmp(buf, "FIRST12345", 10) == 0);

    const int secondFd = sceKernelOpen(secondFile.string().c_str(), SCE_KERNEL_O_RDONLY, 0);
    Require(secondFd >= 0);
    Require(dup2_nid_postfix(secondFd, fd) == fd);
    Require(sceKernelPread(fd, buf, 6, 0) == 6 && std::memcmp(buf, "SECOND", 6) == 0);
    Require(sceKernelClose(secondFd) == 0);

    int pipes[2]{-1, -1};
    Require(pipe_nid_postfix(pipes) == 0);
    Require(dup2_nid_postfix(pipes[0], fd) == fd);
    char pipeByte = 0;
    Require(sceKernelPread(fd, &pipeByte, 1, 0) == SCE_KERNEL_ERROR_ESPIPE);
    Require(sceKernelClose(fd) == 0);
    Require(sceKernelClose(pipes[0]) == 0);
    Require(sceKernelClose(pipes[1]) == 0);
}

void CheckAppendOnlyFiles(const std::filesystem::path& root) {
    const auto file = root / "append-only.bin";
    {
        std::ofstream stream(file, std::ios::binary);
        stream << "HEAD";
        Require(stream.good());
    }
    const int fd = sceKernelOpen(file.string().c_str(), SCE_KERNEL_O_WRONLY | SCE_KERNEL_O_APPEND, 0);
    Require(fd >= 0);
    Require(sceKernelLseek(fd, 2, SEEK_SET) == 2);
    Require(sceKernelPwrite(fd, "TAIL", 4, 0) == 4);
    Require(sceKernelLseek(fd, 0, SEEK_CUR) == 2);
    char part1[2]{'1', '2'};
    char part2[2]{'3', '4'};
    const KernelIovec iov[2]{{part1, sizeof(part1)}, {part2, sizeof(part2)}};
    Require(sceKernelPwritev(fd, iov, 2, 0) == 4);
    Require(sceKernelLseek(fd, 0, SEEK_CUR) == 2);
    char aioBuf[2]{'5', '6'};
    KernelAioResult res{-1, 0};
    KernelAioRwRequest req{0, sizeof(aioBuf), aioBuf, &res, fd};
    std::int32_t id = 0;
    Require(sceKernelAioSubmitWriteCommands(&req, 1, 1, &id) == 0);
    Require(res.state == 3 && res.return_value == 2);
    DeleteAioRequest(id);
    Require(sceKernelLseek(fd, 0, SEEK_CUR) == 2);
    char byte = 0;
    Require(sceKernelPread(fd, &byte, 1, 0) == SCE_KERNEL_ERROR_EBADF);
    Require(sceKernelClose(fd) == 0);

    std::string contents;
    {
        std::ifstream stream(file, std::ios::binary);
        Require(static_cast<bool>(stream));
        contents.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }
    Require(contents == "HEADTAIL123456");

    constexpr int FSetfl = 4;
    const int toggleFd = sceKernelOpen(file.string().c_str(), SCE_KERNEL_O_RDWR, 0);
    Require(toggleFd >= 0);
    char probe[4]{};
    Require(sceKernelPread(toggleFd, probe, sizeof(probe), 0) == 4);
    Require(std::memcmp(probe, "HEAD", 4) == 0);
    Require(fcntl_nid_postfix(toggleFd, FSetfl, SCE_KERNEL_O_APPEND) == 0);
    Require(sceKernelLseek(toggleFd, 3, SEEK_SET) == 3);
    Require(sceKernelPwrite(toggleFd, "78", 2, 0) == 2);
    Require(sceKernelLseek(toggleFd, 0, SEEK_CUR) == 3);
    Require(sceKernelClose(toggleFd) == 0);
    {
        std::ifstream stream(file, std::ios::binary);
        Require(static_cast<bool>(stream));
        contents.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }
    Require(contents == "HEADTAIL12345678");

#ifdef _WIN32
    const auto winFile = root / "append-only-win.bin";
    {
        std::ofstream stream(winFile, std::ios::binary);
        stream << "HEAD";
        Require(stream.good());
    }
    const HANDLE handle = ::CreateFileW(winFile.c_str(), FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Require(handle != INVALID_HANDLE_VALUE);
    const int winFd = ::_open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_WRONLY | _O_APPEND | _O_BINARY);
    Require(winFd >= 0);
    Require(sceKernelLseek(winFd, 2, SEEK_SET) == 2);
    Require(sceKernelPwrite(winFd, "TAIL", 4, 0) == 4);
    Require(sceKernelLseek(winFd, 0, SEEK_CUR) == 2);
    KernelAioResult winRes{-1, 0};
    KernelAioRwRequest winReq{0, sizeof(aioBuf), aioBuf, &winRes, winFd};
    std::int32_t winId = 0;
    Require(sceKernelAioSubmitWriteCommands(&winReq, 1, 1, &winId) == 0);
    Require(winRes.state == 3 && winRes.return_value == 2);
    DeleteAioRequest(winId);
    Require(sceKernelLseek(winFd, 0, SEEK_CUR) == 2);
    Require(sceKernelClose(winFd) == 0);
    {
        std::ifstream stream(winFile, std::ios::binary);
        Require(static_cast<bool>(stream));
        contents.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }
    Require(contents == "HEADTAIL56");
#endif
}

} // namespace

int main() {
    const auto root = std::filesystem::path("anyps5-positioned-overlapped-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directory(root));
    CheckConcurrentPositionedAndAio(root);
    CheckPosixSemantics(root);
    CheckDupAndConcurrentClose(root);
    CheckDescriptorReuseAndHandleSwap(root);
    CheckAppendOnlyFiles(root);
#ifdef _WIN32
    CheckReopenFallback(root);
#endif
    Require(std::filesystem::remove_all(root) > 0);
    return 0;
}
