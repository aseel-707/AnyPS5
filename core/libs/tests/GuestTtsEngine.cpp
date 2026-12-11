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

    using InitWithArgFn = int (APS5_VABI*)(const void*);
    const auto initWithArg = reinterpret_cast<InitWithArgFn>(reinterpret_cast<std::uintptr_t>(&sceTtsEngineInitialize));
    const std::uint64_t dummyParam[4]{1u, 2u, 3u, 4u};
    const auto invalidGuestPointer = reinterpret_cast<const void*>(std::uintptr_t{0x1000u});
    Require(initWithArg(nullptr) == unsupported);
    Require(initWithArg(invalidGuestPointer) == unsupported);
    Require(initWithArg(dummyParam) == unsupported);
    RequireUninitializedEngine(notInitialized);
    Require(sceTtsEngineTerminate() == 0);

    Require(NotImplementedCalls_nid_no_patch() == notImplementedBefore);
    return 0;
}
