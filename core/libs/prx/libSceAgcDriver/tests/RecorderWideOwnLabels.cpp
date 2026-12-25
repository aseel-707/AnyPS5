#include "prx/libSceAgcDriver/Execution/include/Driver/Synchronization/WaitMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/Pm4.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>

using AgcDriver::Graphics::Recorder;

void TestWideOwnLabels(Recorder& recorder, bool expectVeto) {
    const auto require = [](bool ok, const char* message) { if (!ok) throw std::runtime_error(message); };
    constexpr std::uint32_t own = 0x20, foreign = 0x21;
    alignas(64) std::array<std::uint32_t, 32> memory{};
    std::array<std::uint32_t, 17> payload{};
    payload[14] = 0x11223344;
    payload[15] = 0xaabbccdd;
    memory[16] = 1;
    const auto at = [&](std::size_t i) { return reinterpret_cast<std::uintptr_t>(memory.data() + i); };
    const auto read = [&](std::size_t i, std::size_t n, std::uint32_t q, bool includeWide) { return Recorder::UnlandedOwnLabel(at(i), n, q, includeWide); };
    const auto note = [&](std::size_t i, std::size_t n, std::uint64_t stamp, std::uint32_t q) { recorder.NoteLabel(at(i), std::as_bytes(std::span(payload).first(n)), stamp, q); };
    recorder.Activate();
    note(0, 17, 10, own);
    require(read(16, 4, own, false).mask == 0, "OFF control changed");
    const auto word = read(16, 4, own, true), pair = read(14, 8, own, true);
    require(word.mask == 0xffffffffull && word.value == 0, "own unlanded 68-byte reset of last dword was invisible");
    require(pair.mask == ~0ull && pair.value == 0xaabbccdd11223344ull, "wrong data or width from wide label");
    require(read(17, 4, own, true).mask == 0 && read(16, 4, foreign, true).mask == 0, "wide label covered its exclusive end or a foreign queue");
    const auto last = static_cast<std::uint64_t>(at(16));
    const std::array<std::uint32_t, 7> wait{0xc0053c00, 0x13, static_cast<std::uint32_t>(last), static_cast<std::uint32_t>(last >> 32u), 1, ~0u, 0x19};
    require(AgcDriver::Pm4::WaitSatisfiedUnchecked(wait), "fixture did not contain the old satisfying memory value");
    require(AgcDriver::DriverDetail::OwnStoreRejects(wait, last, 4, own) == expectVeto, "runtime switch did not select the expected memory veto");
    note(15, 1, 11, foreign);
    require(read(14, 8, own, true).mask == 0xffffffffull, "newer foreign narrow store did not replace the high dword");
    note(1, 17, 12, foreign);
    require(read(16, 4, own, true).mask == 0 && read(16, 4, foreign, true).mask != 0, "older own wide store won over a newer foreign wide store");
    note(1, 17, 13, own);
    recorder.NotePendingWrite(at(16), 4);
    require(read(16, 4, own, true).mask == 0, "overwritten wide value was treated as pending");
    recorder.Sync();
    require(read(1, 4, own, true).mask == 0, "retired wide label outlived its batch");
}
