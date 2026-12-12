#include "prx/libSceIcu/DateTimePatternGeneratorBackend.hpp"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr std::size_t MaxGuestStringBytes = 0x10000;
constexpr std::size_t MaxGuestU16Units = 0x10000;
constexpr std::int32_t StackBufferCapacity = 256;
constexpr std::int32_t BufferOverflowError = 15;
constexpr std::int32_t StringNotTerminatedWarning = -124;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

struct RawGeneratorDeleter {
    void operator()(void* ptr) const {
        if (ptr) Icu::DateTimePatternGeneratorBackend::Close(ptr);
    }
};

struct GeneratorSlot {
    void* handle;
    std::mutex mutex;
    explicit GeneratorSlot(void* gen) : handle(gen) {}
    ~GeneratorSlot() {
        if (handle) Icu::DateTimePatternGeneratorBackend::Close(handle);
    }
};

std::mutex g_generatorsMutex;
std::unordered_map<const void*, std::shared_ptr<GeneratorSlot>> g_openGenerators;

std::shared_ptr<GeneratorSlot> AcquireGenerator(const void* generator) {
    if (!generator) return nullptr;
    std::lock_guard lock(g_generatorsMutex);
    const auto it = g_openGenerators.find(generator);
    return it == g_openGenerators.end() ? nullptr : it->second;
}

std::shared_ptr<GeneratorSlot> UnregisterGenerator(const void* generator) {
    if (!generator) return nullptr;
    std::lock_guard lock(g_generatorsMutex);
    const auto it = g_openGenerators.find(generator);
    if (it == g_openGenerators.end()) return nullptr;
    auto slot = std::move(it->second);
    g_openGenerators.erase(it);
    return slot;
}

std::int32_t ReadStatus(const std::int32_t* status, const char* caller) {
    Icu::RequireStatus(status);
    ErrnoGuard guard;
    std::int32_t value = 0;
    if (!GuestCopyIn_nid_no_patch(&value, status, sizeof(value))) GuestFault_nid_no_patch(caller);
    return value;
}

void WriteStatus(std::int32_t* status, std::int32_t incoming, std::int32_t outgoing, const char* caller) {
    if (outgoing == incoming) return;
    ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(status, &outgoing, sizeof(outgoing))) GuestFault_nid_no_patch(caller);
}

std::string ReadGuestCString(const char* source, const char* caller) {
    std::string text;
    ErrnoGuard guard;
    if (CopyGuestString_nid_no_patch(source, MaxGuestStringBytes, text) != 0) GuestFault_nid_no_patch(caller);
    return text;
}

std::u16string ReadGuestU16String(const char16_t* source, std::int32_t length, const char* caller) {
    std::u16string text;
    if (length >= 0) {
        const auto count = static_cast<std::size_t>(length);
        if (count > MaxGuestU16Units) GuestFault_nid_no_patch(caller);
        if (count == 0) return text;
        text.resize(count);
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(text.data(), source, count * sizeof(char16_t))) GuestFault_nid_no_patch(caller);
        return text;
    }
    for (;;) {
        if (text.size() >= MaxGuestU16Units) GuestFault_nid_no_patch(caller);
        char16_t unit = 0;
        {
            ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(&unit, source + text.size(), sizeof(unit))) GuestFault_nid_no_patch(caller);
        }
        if (unit == 0) return text;
        text.push_back(unit);
    }
}

void CopyOutputToGuest(char16_t* destination, std::int32_t capacity, const char16_t* hostBuffer,
                       std::int32_t length, std::int32_t outgoingStatus, const char* caller) {
    if (!destination || capacity <= 0) return;
    if (outgoingStatus > 0) return;
    std::int32_t toCopy = 0;
    if (outgoingStatus == StringNotTerminatedWarning || length >= capacity) {
        toCopy = capacity;
    } else if (length >= 0) {
        toCopy = length + 1;
    }
    if (toCopy > 0) {
        ErrnoGuard guard;
        if (!GuestCopyOut_nid_no_patch(destination, hostBuffer, static_cast<std::size_t>(toCopy) * sizeof(char16_t))) {
            GuestFault_nid_no_patch(caller);
        }
    }
}

template <typename Fn>
std::int32_t RunFormattedQuery(char16_t* destination, std::int32_t capacity, std::int32_t* status,
                               std::int32_t incoming, const char* caller, Fn&& fn) {
    if (!destination) {
        auto local = incoming;
        const std::int32_t length = fn(nullptr, 0, &local);
        WriteStatus(status, incoming, local, caller);
        return length;
    }
    if (capacity == 0) {
        char16_t placeholder = 0;
        auto local = incoming;
        const std::int32_t length = fn(&placeholder, 0, &local);
        WriteStatus(status, incoming, local, caller);
        return length;
    }
    char16_t stackBuffer[StackBufferCapacity]{};
    const std::int32_t initialCap = capacity < StackBufferCapacity ? capacity : StackBufferCapacity;
    auto local = incoming;
    std::int32_t length = fn(stackBuffer, initialCap, &local);
    if (initialCap < capacity &&
        ((local == BufferOverflowError && length > initialCap && length <= capacity) ||
         (local == StringNotTerminatedWarning && length == initialCap))) {
        const std::int32_t neededCap = length < capacity ? (length + 1) : capacity;
        if (static_cast<std::size_t>(neededCap) > MaxGuestU16Units) GuestFault_nid_no_patch(caller);
        std::vector<char16_t> heapBuffer(static_cast<std::size_t>(neededCap), 0);
        local = incoming;
        length = fn(heapBuffer.data(), neededCap, &local);
        CopyOutputToGuest(destination, capacity, heapBuffer.data(), length, local, caller);
        WriteStatus(status, incoming, local, caller);
        return length;
    }
    CopyOutputToGuest(destination, capacity, stackBuffer, length, local, caller);
    WriteStatus(status, incoming, local, caller);
    return length;
}

}

extern "C" {

void APS5_VABI udatpg_close_nid_postfix(UDateTimePatternGenerator* dtpg) {
    if (!dtpg) return;
    auto slot = UnregisterGenerator(dtpg);
    if (!slot) GuestFault_nid_no_patch(__func__);
}

std::int32_t APS5_VABI udatpg_getBestPattern_nid_postfix(UDateTimePatternGenerator* dtpg, const char16_t* skeleton,
                                                         std::int32_t length, char16_t* bestPattern,
                                                         std::int32_t capacity, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    if (!dtpg || (!skeleton ? length != 0 : length < -1) || (!bestPattern ? capacity != 0 : capacity < 0)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    auto slot = AcquireGenerator(dtpg);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::u16string hostSkeleton;
    const char16_t* skeletonPtr = nullptr;
    std::int32_t hostLength = 0;
    if (skeleton) {
        hostSkeleton = ReadGuestU16String(skeleton, length, __func__);
        skeletonPtr = hostSkeleton.c_str();
        hostLength = static_cast<std::int32_t>(hostSkeleton.size());
    }
    std::lock_guard lock(slot->mutex);
    return RunFormattedQuery(bestPattern, capacity, status, incoming, __func__,
                             [&](char16_t* buf, std::int32_t cap, std::int32_t* local) {
                                 return Icu::DateTimePatternGeneratorBackend::GetBestPattern(
                                     slot->handle, skeletonPtr, hostLength, buf, cap, local);
                             });
}

std::int32_t APS5_VABI udatpg_getBestPatternWithOptions_nid_postfix(
    UDateTimePatternGenerator* dtpg,
    const char16_t* skeleton,
    std::int32_t length,
    UDateTimePatternMatchOptions options,
    char16_t* bestPattern,
    std::int32_t capacity,
    std::int32_t* pErrorCode) {
    const auto incoming = ReadStatus(pErrorCode, __func__);
    if (incoming > 0) return 0;
    if (!dtpg || (!skeleton ? length != 0 : length < -1) || (!bestPattern ? capacity != 0 : capacity < 0)) {
        WriteStatus(pErrorCode, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    auto slot = AcquireGenerator(dtpg);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::u16string hostSkeleton;
    const char16_t* skeletonPtr = nullptr;
    std::int32_t hostLength = 0;
    if (skeleton) {
        hostSkeleton = ReadGuestU16String(skeleton, length, __func__);
        skeletonPtr = hostSkeleton.c_str();
        hostLength = static_cast<std::int32_t>(hostSkeleton.size());
    }
    std::lock_guard lock(slot->mutex);
    return RunFormattedQuery(bestPattern, capacity, pErrorCode, incoming, __func__,
                             [&](char16_t* buf, std::int32_t cap, std::int32_t* local) {
                                 return Icu::DateTimePatternGeneratorBackend::GetBestPatternWithOptions(
                                     slot->handle, skeletonPtr, hostLength, static_cast<std::int32_t>(options), buf, cap, local);
                             });
}

std::int32_t APS5_VABI udatpg_getFieldDisplayName_nid_postfix(const UDateTimePatternGenerator* dtpg,
                                                              std::int32_t field,
                                                              std::int32_t width,
                                                              char16_t* fieldName,
                                                              std::int32_t capacity,
                                                              std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return -1;
    if (!dtpg || (fieldName == nullptr ? capacity != 0 : capacity < 0)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return -1;
    }
    auto slot = AcquireGenerator(dtpg);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard lock(slot->mutex);
    return RunFormattedQuery(fieldName, capacity, status, incoming, __func__,
                             [&](char16_t* buf, std::int32_t cap, std::int32_t* local) {
                                 return Icu::DateTimePatternGeneratorBackend::GetFieldDisplayName(
                                     slot->handle, field, width, buf, cap, local);
                             });
}

std::int32_t APS5_VABI udatpg_getSkeleton_nid_postfix(UDateTimePatternGenerator* dtpg, const char16_t* pattern,
                                                     std::int32_t length, char16_t* skeleton,
                                                     std::int32_t capacity, std::int32_t* errorCode) {
    const auto incoming = ReadStatus(errorCode, __func__);
    if (incoming > 0) return 0;
    if ((!pattern ? length != 0 : length < -1) || (!skeleton ? capacity != 0 : capacity < 0)) {
        WriteStatus(errorCode, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    std::shared_ptr<GeneratorSlot> slot;
    if (dtpg) {
        slot = AcquireGenerator(dtpg);
        if (!slot) GuestFault_nid_no_patch(__func__);
    }
    std::u16string hostPattern;
    const char16_t* patternPtr = nullptr;
    std::int32_t hostLength = 0;
    if (pattern) {
        hostPattern = ReadGuestU16String(pattern, length, __func__);
        patternPtr = hostPattern.c_str();
        hostLength = static_cast<std::int32_t>(hostPattern.size());
    }
    if (slot) {
        std::lock_guard lock(slot->mutex);
        return RunFormattedQuery(skeleton, capacity, errorCode, incoming, __func__,
                                 [&](char16_t* buf, std::int32_t cap, std::int32_t* local) {
                                     return Icu::DateTimePatternGeneratorBackend::GetSkeleton(
                                         slot->handle, patternPtr, hostLength, buf, cap, local);
                                 });
    }
    return RunFormattedQuery(skeleton, capacity, errorCode, incoming, __func__,
                             [&](char16_t* buf, std::int32_t cap, std::int32_t* local) {
                                 return Icu::DateTimePatternGeneratorBackend::GetSkeleton(
                                     nullptr, patternPtr, hostLength, buf, cap, local);
                             });
}

UDateTimePatternGenerator* APS5_VABI udatpg_open_nid_postfix(const char* locale, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::string hostLocale;
    const char* localePtr = locale ? (hostLocale = ReadGuestCString(locale, __func__), hostLocale.c_str())
                                   : Icu::DefaultLocaleName();
    auto local = incoming;
    std::unique_ptr<void, RawGeneratorDeleter> guard(
        Icu::DateTimePatternGeneratorBackend::Open(localePtr, &local));
    void* raw = guard.get();
    std::shared_ptr<GeneratorSlot> slot;
    if (raw) {
        slot = std::make_shared<GeneratorSlot>(raw);
        guard.release();
        std::lock_guard lock(g_generatorsMutex);
        g_openGenerators.emplace(raw, slot);
    }
    try {
        WriteStatus(status, incoming, local, __func__);
    } catch (...) {
        if (raw) UnregisterGenerator(raw);
        throw;
    }
    if (local > 0) {
        if (raw) UnregisterGenerator(raw);
        return nullptr;
    }
    return static_cast<UDateTimePatternGenerator*>(raw);
}

}
