#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/RuntimeSwitches.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// #18281: on Windows, write-watch reports a read that faults in a demand-zero page as a write. The
// driver's read primitives must leave never-written pages unreported, while a guest store (also a
// zero store, #18144) made after or during the read is still collected.

#ifdef _WIN32
namespace {

using namespace AgcDriver::GuestMemory;
using AgcDriver::Graphics::RuntimeSwitch;
namespace RuntimeSwitches = AgcDriver::Graphics::RuntimeSwitches;

constexpr std::size_t Page = 4096;
constexpr std::size_t Block = 65536;
constexpr std::size_t Bytes = 8u << 20u;
constexpr std::size_t Mib = 1u << 20u;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct Arena {
    std::byte* memory = nullptr;
    Arena() {
        memory = static_cast<std::byte*>(GuestArena::GuestArenaAllocate_nid_postfix(Bytes, Block));
        Require(memory != nullptr, "the guest arena allocation failed");
        Commit();
    }
    ~Arena() {
        GuestArena::GuestArenaReset_nid_postfix(memory, Bytes);
        GuestArena::GuestArenaRelease_nid_postfix(memory, Bytes);
    }
    void Commit() const {
        GuestArena::GuestArenaCommit_nid_postfix(memory, Bytes, PAGE_READWRITE, Bytes);
    }
    void Recommit() const {
        GuestArena::GuestArenaReset_nid_postfix(memory, Bytes);
        Commit();
    }
    std::uint64_t At(std::size_t offset) const {
        return reinterpret_cast<std::uint64_t>(memory) + offset;
    }
    void Store(std::size_t offset, std::uint8_t value) const {
        reinterpret_cast<volatile std::uint8_t*>(memory)[offset] = value;
    }
};

bool Zero(std::span<const std::byte> bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::byte value) { return value == std::byte{0}; });
}

void CheckReadsLeaveNeverWrittenPagesUnreported(const Arena& arena) {
    const auto before = CollectWritesUncached(arena.At(0), Bytes);
    Require(before != 0, "the first collect failed");
    std::vector<std::byte> copy(Bytes, std::byte{0x5a});
    CopyGuestBytes(copy.data(), arena.memory, 2 * Mib);
    Require(Zero(std::span(copy).first(2 * Mib)), "CopyGuestBytes over never-written pages did not return zeros");
    Read(arena.At(2 * Mib), std::span(copy).subspan(2 * Mib, Mib));
    ReadCommitted(arena.At(3 * Mib), std::span(copy).subspan(3 * Mib, Mib));
    Require(Zero(std::span(copy).first(4 * Mib)), "Read or ReadCommitted over never-written pages did not return zeros");
    const std::vector<std::byte> zeros(2 * Mib);
    std::vector<std::byte> nonzero(Mib);
    nonzero[Mib / 2 + 3] = std::byte{1};
    Require(EqualsCommitted(arena.At(4 * Mib), std::span(zeros).first(Mib)), "EqualsCommitted over never-written pages did not equal zeros");
    Require(!EqualsCommitted(arena.At(5 * Mib), nonzero), "EqualsCommitted over never-written pages equalled a nonzero byte");
    Require(CompareMapped(arena.At(6 * Mib), std::span(zeros).first(Mib)) == Compare::Equal, "CompareMapped over never-written pages did not equal zeros");
    Require(CompareMapped(arena.At(7 * Mib), nonzero) == Compare::Differs, "CompareMapped over never-written pages did not differ from a nonzero byte");
    const auto after = CollectWritesUncached(arena.At(0), Bytes);
    Require(after != 0, "the collect after the reads failed");
    Require(UnchangedSince(arena.At(0), Bytes, before), "the driver's own reads of never-written pages were collected as guest writes");

    arena.Store(5 * Page + 17, 0);
    arena.Store(40 * Block + 9, 7);
    Require(CollectWritesUncached(arena.At(0), Bytes) != 0, "the collect after the stores failed");
    Require(WrittenSince(arena.At(5 * Page), Page, after), "a guest zero store after a driver read was not collected");
    Require(WrittenSince(arena.At(40 * Block), Page, after), "a guest store after a driver read was not collected");
    Require(UnchangedSince(arena.At(Block), 39 * Block, after) && UnchangedSince(arena.At(41 * Block), Bytes - 41 * Block, after), "pages no store reached were collected as written");
    CopyGuestBytes(copy.data(), arena.memory, Bytes);
    Require(copy[40 * Block + 9] == std::byte{7}, "a read after a guest store did not return the stored byte");
}

void CheckStoresRacingAReadAreReported(Arena& arena) {
    std::vector<std::byte> copy(2 * Mib);
    for (std::size_t round = 0; round < 200; ++round) {
        arena.Recommit();
        const auto zeroPage = (round * 7) % (2 * Mib / Page);
        const auto valuePage = (zeroPage + 2 * Mib / Page / 2) % (2 * Mib / Page);
        const auto before = CollectWritesUncached(arena.At(0), 2 * Mib);
        Require(before != 0, "the collect before the race failed");
        std::atomic<bool> ready{false};
        std::atomic<bool> go{false};
        std::thread guest([&] {
            ready.store(true);
            while (!go.load()) std::this_thread::yield();
            arena.Store(zeroPage * Page + 64, 0);
            arena.Store(valuePage * Page + 64, 7);
        });
        while (!ready.load()) std::this_thread::yield();
        go.store(true);
        CopyGuestBytes(copy.data(), arena.memory, copy.size());
        guest.join();
        const auto value = copy[valuePage * Page + 64];
        Require(value == std::byte{0} || value == std::byte{7}, "a read racing a guest store returned a byte the guest never held");
        Require(CollectWritesUncached(arena.At(0), 2 * Mib) != 0, "the collect after the race failed");
        Require(WrittenSince(arena.At(zeroPage * Page), Page, before), "a guest zero store racing a driver read was not collected (round " + std::to_string(round) + ")");
        Require(WrittenSince(arena.At(valuePage * Page), Page, before), "a guest store racing a driver read was not collected (round " + std::to_string(round) + ")");
    }
}

std::vector<bool> KnownZeroPages(const Arena& arena) {
    struct Found {
        std::vector<bool> pages;
        std::uint64_t base;
    } found{std::vector<bool>(Bytes / Page), arena.At(0)};
    GuestArena::GuestArenaKnownZero_nid_no_patch(static_cast<std::uintptr_t>(arena.At(0)), Bytes, [](void* context, std::uintptr_t begin, std::uintptr_t end) {
        auto& result = *static_cast<Found*>(context);
        for (auto at = begin; at < end; at += Page) result.pages[(at - result.base) / Page] = true;
    }, &found);
    return found.pages;
}

struct FewerMapLocks {
    explicit FewerMapLocks(bool set) : before(RuntimeSwitches::Set(RuntimeSwitch::FewerMapLocks)) {
        RuntimeSwitches::Assign(RuntimeSwitch::FewerMapLocks, set);
    }
    ~FewerMapLocks() { RuntimeSwitches::Assign(RuntimeSwitch::FewerMapLocks, before); }
    FewerMapLocks(const FewerMapLocks&) = delete;
    FewerMapLocks& operator=(const FewerMapLocks&) = delete;

private:
    bool before;
};

void CheckWritesForgetKnownZeroPages(const Arena& arena, bool fewerLocks) {
    const FewerMapLocks locks(fewerLocks);
    const std::string with = fewerLocks ? " with fewer map locks" : " with every map lock";
    arena.Recommit();
    std::vector<bool> expected(Bytes / Page, true);
    const auto forgotten = [&](std::size_t first, std::size_t pages) { std::fill_n(expected.begin() + static_cast<std::ptrdiff_t>(first), pages, false); };
    Require(KnownZeroPages(arena) == expected, "a fresh commit is not known zero" + with);
    MarkWritten(arena.At(5 * Page + 100), 8);
    forgotten(5, 1);
    MarkPossiblyWritten(arena.At(9 * Page - 1), 2);
    forgotten(8, 2);
    std::uint64_t order = 0;
    MarkPossiblyWritten(arena.At(20 * Page), 3 * Page, order);
    forgotten(20, 3);
    ForgetKnownZero(arena.At(40 * Page + 1), Page);
    forgotten(40, 2);
    Require(KnownZeroPages(arena) == expected, "a noted write left its pages known zero or changed their neighbours" + with);
    MarkWritten(arena.At(5 * Page), Page);
    ForgetKnownZero(arena.At(8 * Page), 2 * Page);
    ForgetKnownZero(arena.At(0), 0);
    Require(KnownZeroPages(arena) == expected, "a second write over forgotten pages changed their neighbours" + with);
    ForgetKnownZero(arena.At(4 * Page), 38 * Page);
    forgotten(4, 38);
    Require(KnownZeroPages(arena) == expected, "a write over forgotten and known zero pages left some known zero" + with);
    ForgetKnownZero(arena.At(0), Bytes);
    Require(KnownZeroPages(arena) == std::vector<bool>(Bytes / Page), "a write over the whole range left pages known zero" + with);
    arena.Recommit();
    Require(KnownZeroPages(arena) == std::vector<bool>(Bytes / Page, true), "memory committed again is not known zero" + with);
}

std::atomic<bool> lockHeld{false};
std::atomic<bool> lockReleased{false};

bool HoldMapLock() {
    lockHeld.store(true);
    while (!lockReleased.load()) std::this_thread::yield();
    return false;
}

bool Becomes(const std::atomic<bool>& value, std::chrono::milliseconds limit) {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (!value.load() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return value.load();
}

bool ForgetsBesideTheMapLock(const Arena& arena, std::size_t page, std::chrono::milliseconds limit) {
    lockHeld.store(false);
    lockReleased.store(false);
    GuestArena::GuestArenaSetArmGate_nid_no_patch(&HoldMapLock);
    std::thread holder([&] {
        std::array<void*, 64> pages{};
        std::size_t count = pages.size();
        GuestArena::GuestArenaCollectWrites_nid_postfix(static_cast<std::uintptr_t>(arena.At(0)), Bytes, pages.data(), &count, true);
    });
    const auto held = Becomes(lockHeld, std::chrono::seconds(10));
    std::atomic<bool> done{false};
    std::thread writer([&] {
        ForgetKnownZero(arena.At(page * Page), Page);
        done.store(true);
    });
    const auto beside = Becomes(done, limit);
    lockReleased.store(true);
    holder.join();
    writer.join();
    GuestArena::GuestArenaSetArmGate_nid_no_patch(nullptr);
    Require(held, "the collect never held the lock of the memory map");
    return beside;
}

void CheckWritesOverWrittenPagesSkipTheMapLock(const Arena& arena) {
    constexpr auto Long = std::chrono::seconds(10);
    constexpr auto Short = std::chrono::milliseconds(100);
    arena.Recommit();
    ForgetKnownZero(arena.At(5 * Page), Page);
    {
        const FewerMapLocks locks(false);
        Require(!ForgetsBesideTheMapLock(arena, 5, Short), "the control did not wait for the lock of the memory map");
    }
    const FewerMapLocks locks(true);
    Require(ForgetsBesideTheMapLock(arena, 5, Long), "a write over pages that are not known zero waited for the lock of the memory map");
    Require(!ForgetsBesideTheMapLock(arena, 6, Short), "a write over a known zero page did not take the lock of the memory map");
    auto expected = std::vector<bool>(Bytes / Page, true);
    expected[5] = false;
    expected[6] = false;
    Require(KnownZeroPages(arena) == expected, "a write that waited for the lock of the memory map did not forget its page");
}

}
#endif

int main() {
#ifdef _WIN32
    try {
        if (!AgcDriver::GuestMemory::WriteWatched()) {
            std::cout << "guest read known-zero test skipped: the guest arena is not write watched\n";
            return 77;
        }
        Arena arena;
        CheckReadsLeaveNeverWrittenPagesUnreported(arena);
        CheckStoresRacingAReadAreReported(arena);
        CheckWritesForgetKnownZeroPages(arena, false);
        CheckWritesForgetKnownZeroPages(arena, true);
        CheckWritesOverWrittenPagesSkipTheMapLock(arena);
        std::cout << "guest read known-zero tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
#else
    std::cout << "guest read known-zero test skipped: only Windows write-watch reports a read as a write\n";
    return 77;
#endif
}
