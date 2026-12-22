#include "prx/libSceAgcDriver/Execution/include/Driver/Driver.hpp"
#include "HostMemory.hpp"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace AgcDriver::DriverDetail {

struct DriverTestAccess {
    static std::size_t DispatchCacheEntries() { return Driver::dispatchCacheEntries(); }
};

}

namespace {

constexpr std::uint64_t GiB = std::uint64_t{1} << 30u;
constexpr const char* BytesName = "APS5_DISPATCH_CACHE_BYTES";
constexpr const char* EntriesName = "APS5_DISPATCH_CACHE_ENTRIES";
constexpr const char* StampName = "APS5_DISPATCH_STAMP_VALIDATE";

void Unset(const char* name) {
#ifdef _WIN32
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
}

std::uint64_t Number(const char* text, std::uint64_t fallback) {
    return text != nullptr && *text != '\0' ? std::strtoull(text, nullptr, 10) : fallback;
}

bool ScalesWithInstalledMemory() {
    using AgcDriver::DriverDetail::Driver;
    struct Case {
        std::uint64_t physical;
        std::uint64_t bytes;
    };
    constexpr Case cases[] = {
        {0, GiB}, {4 * GiB, GiB / 4}, {16 * GiB - GiB / 8, GiB / 4}, {16 * GiB, GiB / 4}, {32 * GiB, GiB / 2}, {64 * GiB, GiB}, {256 * GiB, GiB},
    };
    for (const auto& [physical, expected] : cases) {
        const auto bytes = Driver::DefaultDispatchCacheBytes(physical);
        if (bytes == expected) continue;
        std::fprintf(stderr, "with %llu bytes of memory the dispatch cache is %llu bytes, not %llu\n",
                     static_cast<unsigned long long>(physical), static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(expected));
        return false;
    }
    return true;
}

}

int main(int argc, char** argv) {
    const bool expect = argc == 4 && std::strcmp(argv[1], "expect") == 0;
    if (!expect && argc != 1) {
        std::fprintf(stderr, "usage: %s [expect bytes entries]\n", argv[0]);
        return 1;
    }
    if (!expect) {
        Unset(BytesName);
        Unset(EntriesName);
        Unset(StampName);
    }
    if (!ScalesWithInstalledMemory()) return 1;
    const auto expectedBytes = expect ? Number(argv[2], 0) : AgcDriver::DriverDetail::Driver::DefaultDispatchCacheBytes(ShaderRecompiler::HostPhysicalMemoryBytes());
    const auto bytes = AgcDriver::DriverDetail::Driver::DispatchCacheBytes();
    if (bytes != expectedBytes) {
        std::fprintf(stderr, "the dispatch cache is %llu bytes, not %llu\n",
                     static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(expectedBytes));
        return 1;
    }
    const auto expectedEntries = static_cast<std::size_t>(expect ? Number(argv[3], 0) : expectedBytes / 4096u);
    const auto entries = AgcDriver::DriverDetail::DriverTestAccess::DispatchCacheEntries();
    if (entries != expectedEntries) {
        std::fprintf(stderr, "the dispatch cache holds %zu entries, not %zu\n", entries, expectedEntries);
        return 1;
    }
    std::printf("dispatch cache defaults: %llu bytes, %zu entries\n",
                static_cast<unsigned long long>(bytes), entries);
    return 0;
}
