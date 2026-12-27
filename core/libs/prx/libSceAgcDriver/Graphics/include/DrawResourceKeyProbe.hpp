#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWRESOURCEKEYPROBE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWRESOURCEKEYPROBE_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace AgcDriver::Graphics {

using ResourceKey = std::vector<std::uint32_t>;

struct HashedResourceKey {
    const ResourceKey& key;
    std::size_t digest;
    friend bool operator==(const HashedResourceKey& probe, const ResourceKey& resident) {
        return probe.key == resident;
    }
};

struct ResourceKeyHash {
    using is_transparent = void;
    std::size_t operator()(const HashedResourceKey& probe) const noexcept { return probe.digest; }
    std::size_t operator()(const ResourceKey& key) const noexcept {
        constexpr std::uint64_t Prime = 0x9e3779b97f4a7c15ull;
        std::uint64_t lanes[4] = {0x243f6a8885a308d3ull, 0x13198a2e03707344ull, 0xa4093822299f31d0ull, 0x082efa98ec4e6c89ull};
        const auto* words = key.data();
        const auto count = key.size();
        std::size_t at = 0;
        for (; at + 8u <= count; at += 8u) {
            for (std::size_t lane = 0; lane < 4u; ++lane) {
                const auto value = static_cast<std::uint64_t>(words[at + lane * 2u]) | static_cast<std::uint64_t>(words[at + lane * 2u + 1u]) << 32u;
                lanes[lane] = (lanes[lane] ^ value) * Prime;
                lanes[lane] ^= lanes[lane] >> 29u;
            }
        }
        std::uint64_t hash = lanes[0] ^ (lanes[1] << 17u | lanes[1] >> 47u) ^ (lanes[2] << 31u | lanes[2] >> 33u) ^ (lanes[3] << 47u | lanes[3] >> 17u) ^ count;
        for (; at < count; ++at) hash = (hash ^ words[at]) * Prime;
        hash ^= hash >> 33u;
        hash *= 0xff51afd7ed558ccdull;
        hash ^= hash >> 33u;
        hash *= 0xc4ceb9fe1a85ec53ull;
        hash ^= hash >> 33u;
        return static_cast<std::size_t>(hash);
    }
};

class DrawResourceKeyProbe {
public:
    template<class Hash = ResourceKeyHash>
    DrawResourceKeyProbe(const ResourceKey& key, bool enabled, Hash hash = {}) : key(key) {
        if (enabled && !key.empty() && key.front() == 0xffffffffu) digest = hash(key);
    }

    template<class Map>
    auto Find(Map& map) const {
        return digest ? map.find(HashedResourceKey{key, *digest}) : map.find(key);
    }

    const std::optional<std::size_t>& Digest() const { return digest; }
private:
    const ResourceKey& key;
    std::optional<std::size_t> digest;
};

}

#endif
