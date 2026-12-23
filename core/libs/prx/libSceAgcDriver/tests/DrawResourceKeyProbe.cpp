#include "prx/libSceAgcDriver/Graphics/include/DrawResourceKeyProbe.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

using namespace AgcDriver::Graphics;

namespace {
using Index = std::unordered_map<ResourceKey, unsigned, ResourceKeyHash, std::equal_to<>>;

ResourceKey makeKey(std::size_t words, std::uint32_t seed) {
    ResourceKey key(words, 0xffffffffu);
    for (std::size_t i = 1; i < words; ++i) key[i] = (seed = seed * 1664525u + 1013904223u);
    return key;
}

struct Constant {
    using is_transparent = void;
    std::size_t operator()(const ResourceKey&) const noexcept { return 17; }
    std::size_t operator()(const HashedResourceKey& key) const noexcept { return key.digest; }
};

bool check() {
    std::unordered_map<ResourceKey, unsigned, Constant, std::equal_to<>> collisions;
    const auto first = makeKey(17, 1), second = makeKey(17, 2), missing = makeKey(17, 3);
    collisions.emplace(first, 1); collisions.emplace(second, 2);
    for (bool on : {false, true}) {
        unsigned hashes = 0;
        auto counter = [&](const ResourceKey&) { ++hashes; return std::size_t(17); };
        const DrawResourceKeyProbe a(first, on, counter), b(second, on, counter), c(missing, on, counter);
        if (a.Find(collisions)->second != 1 || b.Find(collisions)->second != 2 || c.Find(collisions) != collisions.end()) return false;
        const ResourceKey empty, compute{1, 2, 3};
        const DrawResourceKeyProbe e(empty, on, counter), k(compute, on, counter);
        if (e.Digest() || k.Digest() || a.Digest().has_value() != on || hashes != (on ? 3u : 0u)) return false;
    }
    for (std::size_t n = 1; n <= 130; ++n) {
        Index index;
        const auto key = makeKey(n, 555);
        index.emplace(key, 9);
        const DrawResourceKeyProbe probe(key, true);
        if (probe.Digest() != ResourceKeyHash{}(key) || probe.Find(index) != index.find(key)) return false;
        const auto other = makeKey(n, 777);
        if (DrawResourceKeyProbe(other, true).Find(index) != index.find(other)) return false;
    }
    return true;
}

double measure(Index& index, const std::vector<ResourceKey>& probes, bool on, bool account, std::uint64_t& total) {
    std::mutex mutex;
    std::unordered_set<std::size_t> observed;
    observed.reserve(probes.size());
    const auto start = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < 32000; ++i) {
        const auto& key = probes[i % probes.size()];
        const DrawResourceKeyProbe probe(key, on);
        const std::lock_guard lock(mutex);
        const auto hit = probe.Find(index);
        if (hit != index.end()) total += hit->second;
        if (account) observed.insert(probe.Digest() ? *probe.Digest() : ResourceKeyHash{}(key));
    }
    total += observed.size();
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / 32000.0;
}

void bench() {
    std::uint64_t total = 0;
    for (std::size_t n : {16u, 128u, 1024u}) {
        Index index;
        std::vector<ResourceKey> hit, miss;
        for (unsigned i = 0; i < 96; ++i) {
            hit.push_back(makeKey(n, i + 1)); miss.push_back(makeKey(n, i + 400));
            index.emplace(hit.back(), i + 1);
        }
        for (bool present : {false, true}) for (bool account : {false, true}) {
            std::array<double, 9> a{}, b{};
            for (unsigned k = 0; k < a.size(); ++k) for (unsigned j = 0; j < 2; ++j) {
                const bool on = ((j + k) & 1u) != 0;
                (on ? b : a)[k] = measure(index, present ? hit : miss, on, account, total);
            }
            std::sort(a.begin(), a.end()); std::sort(b.begin(), b.end());
            std::printf("%zu words hit=%d accounting=%d: %.1f -> %.1f ns/lookup\n", n, int(present), int(account), a[4], b[4]);
        }
    }
    std::printf("checksum %llu\n", static_cast<unsigned long long>(total));
}
}

int main(int argc, char** argv) {
    if (!check()) return 1;
    if (argc == 2 && std::strcmp(argv[1], "--bench") == 0) bench();
    return 0;
}
