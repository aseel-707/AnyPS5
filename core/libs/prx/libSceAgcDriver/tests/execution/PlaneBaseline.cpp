#include "prx/libSceAgcDriver/Graphics/include/PlaneBaseline.hpp"
#include <cstdio>
#include <exception>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::PlaneBaseline;
using AgcDriver::GuestMemory::DigestPageBytes;

constexpr std::size_t Block = 65536;
constexpr std::size_t PlaneBytes = 5 * Block;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename Action>
bool Refused(Action&& action) {
    try {
        action();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

std::vector<std::byte> Random(std::mt19937_64& random, std::size_t bytes) {
    std::vector<std::byte> data(bytes);
    for (auto& value : data) value = static_cast<std::byte>(random());
    return data;
}

void MatchesFullCopy() {
    std::mt19937_64 random(1);
    auto memory = Random(random, PlaneBytes);
    PlaneBaseline digested(PlaneBytes, true);
    PlaneBaseline copied(PlaneBytes, false);
    digested.Store(0, memory);
    copied.Store(0, memory);
    const auto agree = [&](const std::string& phase) {
        for (std::size_t at = 0; at < PlaneBytes; at += DigestPageBytes) {
            const auto page = std::span<const std::byte>(memory).subspan(at, DigestPageBytes);
            Require(digested.Equals(at, page) == copied.Equals(at, page), phase + ": the digests and the copy disagree on the page at " + std::to_string(at));
        }
    };
    Require(digested.Equals(0, memory) && copied.Equals(0, memory), "a stored plane does not equal itself");
    for (unsigned step = 0; step < 400; ++step) {
        const auto at = random() % PlaneBytes;
        memory[at] ^= static_cast<std::byte>(1u << (random() % 8));
        Require(!digested.Equals(at / Block * Block, std::span<const std::byte>(memory).subspan(at / Block * Block, Block)), "a changed bit was not seen at " + std::to_string(at));
        agree("after a CPU write");
        if (step % 3 == 0) {
            const auto unit = at / Block * Block;
            const auto stored = std::span<const std::byte>(memory).subspan(unit, Block);
            digested.Store(unit, stored);
            copied.Store(unit, stored);
            agree("after a block store");
        } else {
            const auto page = at / DigestPageBytes * DigestPageBytes;
            const auto stored = std::span<const std::byte>(memory).subspan(page, DigestPageBytes);
            PlaneBaseline seenDigests = digested;
            PlaneBaseline seenBytes = copied;
            seenDigests.Store(page, stored);
            seenBytes.Store(page, stored);
            digested.Take(seenDigests, page, DigestPageBytes);
            copied.Take(seenBytes, page, DigestPageBytes);
            agree("after taking an observed page");
        }
    }
}

void HoldsDigestsAlone() {
    const PlaneBaseline digested(PlaneBytes, true);
    const PlaneBaseline copied(PlaneBytes, false);
    Require(digested.Size() == PlaneBytes && copied.Size() == PlaneBytes, "a baseline does not report its plane's size");
    Require(digested.HeldBytes() == PlaneBytes / DigestPageBytes * sizeof(std::uint64_t), "a digested baseline holds more than one digest per page");
    Require(copied.HeldBytes() == PlaneBytes, "a copied baseline does not hold its plane");
    Require(PlaneBaseline{}.Empty() && !digested.Empty(), "an empty baseline is not told apart from a held one");
}

void RefusesInexactRanges() {
    std::vector<std::byte> data(2 * DigestPageBytes);
    const auto part = [&](std::size_t bytes) { return std::span<const std::byte>(data).first(bytes); };
    PlaneBaseline digested(PlaneBytes, true);
    Require(Refused([&] { digested.Store(16, part(DigestPageBytes)); }), "a store that begins inside a page was digested");
    Require(Refused([&] { digested.Store(0, part(DigestPageBytes + 16)); }), "a store that ends inside a page was digested");
    Require(Refused([&] { static_cast<void>(digested.Equals(0, part(100))); }), "part of a page was compared with its digest");
    Require(Refused([&] { digested.Store(PlaneBytes - DigestPageBytes, part(2 * DigestPageBytes)); }), "a store past the plane was accepted");
    Require(Refused([&] { PlaneBaseline(DigestPageBytes + 1, true); }), "a plane that ends inside a page was digested");
    PlaneBaseline copied(PlaneBytes, false);
    Require(Refused([&] { digested.Take(copied, 0, DigestPageBytes); }), "a digested baseline took bytes from a copied one");
    copied.Store(16, part(100));
    Require(copied.Equals(16, part(100)), "a copied baseline refused a range inside a page");
}

}

int main() {
    try {
        MatchesFullCopy();
        HoldsDigestsAlone();
        RefusesInexactRanges();
        std::puts("plane baselines kept as page digests see what full copies see");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
