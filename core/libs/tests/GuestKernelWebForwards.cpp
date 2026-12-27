#include "prx/libkernel_web/include/Api.hpp"
#include "prx/libkernel_sys/include/AdditionalExports.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "prx/libkernel/Equeue/Equeue.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <fcntl.h>
#endif

namespace {

constexpr int GuestEperm = 1;
constexpr int GuestEnoent = 2;
constexpr int GuestEsrch = 3;
constexpr int GuestEbadf = 9;
constexpr int GuestEchild = 10;
constexpr int GuestEnomem = 12;
constexpr int GuestEfault = 14;
constexpr int GuestEinval = 22;
constexpr int GuestEnametoolong = 63;
constexpr int GuestWnohang = 1;
constexpr std::int16_t GuestEvfiltUser = -11;
constexpr std::uint16_t GuestEvAdd = 0x0001;
constexpr std::uint16_t GuestEvClear = 0x0020;
constexpr std::uint32_t GuestNoteTrigger = 0x01000000;
constexpr std::uint32_t MutexType = 0x201;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "KERNEL WEB FORWARDS: %s\n", message);
        std::abort();
    }
}

void RequireFailure(int result, int error, const char* message) {
    Require(result == -1 && *__error_nid_postfix() == error, message);
}

void TestDup2() {
    RequireFailure(_dup2_nid_disambig1_nid_postfix(-1, 0), GuestEbadf, "_dup2(-1, 0) did not fail with EBADF");
    RequireFailure(_dup2_nid_disambig1_nid_postfix(1000000, 1000001), GuestEbadf, "_dup2 on unopened descriptors did not fail with EBADF");

    int first[2]{-1, -1};
    int second[2]{-1, -1};
    Require(pipe_nid_postfix(first) == 0 && pipe_nid_postfix(second) == 0, "pipe creation failed");
    Require(_dup2_nid_disambig1_nid_postfix(first[0], first[0]) == first[0], "_dup2 to the same descriptor failed");
    Require(_dup2_nid_disambig1_nid_postfix(first[1], second[1]) == second[1], "_dup2 replacing a descriptor failed");
    Require(close_nid_postfix(first[1]) == 0, "closing the original write end failed");

    const char message[] = "kernel_web_dup2";
    const auto length = static_cast<std::int64_t>(sizeof(message));
    Require(write_nid_postfix(second[1], message, length) == length, "write through the duplicate failed");
    char buffer[32]{};
    Require(read_nid_postfix(first[0], buffer, sizeof(buffer)) == length, "read from the original read end failed");
    Require(std::memcmp(buffer, message, sizeof(message)) == 0, "payload mismatch");

    Require(close_nid_postfix(second[1]) == 0 && close_nid_postfix(second[0]) == 0 && close_nid_postfix(first[0]) == 0,
            "closing the pipes failed");
}

void TestFstat() {
    int fds[2]{-1, -1};
    Require(pipe_nid_postfix(fds) == 0, "pipe creation failed");
    FileStat status{};
    Require(fstat_nid_disambig2_nid_postfix(fds[0], &status) == 0, "fstat through libkernel_web failed");
    Require((status.st_mode & 0170000) == 0010000, "fstat through libkernel_web did not report a FIFO");
    Require(close_nid_postfix(fds[0]) == 0 && close_nid_postfix(fds[1]) == 0, "closing the pipe failed");
}

void TestExec() {
    char argument[] = "kernel_web_missing.bin";
    char* argv[] = {argument, nullptr};
    char* const emptyArgv[] = {nullptr};
    RequireFailure(_execve_nid_disambig1_nid_postfix("", nullptr, nullptr), GuestEfault, "_execve with a null argv did not fail with EFAULT");
    RequireFailure(_execve_nid_disambig1_nid_postfix("", emptyArgv, nullptr), GuestEnoent, "_execve with an empty path did not fail with ENOENT");
    RequireFailure(_execve_nid_disambig1_nid_postfix("kernel_web_missing.bin", argv, nullptr), GuestEnoent,
                   "_execve of a missing file did not fail with ENOENT");
    RequireFailure(_execvpe_nid_disambig1_nid_postfix(nullptr, argv, nullptr), GuestEfault, "_execvpe with a null name did not fail with EFAULT");
    RequireFailure(_execvpe_nid_disambig1_nid_postfix("", argv, nullptr), GuestEnoent, "_execvpe with an empty name did not fail with ENOENT");
    RequireFailure(_execvpe_nid_disambig1_nid_postfix("kernel_web_absent.bin", argv, nullptr), GuestEnoent,
                   "_execvpe of a missing program did not fail with ENOENT");
}

void TestSocketClose() {
    RequireFailure(__sys_socketclose_nid_disambig1_nid_postfix(-1), GuestEbadf,
                   "__sys_socketclose(-1) did not fail with EBADF");
    RequireFailure(__sys_socketclose_nid_postfix(-1), GuestEbadf,
                   "libkernel_sys __sys_socketclose(-1) did not fail with EBADF");

    int pipeFds[2]{-1, -1};
    Require(pipe_nid_postfix(pipeFds) == 0, "pipe creation failed");
    Require(__sys_socketclose_nid_disambig1_nid_postfix(pipeFds[0]) == 0,
            "__sys_socketclose failed to close descriptor");
    RequireFailure(__sys_socketclose_nid_disambig1_nid_postfix(pipeFds[0]), GuestEbadf,
                   "__sys_socketclose closed descriptor twice");
    Require(__sys_socketclose_nid_postfix(pipeFds[1]) == 0,
            "libkernel_sys __sys_socketclose failed to close descriptor");
    RequireFailure(__sys_socketclose_nid_postfix(pipeFds[1]), GuestEbadf,
                   "libkernel_sys __sys_socketclose closed descriptor twice");
}

void TestDevelopmentMode() {
    Require(__sys_is_development_mode_nid_disambig1_nid_postfix() == 0, "__sys_is_development_mode did not report development mode off");
    Require(__sys_is_development_mode_nid_disambig1_nid_postfix() == __sys_is_development_mode_nid_postfix(),
            "__sys_is_development_mode differs from libkernel_sys");
}

void TestGetGPI() {
    sceKernelSetGPO(0);
    Require(__sceKernelGetGPI_nid_postfix() == 0, "__sceKernelGetGPI in libkernel_sys did not return 0");
    Require(__sceKernelGetGPI_nid_disambig1_nid_postfix() == 0, "__sceKernelGetGPI in libkernel_web did not return 0");

    constexpr std::uint32_t Pattern = 0xA5A5A5A5;
    sceKernelSetGPO(Pattern);
    Require(sceKernelGetGPI() == Pattern, "sceKernelGetGPI did not reflect sceKernelSetGPO");
    Require(__sceKernelGetGPI_nid_postfix() == Pattern, "__sceKernelGetGPI in libkernel_sys did not reflect sceKernelSetGPO");
    Require(__sceKernelGetGPI_nid_disambig1_nid_postfix() == Pattern, "__sceKernelGetGPI in libkernel_web did not reflect sceKernelSetGPO");

    sceKernelSetGPO(0);
}

void TestNamedObject() {
    int object = 0;
    RequireFailure(__sys_namedobj_create_nid_disambig1_nid_postfix(nullptr, &object, MutexType), GuestEinval,
                   "__sys_namedobj_create with a null name did not fail with EINVAL");
    RequireFailure(__sys_namedobj_create_nid_disambig1_nid_postfix(reinterpret_cast<const char*>(0x10), &object, MutexType), GuestEfault,
                   "__sys_namedobj_create with an unreadable name did not fail with EFAULT");
    const int id = __sys_namedobj_create_nid_disambig1_nid_postfix("kernel_web_named", &object, MutexType);
    Require(id > 0, "__sys_namedobj_create did not return an id");
    Require(__sys_namedobj_delete_nid_postfix(static_cast<std::uint32_t>(id), MutexType) == 0,
            "libkernel_sys did not delete the id created through libkernel_web");
    RequireFailure(__sys_namedobj_delete_nid_postfix(static_cast<std::uint32_t>(id), MutexType), GuestEsrch,
                   "a deleted id is still live");
    const int reused = __sys_namedobj_create_nid_postfix("kernel_web_named", &object, MutexType);
    Require(reused == id, "libkernel_sys did not reuse the id released through the shared table");
    RequireFailure(__sys_namedobj_delete_nid_disambig1_nid_postfix(static_cast<std::uint32_t>(reused), MutexType + 1), GuestEsrch,
                   "__sys_namedobj_delete with another type did not fail with ESRCH");
    Require(__sys_namedobj_delete_nid_disambig1_nid_postfix(static_cast<std::uint32_t>(reused), MutexType) == 0,
            "libkernel_web did not delete the id created through libkernel_sys");
    RequireFailure(__sys_namedobj_delete_nid_disambig1_nid_postfix(static_cast<std::uint32_t>(reused), MutexType), GuestEsrch,
                   "libkernel_web deleted an id twice");
    RequireFailure(__sys_namedobj_delete_nid_postfix(static_cast<std::uint32_t>(reused), MutexType), GuestEsrch,
                   "libkernel_sys still sees the id deleted through libkernel_web");
}

void TestRandomizedPath() {
    constexpr char Expected[] = "gkbHtXc3Wq";
    constexpr std::size_t ExpectedLength = sizeof(Expected) - 1;

    char full[32]{};
    std::size_t fullLength = sizeof(full);
    Require(__sys_randomized_path_nid_postfix(nullptr, full, &fullLength) == 0, "libkernel_sys randomized-path query failed");
    Require(fullLength == ExpectedLength && std::strcmp(full, Expected) == 0, "libkernel_sys randomized-path output mismatch");

    char shortBuffer[8];
    std::memset(shortBuffer, 'x', sizeof(shortBuffer));
    std::size_t shortLength = 5;
    Require(__sys_randomized_path_nid_disambig1_nid_postfix(nullptr, shortBuffer, &shortLength) == 0, "libkernel_web short randomized-path query failed");
    Require(shortLength == ExpectedLength && std::memcmp(shortBuffer, "gkbH\0", 5) == 0 && shortBuffer[5] == 'x',
            "libkernel_web short randomized-path result mismatch");

    char one[2] = {'x', 'y'};
    std::size_t oneLength = 1;
    Require(__sys_randomized_path_nid_postfix(nullptr, one, &oneLength) == 0 && oneLength == ExpectedLength && one[0] == '\0' && one[1] == 'y',
            "capacity-one randomized-path query mismatch");

    char zero[2] = {'x', 'y'};
    std::size_t zeroLength = 0;
    Require(__sys_randomized_path_nid_postfix(nullptr, zero, &zeroLength) == 0 && zeroLength == ExpectedLength && zero[0] == 'x' && zero[1] == 'y',
            "capacity-zero randomized-path query wrote the buffer");

    std::size_t untouchedLength = 77;
    Require(__sys_randomized_path_nid_postfix(nullptr, nullptr, &untouchedLength) == 0 && untouchedLength == 77,
            "null randomized-path output changed the length");
    char untouched[4] = {'a', 'b', 'c', '\0'};
    Require(__sys_randomized_path_nid_postfix(nullptr, untouched, nullptr) == 0 && std::strcmp(untouched, "abc") == 0,
            "null randomized-path length changed the output");

    std::size_t badLength = sizeof(full);
    RequireFailure(__sys_randomized_path_nid_postfix(nullptr, reinterpret_cast<char*>(0x10), &badLength), GuestEfault,
                   "unwritable randomized-path output did not fail with EFAULT");
    Require(badLength == ExpectedLength, "randomized-path output length was not written before the buffer fault");
    RequireFailure(__sys_randomized_path_nid_postfix(nullptr, full, reinterpret_cast<std::size_t*>(0x10)), GuestEfault,
                   "unreadable randomized-path length did not fail with EFAULT");

    constexpr std::size_t Page = 0x4000;
    void* const failed = reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1));
    auto* const memory = static_cast<char*>(mmap_nid_postfix(nullptr, Page * 2, 3, 0x1002, -1, 0));
    Require(memory != failed, "randomized-path boundary mapping failed");
    char* const boundary = memory + Page - ExpectedLength;
    std::memset(boundary, 'x', ExpectedLength);
    Require(sceKernelMprotect(memory + Page, Page, 0) == 0, "randomized-path boundary protection failed");
    std::size_t boundaryLength = ExpectedLength + 1;
    RequireFailure(__sys_randomized_path_nid_postfix(nullptr, boundary, &boundaryLength), GuestEfault,
                   "randomized-path terminator crossing an inaccessible page did not fail with EFAULT");
    Require(boundaryLength == ExpectedLength, "randomized-path boundary failure did not preserve length-first output");
    Require(std::memcmp(boundary, "xxxxxxxxxx", ExpectedLength) == 0,
            "randomized-path boundary failure partially modified the unterminated output");
    Require(sceKernelMprotect(memory + Page, Page, 3) == 0, "randomized-path boundary protection restore failed");
    Require(munmap_nid_postfix(memory, Page * 2) == 0, "randomized-path boundary mapping release failed");
    bool threw = false;
    try {
        __sys_randomized_path_nid_postfix("replacement", full, &fullLength);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(threw, "setting the randomized path did not stay unimplemented");
}

void TestWait4() {
    int status = -1;
    RequireFailure(_wait4_nid_disambig1_nid_postfix(-1, &status, GuestWnohang, nullptr), GuestEchild,
                   "_wait4 without children did not fail with ECHILD");
    RequireFailure(_wait4_nid_postfix(-1, &status, GuestWnohang, nullptr), GuestEchild, "libkernel_sys _wait4 did not fail with ECHILD");
    RequireFailure(_wait4_nid_disambig1_nid_postfix(-1, &status, 0x100, nullptr), GuestEinval,
                   "_wait4 with an unknown option did not fail with EINVAL");
    Require(status == -1, "_wait4 wrote a status on failure");
}

void TestRdup() {
    RequireFailure(__sys_rdup_nid_disambig1_nid_postfix(0, -1), GuestEbadf,
                   "__sys_rdup(-1) did not fail with EBADF");
    RequireFailure(__sys_rdup_nid_disambig1_nid_postfix(getpid_nid_postfix(), -1), GuestEbadf,
                   "__sys_rdup(own_pid, -1) did not fail with EBADF");
    RequireFailure(__sys_rdup_nid_disambig1_nid_postfix(0, 1000000), GuestEbadf,
                   "__sys_rdup on unopened descriptor did not fail with EBADF");
    bool threw = false;
    try {
        __sys_rdup_nid_disambig1_nid_postfix(1234567, 0);
    } catch (...) {
        threw = true;
    }
    Require(threw, "__sys_rdup for another process did not throw");

    int pipeFds[2]{-1, -1};
    Require(pipe_nid_postfix(pipeFds) == 0, "pipe creation failed");
    const int copy = __sys_rdup_nid_disambig1_nid_postfix(0, pipeFds[0]);
    Require(copy >= 0 && copy != pipeFds[0], "__sys_rdup failed to duplicate");

    const char msg[] = "web_rdup";
    const auto len = static_cast<std::int64_t>(sizeof(msg));
    Require(write_nid_postfix(pipeFds[1], msg, len) == len, "write through pipe write-end failed");
    char buf[16]{};
    Require(read_nid_postfix(copy, buf, sizeof(buf)) == len, "read through rdup duplicate failed");
    Require(std::memcmp(buf, msg, sizeof(msg)) == 0, "payload mismatch");

    Require(close_nid_postfix(copy) == 0, "close on duplicate failed");
    Require(close_nid_postfix(pipeFds[0]) == 0, "close on pipe 0 failed");
    Require(close_nid_postfix(pipeFds[1]) == 0, "close on pipe 1 failed");
}

void TestKqueueEx() {
    errno = 42;
    const int namedKq = __sys_kqueueex_nid_disambig1_nid_postfix("web_kqueue", 0);
    Require(namedKq >= 0, "__sys_kqueueex(web_kqueue, 0) failed");
    Require(errno == 42, "__sys_kqueueex clobbered host errno");

    KernelEvent change{};
    change.ident = 0x55;
    change.filter = GuestEvfiltUser;
    change.flags = static_cast<std::uint16_t>(GuestEvAdd | GuestEvClear);
    Require(kevent_nid_postfix(namedKq, &change, 1, nullptr, 0, nullptr) == 0, "kevent EV_ADD on __sys_kqueueex failed");

    KernelEvent trigger{};
    trigger.ident = 0x55;
    trigger.filter = GuestEvfiltUser;
    trigger.fflags = GuestNoteTrigger;
    KernelEvent out{};
    KernelTimespec pollTimeout{0, 0};
    Require(kevent_nid_postfix(namedKq, &trigger, 1, &out, 1, &pollTimeout) == 1, "kevent trigger/wait on __sys_kqueueex failed");
    Require(out.ident == 0x55 && out.filter == GuestEvfiltUser, "kevent output mismatch on __sys_kqueueex");
    Require(close_nid_postfix(namedKq) == 0, "close on __sys_kqueueex descriptor failed");

    const int defaultKq = __sys_kqueueex_nid_postfix(nullptr, 0);
    Require(defaultKq >= 0, "libkernel_sys __sys_kqueueex(nullptr, 0) failed");
    Require(close_nid_postfix(defaultKq) == 0, "close on default __sys_kqueueex descriptor failed");

    RequireFailure(__sys_kqueueex_nid_disambig1_nid_postfix(reinterpret_cast<const char*>(0x10), 0), GuestEfault,
                   "__sys_kqueueex with unreadable name did not fail with EFAULT");
    const char longName[40] = "abcdefghijklmnopqrstuvwxyz0123456789";
    RequireFailure(__sys_kqueueex_nid_disambig1_nid_postfix(longName, 0), GuestEnametoolong,
                   "__sys_kqueueex with overlong name did not fail with ENAMETOOLONG");

    bool threw = false;
    try {
        __sys_kqueueex_nid_disambig1_nid_postfix("flagged", 1);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(threw, "__sys_kqueueex with non-zero flags did not throw");
}

struct KqueueReserveHookState {
    int pipeWriteFd = -1;
    int reservedFd = -1;
    bool fired = false;
    bool throwAfterDup2 = false;
    bool throwWithoutDup2 = false;
};

KqueueReserveHookState* g_kqueueReserveHookState = nullptr;

void OnKqueueReserveForTesting(int descriptor) {
    if (g_kqueueReserveHookState == nullptr || g_kqueueReserveHookState->fired) {
        return;
    }
    g_kqueueReserveHookState->fired = true;
    g_kqueueReserveHookState->reservedFd = descriptor;
    if (g_kqueueReserveHookState->throwWithoutDup2) {
        throw std::runtime_error("simulated kqueue creation failure");
    }
    Require(_dup2_nid_disambig1_nid_postfix(g_kqueueReserveHookState->pipeWriteFd, descriptor) == descriptor,
            "_dup2 onto reserved kqueue descriptor failed");
    if (g_kqueueReserveHookState->throwAfterDup2) {
        throw std::runtime_error("simulated kqueue rollback after dup2");
    }
}

struct KqueueReserveHookScope {
    explicit KqueueReserveHookScope(KqueueReserveHookState& state) {
        g_kqueueReserveHookState = &state;
        SetKqueueReserveHookForTesting(&OnKqueueReserveForTesting);
    }
    ~KqueueReserveHookScope() {
        SetKqueueReserveHookForTesting(nullptr);
        g_kqueueReserveHookState = nullptr;
    }
    KqueueReserveHookScope(const KqueueReserveHookScope&) = delete;
    KqueueReserveHookScope& operator=(const KqueueReserveHookScope&) = delete;
};

void TestKqueueExDup2DuringCreation() {
    {
        int pipeFds[2]{-1, -1};
        Require(pipe_nid_postfix(pipeFds) == 0, "pipe creation for dup2 publish test failed");
        KqueueReserveHookState state{};
        state.pipeWriteFd = pipeFds[1];
        int kq = -1;
        {
            KqueueReserveHookScope hookScope(state);
            kq = __sys_kqueueex_nid_disambig1_nid_postfix("dup2_race_kq", 0);
        }
        Require(state.fired && state.reservedFd >= 0, "kqueue reserve hook did not fire");
        Require(kq >= 0 && kq != state.reservedFd, "__sys_kqueueex published onto the dup2-replaced descriptor");
        Require(!IsKqueueDescriptor_nid_no_patch(state.reservedFd), "dup2-replaced descriptor was registered as a kqueue");
        KernelTimespec pollTimeout{0, 0};
        RequireFailure(kevent_nid_postfix(state.reservedFd, nullptr, 0, nullptr, 0, &pollTimeout), GuestEbadf,
                       "kevent succeeded on dup2-replaced descriptor");

        const char payload[] = "dup2_publish_ok";
        const auto length = static_cast<std::int64_t>(sizeof(payload));
        Require(write_nid_postfix(state.reservedFd, payload, length) == length,
                "write through dup2 replacement descriptor failed after kqueue creation");
        char received[32]{};
        Require(read_nid_postfix(pipeFds[0], received, sizeof(received)) == length && std::memcmp(received, payload, sizeof(payload)) == 0,
                "dup2 replacement descriptor payload mismatch after kqueue creation");

        KernelEvent change{};
        change.ident = 0x77;
        change.filter = GuestEvfiltUser;
        change.flags = static_cast<std::uint16_t>(GuestEvAdd | GuestEvClear);
        Require(kevent_nid_postfix(kq, &change, 1, nullptr, 0, nullptr) == 0, "kevent EV_ADD on retried kqueue failed");
        KernelEvent trigger{};
        trigger.ident = 0x77;
        trigger.filter = GuestEvfiltUser;
        trigger.fflags = GuestNoteTrigger;
        KernelEvent out{};
        Require(kevent_nid_postfix(kq, &trigger, 1, &out, 1, &pollTimeout) == 1 && out.ident == 0x77,
                "kevent trigger/wait on retried kqueue failed");

        Require(close_nid_postfix(kq) == 0, "close on retried kqueue failed");
        Require(close_nid_postfix(state.reservedFd) == 0, "close on dup2 replacement descriptor failed");
        Require(close_nid_postfix(pipeFds[0]) == 0 && close_nid_postfix(pipeFds[1]) == 0, "closing dup2 publish test pipe failed");
    }

    {
        int pipeFds[2]{-1, -1};
        Require(pipe_nid_postfix(pipeFds) == 0, "pipe creation for dup2 rollback test failed");
        KqueueReserveHookState state{};
        state.pipeWriteFd = pipeFds[1];
        state.throwAfterDup2 = true;
        bool threw = false;
        {
            KqueueReserveHookScope hookScope(state);
            try {
                __sys_kqueueex_nid_disambig1_nid_postfix("dup2_rollback_kq", 0);
            } catch (const std::runtime_error&) {
                threw = true;
            }
        }
        Require(threw && state.fired && state.reservedFd >= 0, "kqueue rollback test did not unwind after dup2");
        Require(!IsKqueueDescriptor_nid_no_patch(state.reservedFd), "rolled-back dup2 descriptor was registered as a kqueue");

        const char payload[] = "dup2_rollback_ok";
        const auto length = static_cast<std::int64_t>(sizeof(payload));
        Require(write_nid_postfix(state.reservedFd, payload, length) == length,
                "rollback closed the dup2 replacement descriptor");
        char received[32]{};
        Require(read_nid_postfix(pipeFds[0], received, sizeof(received)) == length && std::memcmp(received, payload, sizeof(payload)) == 0,
                "dup2 replacement descriptor payload mismatch after rollback");

        Require(close_nid_postfix(state.reservedFd) == 0, "close on rollback dup2 replacement descriptor failed");
        Require(close_nid_postfix(pipeFds[0]) == 0 && close_nid_postfix(pipeFds[1]) == 0, "closing dup2 rollback test pipe failed");
    }

    {
        KqueueReserveHookState state{};
        state.throwWithoutDup2 = true;
        bool threw = false;
        {
            KqueueReserveHookScope hookScope(state);
            try {
                __sys_kqueueex_nid_disambig1_nid_postfix("plain_rollback_kq", 0);
            } catch (const std::runtime_error&) {
                threw = true;
            }
        }
        Require(threw && state.fired && state.reservedFd >= 0, "plain rollback test did not unwind");
        Require(!IsKqueueDescriptor_nid_no_patch(state.reservedFd), "plain rolled-back descriptor was registered as a kqueue");
        RequireFailure(close_nid_postfix(state.reservedFd), GuestEbadf,
                       "rollback did not release its own unmodified reserved descriptor");
    }
}

struct KqueueDup2PostUnlockState {
    int targetFd = -1;
    int reusedKq = -1;
    bool fired = false;
    bool reusePublishedInHook = false;
    bool throwInHook = false;
    std::mutex mutex;
    std::condition_variable cv;
    bool dup2Unlocked = false;
    bool reserveEntered = false;
    bool dup2Finished = false;
    bool workerExited = false;
    int reservedFd = -1;
};

KqueueDup2PostUnlockState* g_kqueueDup2PostUnlockState = nullptr;

void OnKqueueDup2PostUnlockForTesting(int descriptor) {
    if (g_kqueueDup2PostUnlockState == nullptr || g_kqueueDup2PostUnlockState->fired || descriptor != g_kqueueDup2PostUnlockState->targetFd) {
        return;
    }
    g_kqueueDup2PostUnlockState->fired = true;
    if (g_kqueueDup2PostUnlockState->throwInHook) {
        throw std::runtime_error("simulated dup2 post-unlock failure");
    }
    if (g_kqueueDup2PostUnlockState->reusePublishedInHook) {
        Require(close_nid_postfix(descriptor) == 0, "closing replaced descriptor in post-unlock hook failed");
        g_kqueueDup2PostUnlockState->reusedKq = __sys_kqueueex_nid_disambig1_nid_postfix("reused_kq", 0);
        return;
    }
    std::unique_lock lock(g_kqueueDup2PostUnlockState->mutex);
    g_kqueueDup2PostUnlockState->dup2Unlocked = true;
    g_kqueueDup2PostUnlockState->cv.notify_all();
    const bool arrived = g_kqueueDup2PostUnlockState->cv.wait_for(
        lock, std::chrono::seconds(5),
        [] { return g_kqueueDup2PostUnlockState->reserveEntered || g_kqueueDup2PostUnlockState->workerExited; });
    Require(arrived && g_kqueueDup2PostUnlockState->reserveEntered,
            "worker did not enter kqueue reservation before timeout in delayed dup2 test");
}

void OnKqueueDelayedReserveForTesting(int descriptor) {
    if (g_kqueueDup2PostUnlockState == nullptr) {
        return;
    }
    std::unique_lock lock(g_kqueueDup2PostUnlockState->mutex);
    if (g_kqueueDup2PostUnlockState->reserveEntered) {
        return;
    }
    g_kqueueDup2PostUnlockState->reservedFd = descriptor;
    g_kqueueDup2PostUnlockState->reserveEntered = true;
    g_kqueueDup2PostUnlockState->cv.notify_all();
    const bool finished = g_kqueueDup2PostUnlockState->cv.wait_for(
        lock, std::chrono::seconds(5),
        [] { return g_kqueueDup2PostUnlockState->dup2Finished; });
    Require(finished, "timed out waiting for _dup2 to finish in delayed reservation test");
}

struct KqueueDup2PostUnlockScope {
    explicit KqueueDup2PostUnlockScope(KqueueDup2PostUnlockState& state, bool installReserveHook) {
        g_kqueueDup2PostUnlockState = &state;
        SetKqueueDup2PostUnlockHookForTesting(&OnKqueueDup2PostUnlockForTesting);
        if (installReserveHook) {
            SetKqueueReserveHookForTesting(&OnKqueueDelayedReserveForTesting);
        }
    }
    ~KqueueDup2PostUnlockScope() {
        SetKqueueReserveHookForTesting(nullptr);
        SetKqueueDup2PostUnlockHookForTesting(nullptr);
        g_kqueueDup2PostUnlockState = nullptr;
    }
    KqueueDup2PostUnlockScope(const KqueueDup2PostUnlockScope&) = delete;
    KqueueDup2PostUnlockScope& operator=(const KqueueDup2PostUnlockScope&) = delete;
};

void TestKqueueExDup2DelayedCleanup() {
    {
        int pipeFds[2]{-1, -1};
        Require(pipe_nid_postfix(pipeFds) == 0, "pipe creation for published kqueue dup2 test failed");
        const int publishedKq = __sys_kqueueex_nid_disambig1_nid_postfix("published_kq", 0);
        Require(publishedKq >= 0 && IsKqueueDescriptor_nid_no_patch(publishedKq), "published kqueue creation failed");
        Require(_dup2_nid_disambig1_nid_postfix(pipeFds[1], publishedKq) == publishedKq,
                "_dup2 onto published kqueue failed");
        Require(!IsKqueueDescriptor_nid_no_patch(publishedKq), "published kqueue stayed registered after _dup2");
        KernelTimespec pollTimeout{0, 0};
        RequireFailure(kevent_nid_postfix(publishedKq, nullptr, 0, nullptr, 0, &pollTimeout), GuestEbadf,
                       "kevent succeeded on _dup2-replaced published kqueue");
        const char payload[] = "published_dup2";
        const auto length = static_cast<std::int64_t>(sizeof(payload));
        Require(write_nid_postfix(publishedKq, payload, length) == length, "write through replaced kqueue descriptor failed");
        char received[32]{};
        Require(read_nid_postfix(pipeFds[0], received, sizeof(received)) == length && std::memcmp(received, payload, sizeof(payload)) == 0,
                "replaced kqueue descriptor payload mismatch");
        Require(close_nid_postfix(publishedKq) == 0 && close_nid_postfix(pipeFds[0]) == 0 && close_nid_postfix(pipeFds[1]) == 0,
                "closing published kqueue dup2 test descriptors failed");
    }

    {
        int pipeFds[2]{-1, -1};
        Require(pipe_nid_postfix(pipeFds) == 0, "pipe creation for delayed dup2 published test failed");
        const int targetKq = __sys_kqueueex_nid_disambig1_nid_postfix("old_kq", 0);
        Require(targetKq >= 0, "old kqueue creation failed");
        KqueueDup2PostUnlockState state{};
        state.targetFd = targetKq;
        state.reusePublishedInHook = true;
        {
            KqueueDup2PostUnlockScope scope(state, false);
            Require(_dup2_nid_disambig1_nid_postfix(pipeFds[1], targetKq) == targetKq,
                    "_dup2 for delayed published cleanup test failed");
        }
        Require(state.fired && state.reusedKq == targetKq, "post-unlock hook did not reuse target descriptor for new kqueue");
        Require(IsKqueueDescriptor_nid_no_patch(state.reusedKq), "delayed dup2 cleanup removed newly published kqueue");
        KernelEvent change{};
        change.ident = 0x88;
        change.filter = GuestEvfiltUser;
        change.flags = static_cast<std::uint16_t>(GuestEvAdd | GuestEvClear);
        Require(kevent_nid_postfix(state.reusedKq, &change, 1, nullptr, 0, nullptr) == 0,
                "kevent EV_ADD on newly published kqueue failed after delayed dup2 cleanup");
        KernelEvent trigger{};
        trigger.ident = 0x88;
        trigger.filter = GuestEvfiltUser;
        trigger.fflags = GuestNoteTrigger;
        KernelEvent out{};
        KernelTimespec pollTimeout{0, 0};
        Require(kevent_nid_postfix(state.reusedKq, &trigger, 1, &out, 1, &pollTimeout) == 1 && out.ident == 0x88,
                "kevent trigger/wait on newly published kqueue failed after delayed dup2 cleanup");
        Require(close_nid_postfix(state.reusedKq) == 0 && close_nid_postfix(pipeFds[0]) == 0 && close_nid_postfix(pipeFds[1]) == 0,
                "closing delayed published cleanup test descriptors failed");
    }

    {
        int pipeFds[2]{-1, -1};
        Require(pipe_nid_postfix(pipeFds) == 0, "pipe creation for delayed dup2 reservation test failed");
        const int targetKq = __sys_kqueueex_nid_disambig1_nid_postfix("old_kq_res", 0);
        Require(targetKq >= 0, "old kqueue creation for reservation test failed");
        KqueueDup2PostUnlockState state{};
        state.targetFd = targetKq;
        int createdKq = -1;
        {
            KqueueDup2PostUnlockScope scope(state, true);
            std::thread worker([&] {
                struct WorkerExitGuard {
                    KqueueDup2PostUnlockState& state;
                    ~WorkerExitGuard() {
                        {
                            std::lock_guard lock(state.mutex);
                            state.workerExited = true;
                        }
                        state.cv.notify_all();
                    }
                } exitGuard{state};
                {
                    std::unique_lock lock(state.mutex);
                    const bool unlocked = state.cv.wait_for(
                        lock, std::chrono::seconds(5),
                        [&] { return state.dup2Unlocked || state.dup2Finished; });
                    Require(unlocked && state.dup2Unlocked,
                            "timed out waiting for _dup2 post-unlock hook in delayed reservation test");
                }
                Require(close_nid_postfix(targetKq) == 0, "worker failed to close dup2 replacement descriptor");
                createdKq = __sys_kqueueex_nid_disambig1_nid_postfix("inflight_kq", 0);
            });
            Require(_dup2_nid_disambig1_nid_postfix(pipeFds[1], targetKq) == targetKq,
                    "_dup2 for delayed reservation cleanup test failed");
            Require(state.fired, "_dup2 returned without invoking post-unlock hook in delayed reservation test");
            {
                std::lock_guard lock(state.mutex);
                state.dup2Finished = true;
            }
            state.cv.notify_all();
            worker.join();
        }
        Require(state.fired && state.reserveEntered && state.reservedFd == targetKq,
                "worker did not reserve the reused target descriptor before delayed dup2 cleanup");
        Require(createdKq == state.reservedFd,
                "delayed dup2 cleanup invalidated a newer kqueue reservation");
        Require(IsKqueueDescriptor_nid_no_patch(createdKq), "newly published kqueue missing after delayed dup2 cleanup");
        KernelEvent change{};
        change.ident = 0x99;
        change.filter = GuestEvfiltUser;
        change.flags = static_cast<std::uint16_t>(GuestEvAdd | GuestEvClear);
        Require(kevent_nid_postfix(createdKq, &change, 1, nullptr, 0, nullptr) == 0,
                "kevent EV_ADD on inflight kqueue failed after delayed dup2 cleanup");
        KernelEvent trigger{};
        trigger.ident = 0x99;
        trigger.filter = GuestEvfiltUser;
        trigger.fflags = GuestNoteTrigger;
        KernelEvent out{};
        KernelTimespec pollTimeout{0, 0};
        Require(kevent_nid_postfix(createdKq, &trigger, 1, &out, 1, &pollTimeout) == 1 && out.ident == 0x99,
                "kevent trigger/wait on inflight kqueue failed after delayed dup2 cleanup");
        Require(close_nid_postfix(createdKq) == 0 && close_nid_postfix(pipeFds[0]) == 0 && close_nid_postfix(pipeFds[1]) == 0,
                "closing delayed reservation cleanup test descriptors failed");
    }
}

struct KqueueWaitEnterState {
    int targetFd = -1;
    std::mutex mutex;
    std::condition_variable cv;
    bool waitEntered = false;
};

KqueueWaitEnterState* g_kqueueWaitEnterState = nullptr;

void OnKqueueWaitEnterForTesting(int descriptor) {
    if (g_kqueueWaitEnterState == nullptr || descriptor != g_kqueueWaitEnterState->targetFd) {
        return;
    }
    {
        std::lock_guard lock(g_kqueueWaitEnterState->mutex);
        g_kqueueWaitEnterState->waitEntered = true;
    }
    g_kqueueWaitEnterState->cv.notify_all();
}

struct KqueueWaitEnterScope {
    explicit KqueueWaitEnterScope(KqueueWaitEnterState& state) {
        g_kqueueWaitEnterState = &state;
        SetKqueueWaitEnterHookForTesting(&OnKqueueWaitEnterForTesting);
    }
    ~KqueueWaitEnterScope() {
        SetKqueueWaitEnterHookForTesting(nullptr);
        g_kqueueWaitEnterState = nullptr;
    }
    KqueueWaitEnterScope(const KqueueWaitEnterScope&) = delete;
    KqueueWaitEnterScope& operator=(const KqueueWaitEnterScope&) = delete;
};

struct DescriptorCloseObserverState {
    int targetFd = -1;
    bool notified = false;
    bool descriptorOpenDuringNotify = false;
};

DescriptorCloseObserverState* g_closeObserverState = nullptr;

bool IsNativeDescriptorOpen(int descriptor) {
#ifdef _WIN32
    return ::_get_osfhandle(descriptor) != -1;
#else
    return ::fcntl(descriptor, F_GETFD) >= 0;
#endif
}

void OnDescriptorClosedForTesting(int descriptor) {
    if (g_closeObserverState == nullptr || descriptor != g_closeObserverState->targetFd) {
        return;
    }
    g_closeObserverState->notified = true;
    g_closeObserverState->descriptorOpenDuringNotify = IsNativeDescriptorOpen(descriptor);
}

struct DescriptorCloseObserverScope {
    explicit DescriptorCloseObserverScope(DescriptorCloseObserverState& state) {
        static bool registered = [] {
            RegisterDescriptorCloseObserver_nid_no_patch(&OnDescriptorClosedForTesting);
            return true;
        }();
        static_cast<void>(registered);
        g_closeObserverState = &state;
    }
    ~DescriptorCloseObserverScope() {
        g_closeObserverState = nullptr;
    }
    DescriptorCloseObserverScope(const DescriptorCloseObserverScope&) = delete;
    DescriptorCloseObserverScope& operator=(const DescriptorCloseObserverScope&) = delete;
};

struct SocketDuplicateToOomScope {
    SocketDuplicateToOomScope() { SetSocketDuplicateToFailNextAllocForTesting(true); }
    ~SocketDuplicateToOomScope() { SetSocketDuplicateToFailNextAllocForTesting(false); }
    SocketDuplicateToOomScope(const SocketDuplicateToOomScope&) = delete;
    SocketDuplicateToOomScope& operator=(const SocketDuplicateToOomScope&) = delete;
};

void TestKqueueExDup2FinalizationOnFailure() {
    {
        const int sock = socket_nid_postfix(2, 2, 0);
        Require(sock >= 0, "socket creation for DuplicateTo OOM test failed");
        const int targetKq = __sys_kqueueex_nid_disambig1_nid_postfix("sock_oom_kq", 0);
        Require(targetKq >= 0 && IsKqueueDescriptor_nid_no_patch(targetKq), "kqueue creation for DuplicateTo OOM test failed");

        KqueueWaitEnterState waitState{};
        waitState.targetFd = targetKq;
        int waitResult = 0;
        int waitErrno = 0;
        DescriptorCloseObserverState closeObserverState{};
        closeObserverState.targetFd = targetKq;
        {
            KqueueWaitEnterScope waitScope(waitState);
            std::thread waiter([&] {
                KernelEvent out{};
                waitResult = kevent_nid_postfix(targetKq, nullptr, 0, &out, 1, nullptr);
                waitErrno = *__error_nid_postfix();
            });
            {
                std::unique_lock lock(waitState.mutex);
                const bool entered = waitState.cv.wait_for(
                    lock, std::chrono::seconds(5),
                    [&] { return waitState.waitEntered; });
                Require(entered, "kevent waiter did not reach wait-enter checkpoint before timeout in socket OOM test");
            }
            {
                DescriptorCloseObserverScope observerScope(closeObserverState);
                SocketDuplicateToOomScope oomScope;
                RequireFailure(_dup2_nid_disambig1_nid_postfix(sock, targetKq), GuestEnomem,
                               "_dup2 of socket onto kqueue did not fail with ENOMEM on allocation failure");
            }
            waiter.join();
        }
        Require(closeObserverState.notified,
                "descriptor close observer was not notified on socket DuplicateTo OOM");
        Require(closeObserverState.descriptorOpenDuringNotify,
                "target descriptor was released before close-observer notification completed on socket DuplicateTo OOM");
        Require(waitResult == -1 && waitErrno == GuestEbadf,
                "indefinite kevent waiter was not woken with EBADF after socket DuplicateTo OOM");
        Require(!IsKqueueDescriptor_nid_no_patch(targetKq),
                "kqueue remained registered after socket DuplicateTo OOM");
        RequireFailure(close_nid_postfix(targetKq), GuestEbadf,
                       "target descriptor remained open after socket DuplicateTo OOM");
        Require(close_nid_postfix(sock) == 0, "closing socket after DuplicateTo OOM test failed");
    }

    {
        int pipeFds[2]{-1, -1};
        Require(pipe_nid_postfix(pipeFds) == 0, "pipe creation for file dup2 unwind test failed");
        const int targetKq = __sys_kqueueex_nid_disambig1_nid_postfix("file_unwind_kq", 0);
        Require(targetKq >= 0 && IsKqueueDescriptor_nid_no_patch(targetKq), "kqueue creation for file dup2 unwind test failed");

        KqueueWaitEnterState waitState{};
        waitState.targetFd = targetKq;
        int waitResult = 0;
        int waitErrno = 0;
        KqueueDup2PostUnlockState state{};
        state.targetFd = targetKq;
        state.throwInHook = true;
        bool threw = false;
        {
            KqueueWaitEnterScope waitScope(waitState);
            std::thread waiter([&] {
                KernelEvent out{};
                waitResult = kevent_nid_postfix(targetKq, nullptr, 0, &out, 1, nullptr);
                waitErrno = *__error_nid_postfix();
            });
            {
                std::unique_lock lock(waitState.mutex);
                const bool entered = waitState.cv.wait_for(
                    lock, std::chrono::seconds(5),
                    [&] { return waitState.waitEntered; });
                Require(entered, "kevent waiter did not reach wait-enter checkpoint before timeout in file dup2 unwind test");
            }
            {
                KqueueDup2PostUnlockScope scope(state, false);
                try {
                    _dup2_nid_disambig1_nid_postfix(pipeFds[1], targetKq);
                } catch (const std::runtime_error&) {
                    threw = true;
                }
            }
            waiter.join();
        }
        Require(threw && state.fired, "file dup2 post-unlock unwind test did not throw");
        Require(waitResult == -1 && waitErrno == GuestEbadf,
                "indefinite kevent waiter was not woken with EBADF after file dup2 unwind");
        Require(!IsKqueueDescriptor_nid_no_patch(targetKq),
                "kqueue remained registered after file dup2 unwind");
        Require(close_nid_postfix(targetKq) == 0 && close_nid_postfix(pipeFds[0]) == 0 && close_nid_postfix(pipeFds[1]) == 0,
                "closing file dup2 unwind test descriptors failed");
    }
}

void TestDlAndDynlibQueries() {
    std::vector<KernelModule> refHandles(256);
    std::size_t refActual = 0;
    Require(sceKernelGetModuleList(refHandles.data(), refHandles.size(), &refActual) == 0 && refActual > 0,
            "sceKernelGetModuleList failed");

    std::vector<KernelModule> webHandles(256);
    std::size_t webActual = 0;
    Require(__sys_dl_get_list_nid_disambig1_nid_postfix(webHandles.data(), webHandles.size(), &webActual) == 0,
            "__sys_dl_get_list in libkernel_web failed");
    Require(webActual == refActual && std::memcmp(webHandles.data(), refHandles.data(), refActual * sizeof(KernelModule)) == 0,
            "__sys_dl_get_list output mismatch");

    std::vector<KernelModule> sysHandles(256);
    std::size_t sysActual = 0;
    Require(__sys_dl_get_list_nid_postfix(sysHandles.data(), sysHandles.size(), &sysActual) == 0,
            "__sys_dl_get_list in libkernel_sys failed");
    Require(sysActual == refActual, "libkernel_sys __sys_dl_get_list count mismatch");

    RequireFailure(__sys_dl_get_list_nid_disambig1_nid_postfix(nullptr, 4, &webActual), GuestEfault,
                   "__sys_dl_get_list with null handles did not fail with EFAULT");
    RequireFailure(__sys_dl_get_list_nid_disambig1_nid_postfix(webHandles.data(), webHandles.size(), nullptr), GuestEfault,
                   "__sys_dl_get_list with null actual did not fail with EFAULT");
    RequireFailure(__sys_dl_get_list_nid_disambig1_nid_postfix(webHandles.data(), 0, &webActual), GuestEnomem,
                   "__sys_dl_get_list with zero capacity did not fail with ENOMEM");

    ModuleInfo refInfo{};
    refInfo.st_size = sizeof(refInfo);
    Require(sceKernelGetModuleInfo(refHandles[0], &refInfo) == 0, "sceKernelGetModuleInfo failed");

    ModuleInfo webInfo{};
    webInfo.st_size = sizeof(webInfo);
    Require(__sys_dl_get_info_nid_disambig1_nid_postfix(refHandles[0], &webInfo) == 0,
            "__sys_dl_get_info in libkernel_web failed");
    Require(std::memcmp(&webInfo, &refInfo, sizeof(ModuleInfo)) == 0, "__sys_dl_get_info output mismatch");

    ModuleInfo sysInfo{};
    sysInfo.st_size = sizeof(sysInfo);
    Require(__sys_dl_get_info_nid_postfix(refHandles[0], &sysInfo) == 0,
            "__sys_dl_get_info in libkernel_sys failed");
    Require(std::memcmp(&sysInfo, &refInfo, sizeof(ModuleInfo)) == 0, "libkernel_sys __sys_dl_get_info output mismatch");

    RequireFailure(__sys_dl_get_info_nid_disambig1_nid_postfix(refHandles[0], nullptr), GuestEfault,
                   "__sys_dl_get_info with null info did not fail with EFAULT");
    ModuleInfo badSize{};
    badSize.st_size = 0;
    RequireFailure(__sys_dl_get_info_nid_disambig1_nid_postfix(refHandles[0], &badSize), GuestEinval,
                   "__sys_dl_get_info with zero st_size did not fail with EINVAL");
    ModuleInfo missingInfo{};
    missingInfo.st_size = sizeof(missingInfo);
    RequireFailure(__sys_dl_get_info_nid_disambig1_nid_postfix(0x7fffffff, &missingInfo), GuestEsrch,
                   "__sys_dl_get_info with unknown handle did not fail with ESRCH");

    std::vector<KernelModule> refHandles2(256);
    std::size_t refActual2 = 0;
    Require(sceKernelGetModuleList2(refHandles2.data(), refHandles2.size(), &refActual2) == 0 && refActual2 > 0,
            "sceKernelGetModuleList2 failed");

    std::vector<KernelModule> webHandles2(256);
    std::size_t webActual2 = 0;
    Require(__sys_dynlib_get_list2_nid_disambig1_nid_postfix(webHandles2.data(), webHandles2.size(), &webActual2) == 0,
            "__sys_dynlib_get_list2 in libkernel_web failed");
    Require(webActual2 == refActual2 && std::memcmp(webHandles2.data(), refHandles2.data(), refActual2 * sizeof(KernelModule)) == 0,
            "__sys_dynlib_get_list2 output mismatch");

    std::vector<KernelModule> sysHandles2(256);
    std::size_t sysActual2 = 0;
    Require(__sys_dynlib_get_list2_nid_postfix(sysHandles2.data(), sysHandles2.size(), &sysActual2) == 0,
            "__sys_dynlib_get_list2 in libkernel_sys failed");
    Require(sysActual2 == refActual2, "libkernel_sys __sys_dynlib_get_list2 count mismatch");

    RequireFailure(__sys_dynlib_get_list2_nid_disambig1_nid_postfix(nullptr, 4, &webActual2), GuestEfault,
                   "__sys_dynlib_get_list2 with null handles did not fail with EFAULT");
    RequireFailure(__sys_dynlib_get_list2_nid_disambig1_nid_postfix(webHandles2.data(), 0, &webActual2), GuestEnomem,
                   "__sys_dynlib_get_list2 with zero capacity did not fail with ENOMEM");

    ModuleInfo refInfo2{};
    refInfo2.st_size = sizeof(refInfo2);
    Require(sceKernelGetModuleInfo2(refHandles2[0], &refInfo2) == 0, "sceKernelGetModuleInfo2 failed");

    ModuleInfo webInfo2{};
    webInfo2.st_size = sizeof(webInfo2);
    Require(__sys_dynlib_get_info2_nid_disambig1_nid_postfix(refHandles2[0], &webInfo2) == 0,
            "__sys_dynlib_get_info2 in libkernel_web failed");
    Require(std::memcmp(&webInfo2, &refInfo2, sizeof(ModuleInfo)) == 0, "__sys_dynlib_get_info2 output mismatch");

    ModuleInfo sysInfo2{};
    sysInfo2.st_size = sizeof(sysInfo2);
    Require(__sys_dynlib_get_info2_nid_postfix(refHandles2[0], &sysInfo2) == 0,
            "__sys_dynlib_get_info2 in libkernel_sys failed");
    Require(std::memcmp(&sysInfo2, &refInfo2, sizeof(ModuleInfo)) == 0, "libkernel_sys __sys_dynlib_get_info2 output mismatch");

    RequireFailure(__sys_dynlib_get_info2_nid_disambig1_nid_postfix(refHandles2[0], nullptr), GuestEfault,
                   "__sys_dynlib_get_info2 with null info did not fail with EFAULT");
    RequireFailure(__sys_dynlib_get_info2_nid_disambig1_nid_postfix(refHandles2[0], &badSize), GuestEinval,
                   "__sys_dynlib_get_info2 with zero st_size did not fail with EINVAL");
    RequireFailure(__sys_dynlib_get_info2_nid_disambig1_nid_postfix(0x7fffffff, &missingInfo), GuestEsrch,
                   "__sys_dynlib_get_info2 with unknown handle did not fail with ESRCH");

    for (std::size_t i = 0; i < refActual; ++i) {
        bool inTitleList = false;
        for (std::size_t j = 0; j < refActual2; ++j) {
            if (refHandles[i] == refHandles2[j]) {
                inTitleList = true;
                break;
            }
        }
        if (!inTitleList) {
            ModuleInfo blocked{};
            blocked.st_size = sizeof(blocked);
            RequireFailure(__sys_dynlib_get_info2_nid_disambig1_nid_postfix(refHandles[i], &blocked), GuestEperm,
                           "__sys_dynlib_get_info2 on a system module did not fail with EPERM");
            break;
        }
    }
}

} // namespace

int main() {
    TestDup2();
    TestFstat();
    TestExec();
    TestSocketClose();
    TestDevelopmentMode();
    TestGetGPI();
    TestNamedObject();
    TestRandomizedPath();
    TestWait4();
    TestRdup();
    TestKqueueEx();
    TestKqueueExDup2DuringCreation();
    TestKqueueExDup2DelayedCleanup();
    TestKqueueExDup2FinalizationOnFailure();
    TestDlAndDynlibQueries();
    return 0;
}
