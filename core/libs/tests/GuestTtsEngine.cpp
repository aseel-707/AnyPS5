#include "prx/libSceTtsEngine/libSceTtsEngine.hpp"
#include "prx/libc/include/General.hpp"

#include <cstdint>
#include <cstdlib>

namespace {

void Require(bool value) {
    if (!value) std::abort();
}

void RequireUninitializedEngine(int notInitialized) {
    Require(sceTtsEngineUnknown00() == notInitialized);
    Require(sceTtsEngineUnknown01() == notInitialized);
    Require(sceTtsEngineSetText() == notInitialized);
    Require(sceTtsEngineGetAudio() == notInitialized);
    Require(sceTtsEngineClear() == notInitialized);
    Require(sceTtsEngineSetPitch() == notInitialized);
    Require(sceTtsEngineSetSpeed() == notInitialized);
    Require(sceTtsEngineSetVolume() == notInitialized);
    Require(sceTtsEngineSetDepth() == notInitialized);
}

} // namespace

int main() {
    constexpr int unsupported = static_cast<int>(0x8002002Du);
    constexpr int notInitialized = static_cast<int>(0x81A10004u);
    const std::uint64_t notImplementedBefore = NotImplementedCalls_nid_no_patch();

    for (int call = 0; call < 2; ++call) {
        RequireUninitializedEngine(notInitialized);
        Require(sceTtsEngineTerminate() == 0);
    }

    Require(sceTtsEngineInitialize() == unsupported);
    Require(sceTtsEngineInitialize() == unsupported);
    RequireUninitializedEngine(notInitialized);
    Require(sceTtsEngineTerminate() == 0);
    Require(sceTtsEngineTerminate() == 0);
    Require(sceTtsEngineInitialize() == unsupported);
    Require(sceTtsEngineTerminate() == 0);
    RequireUninitializedEngine(notInitialized);

    Require(NotImplementedCalls_nid_no_patch() == notImplementedBefore);
    return 0;
}
