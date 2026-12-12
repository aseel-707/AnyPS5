#include "prx/libScePadTracker/include/Api.hpp"
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool value) { if (!value) std::abort(); }

constexpr int kErrNotInitialized = static_cast<int>(0x80c40001);
constexpr int kErrAlreadyInitialized = static_cast<int>(0x80c40002);
constexpr int kErrInvalidArg = static_cast<int>(0x80c40003);
constexpr int kErrHandleNotFound = static_cast<int>(0x80c40004);
constexpr std::uint32_t kFill = 0xaaaaaaaau;

std::array<std::uint8_t, 0x40> MakeUpdateRecord(std::array<std::int32_t, 4> handles, const std::array<std::uint8_t, 0x18>& payload) {
    std::array<std::uint8_t, 0x40> record{};
    for (std::size_t i = 0; i < handles.size(); ++i) {
        std::memcpy(record.data() + i * sizeof(std::int32_t), &handles[i], sizeof(handles[i]));
    }
    std::memcpy(record.data() + 0x10, payload.data(), payload.size());
    return record;
}

}

int main() {
    std::array<std::uint32_t, 2> first{kFill, kFill};
    std::array<std::uint32_t, 2> second{kFill, kFill};

    Require(scePadTrackerGetWorkingMemorySize(nullptr, nullptr) == kErrInvalidArg);
    Require(scePadTrackerGetWorkingMemorySize(reinterpret_cast<std::uint32_t*>(0x10), second.data()) == kErrInvalidArg);
    Require(scePadTrackerGetWorkingMemorySize(first.data(), reinterpret_cast<std::uint32_t*>(0x10)) == kErrInvalidArg);
    Require(scePadTrackerGetWorkingMemorySize(first.data(), nullptr) == kErrInvalidArg);
    Require(scePadTrackerGetWorkingMemorySize(nullptr, second.data()) == kErrInvalidArg);
    Require(first[0] == kFill && first[1] == kFill && second[0] == kFill && second[1] == kFill);

    Require(scePadTrackerGetWorkingMemorySize(first.data(), second.data()) == 0);
    Require(first[0] == 0x800000 && second[0] == 0x800000);
    Require(first[1] == kFill && second[1] == kFill);

    static std::array<std::uint8_t, 0xc000> memoryStorage{};
    auto* const memoryA = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(memoryStorage.data()) + 0x3fff) & ~static_cast<std::uintptr_t>(0x3fff));
    auto* const memoryB = memoryA + 0x4000;
    std::array<std::uint8_t, 0x18> state{};
    state.fill(0x5a);
    std::array<std::uint8_t, 0x40> updateRecord{};
    updateRecord.fill(0x3c);

    Require(scePadTrackerTerm() == kErrNotInitialized);
    Require(scePadTrackerCalibrate() == kErrNotInitialized);
    Require(scePadTrackerReadState(1, state.data()) == kErrNotInitialized);
    Require(scePadTrackerReadState(0, state.data()) == kErrNotInitialized);
    Require(scePadTrackerReadState(1, nullptr) == kErrNotInitialized);
    Require(scePadTrackerUpdate(nullptr) == kErrNotInitialized);
    Require(scePadTrackerUpdate(updateRecord.data()) == kErrNotInitialized);

    Require(scePadTrackerInit(nullptr, memoryB, 0, 0) == kErrInvalidArg);
    Require(scePadTrackerInit(memoryA + 0x10, memoryB, 0, 0) == kErrInvalidArg);
    Require(scePadTrackerInit(memoryA, nullptr, 0, 0) == kErrInvalidArg);
    Require(scePadTrackerInit(memoryA, memoryB + 0x10, 0, 0) == kErrInvalidArg);
    Require(scePadTrackerInit(memoryA, memoryB, -1, 0) == kErrInvalidArg);
    Require(scePadTrackerInit(memoryA, memoryB, 7, 0) == kErrInvalidArg);
    Require(scePadTrackerInit(memoryA, memoryB, 0, -1) == kErrInvalidArg);
    Require(scePadTrackerInit(memoryA, memoryB, 0, 8) == kErrInvalidArg);
    Require(scePadTrackerTerm() == kErrNotInitialized);

    Require(scePadTrackerInit(memoryA, memoryB, 6, 7) == 0);
    Require(scePadTrackerInit(memoryA, memoryB, 0, 0) == kErrAlreadyInitialized);
    Require(scePadTrackerInit(nullptr, memoryB, 0, 0) == kErrInvalidArg);
    Require(scePadTrackerCalibrate() == 0);

    Require(scePadTrackerReadState(1, nullptr) == kErrInvalidArg);
    Require(scePadTrackerReadState(0, nullptr) == kErrInvalidArg);
    errno = EAGAIN;
    Require(scePadTrackerReadState(1, reinterpret_cast<void*>(0x10)) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(scePadTrackerReadState(0, state.data()) == kErrHandleNotFound);
    Require(scePadTrackerReadState(-1, state.data()) == kErrHandleNotFound);
    Require(scePadTrackerReadState(1, state.data()) == kErrHandleNotFound);
    Require(state[0] == 0x5a && state[0x17] == 0x5a);

    Require(scePadTrackerUpdate(nullptr) == kErrInvalidArg);
    errno = EAGAIN;
    Require(scePadTrackerUpdate(reinterpret_cast<const void*>(0x10)) == kErrInvalidArg);
    Require(errno == EAGAIN);

    std::array<std::uint8_t, 0x18> payloadA{};
    for (std::size_t i = 0; i < payloadA.size(); ++i) payloadA[i] = static_cast<std::uint8_t>(0x10 + i);
    const auto singleHandleRecord = MakeUpdateRecord({1, 0, 0, 0}, payloadA);
    Require(scePadTrackerUpdate(singleHandleRecord.data()) == 0);
    Require(scePadTrackerCalibrate() == 0);

    state.fill(0x5a);
    Require(scePadTrackerReadState(1, state.data()) == 0);
    Require(state == payloadA);
    state.fill(0x5a);
    Require(scePadTrackerReadState(0, state.data()) == kErrHandleNotFound);
    Require(scePadTrackerReadState(-1, state.data()) == kErrHandleNotFound);
    Require(scePadTrackerReadState(2, state.data()) == kErrHandleNotFound);
    Require(state[0] == 0x5a && state[0x17] == 0x5a);

    std::array<std::uint8_t, 0x18> payloadB{};
    for (std::size_t i = 0; i < payloadB.size(); ++i) payloadB[i] = static_cast<std::uint8_t>(0x80 + i);
    const auto multiHandleRecord = MakeUpdateRecord({1, 2, 3, 4}, payloadB);
    Require(scePadTrackerUpdate(multiHandleRecord.data()) == 0);
    for (std::int32_t handle = 1; handle <= 4; ++handle) {
        state.fill(0x5a);
        Require(scePadTrackerReadState(handle, state.data()) == 0);
        Require(state == payloadB);
    }
    state.fill(0x5a);
    Require(scePadTrackerReadState(5, state.data()) == kErrHandleNotFound);
    Require(state[0] == 0x5a && state[0x17] == 0x5a);

    std::array<std::uint8_t, 0x18> payloadC{};
    payloadC.fill(0xc3);
    const auto dedupRecord = MakeUpdateRecord({7, 7, 0, -1}, payloadC);
    Require(scePadTrackerUpdate(dedupRecord.data()) == 0);
    state.fill(0x5a);
    Require(scePadTrackerReadState(7, state.data()) == 0);
    Require(state == payloadC);
    Require(scePadTrackerReadState(1, state.data()) == kErrHandleNotFound);
    Require(scePadTrackerReadState(0, state.data()) == kErrHandleNotFound);
    Require(scePadTrackerReadState(-1, state.data()) == kErrHandleNotFound);

    Require(scePadTrackerUpdate(nullptr) == kErrInvalidArg);
    Require(scePadTrackerUpdate(reinterpret_cast<const void*>(0x10)) == kErrInvalidArg);
    state.fill(0x5a);
    Require(scePadTrackerReadState(7, state.data()) == 0);
    Require(state == payloadC);

    Require(scePadTrackerUpdate(updateRecord.data()) == 0);
    state.fill(0x5a);
    Require(scePadTrackerReadState(0x3c3c3c3c, state.data()) == 0);
    Require(state[0] == 0x3c && state[0x17] == 0x3c);
    state.fill(0x5a);
    Require(scePadTrackerReadState(0, state.data()) == kErrHandleNotFound);
    Require(scePadTrackerReadState(1, state.data()) == kErrHandleNotFound);
    Require(state[0] == 0x5a && state[0x17] == 0x5a);

#ifndef _WIN32
    const long pageSizeRaw = sysconf(_SC_PAGESIZE);
    Require(pageSizeRaw > 0);
    const std::size_t pageSize = static_cast<std::size_t>(pageSizeRaw);
    void* mapped = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapped != MAP_FAILED);
    auto* const pages = static_cast<std::uint8_t*>(mapped);
    Require(mprotect(pages + pageSize, pageSize, PROT_NONE) == 0);

    errno = EAGAIN;
    Require(scePadTrackerUpdate(pages + pageSize - 0x20) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(scePadTrackerUpdate(pages + pageSize - 0x40) == 0);
    Require(scePadTrackerReadState(0x3c3c3c3c, state.data()) == kErrHandleNotFound);

    std::memcpy(pages + pageSize - 0x40, singleHandleRecord.data(), singleHandleRecord.size());
    Require(scePadTrackerUpdate(pages + pageSize - 0x40) == 0);
    errno = EAGAIN;
    Require(scePadTrackerReadState(1, pages + pageSize - 0x10) == kErrInvalidArg);
    Require(errno == EAGAIN);
    std::memset(pages + pageSize - 0x18, 0x5a, 0x18);
    Require(scePadTrackerReadState(1, pages + pageSize - 0x18) == 0);
    Require(std::memcmp(pages + pageSize - 0x18, payloadA.data(), payloadA.size()) == 0);
    Require(scePadTrackerReadState(2, pages + pageSize - 0x18) == kErrHandleNotFound);

    Require(mprotect(pages, pageSize, PROT_READ) == 0);
    errno = EAGAIN;
    Require(scePadTrackerReadState(1, pages) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(scePadTrackerUpdate(pages) == 0);
    Require(scePadTrackerReadState(1, state.data()) == kErrHandleNotFound);

    Require(munmap(mapped, pageSize * 2) == 0);
#endif

    Require(scePadTrackerUpdate(singleHandleRecord.data()) == 0);
    Require(scePadTrackerReadState(1, state.data()) == 0);
    Require(scePadTrackerTerm() == 0);
    Require(scePadTrackerTerm() == kErrNotInitialized);
    Require(scePadTrackerUpdate(updateRecord.data()) == kErrNotInitialized);
    Require(scePadTrackerReadState(1, state.data()) == kErrNotInitialized);
    Require(scePadTrackerInit(memoryA, memoryB, 0, 0) == 0);
    state.fill(0x5a);
    Require(scePadTrackerReadState(1, state.data()) == kErrHandleNotFound);
    Require(state[0] == 0x5a && state[0x17] == 0x5a);
    Require(scePadTrackerUpdate(singleHandleRecord.data()) == 0);
    Require(scePadTrackerReadState(1, state.data()) == 0);
    Require(state == payloadA);
    Require(scePadTrackerTerm() == 0);
    return 0;
}
