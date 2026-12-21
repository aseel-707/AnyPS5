#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libSceIcu/UnicodeSetObject.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/uchar.h"
#include "unicode/uniset.h"
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

constexpr std::int32_t SetMagic = 0x55534554;
constexpr std::int32_t MaximumCodePoint = 0x10ffff;
constexpr std::int32_t IllegalArgumentError = 1;
constexpr std::int32_t IndexOutOfBoundsError = 8;

struct GuestSet {
    std::int32_t magic = SetMagic;
    icu::UnicodeSet owned;
    const USet* borrowed{};
    std::mutex mutex;
};

std::mutex g_ownedSetsMutex;
std::unordered_map<const GuestSet*, std::shared_ptr<GuestSet>> g_ownedSets;

bool RegisterOwnedSet(const std::shared_ptr<GuestSet>& set) {
    try {
        std::lock_guard lock(g_ownedSetsMutex);
        g_ownedSets.emplace(set.get(), set);
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

const GuestSet& Check(const USet* set) {
    if (!set) APS5_INVALID_ARG_EX;
    std::int32_t magic = 0;
    std::memcpy(&magic, set, sizeof(magic));
    if (magic != SetMagic) APS5_INVALID_ARG_EX;
    return *reinterpret_cast<const GuestSet*>(set);
}

GuestSet& Check(USet* set) {
    return const_cast<GuestSet&>(Check(static_cast<const USet*>(set)));
}

void WriteError(std::int32_t* error, std::int32_t value, const char* caller) {
    if (!GuestCopyOut_nid_no_patch(error, &value, sizeof(value))) GuestFault_nid_no_patch(caller);
}

}

struct Icu::MutableSetPairLease::Impl {
    std::shared_ptr<GuestSet> first;
    std::shared_ptr<GuestSet> second;
    std::unique_lock<std::mutex> lockA;
    std::unique_lock<std::mutex> lockB;
};

Icu::MutableSetPairLease::MutableSetPairLease() = default;
Icu::MutableSetPairLease::~MutableSetPairLease() = default;
Icu::MutableSetPairLease::MutableSetPairLease(MutableSetPairLease&&) noexcept = default;
Icu::MutableSetPairLease& Icu::MutableSetPairLease::operator=(MutableSetPairLease&&) noexcept = default;

USet* Icu::MutableSetPairLease::First() const noexcept {
    return m_impl && m_impl->first ? m_impl->first->owned.toUSet() : nullptr;
}

USet* Icu::MutableSetPairLease::Second() const noexcept {
    return m_impl && m_impl->second ? m_impl->second->owned.toUSet() : nullptr;
}

const USet* Icu::NativeSet(const USet* set) {
    if (const auto* object = Icu::UnicodeSetObject(set)) return object;
    const auto& guest = Check(set);
    return guest.borrowed ? guest.borrowed : guest.owned.toUSet();
}

Icu::MutableSetPairLease Icu::AcquireMutableNativeSets(USet* first, USet* second, const char* caller) {
    MutableSetPairLease lease;
    if (!first && !second) return lease;
    auto impl = std::make_unique<MutableSetPairLease::Impl>();
    {
        std::lock_guard lock(g_ownedSetsMutex);
        if (first) {
            const auto it = g_ownedSets.find(reinterpret_cast<const GuestSet*>(first));
            if (it == g_ownedSets.end()) GuestFault_nid_no_patch(caller);
            impl->first = it->second;
        }
        if (second) {
            if (second == first) {
                impl->second = impl->first;
            } else {
                const auto it = g_ownedSets.find(reinterpret_cast<const GuestSet*>(second));
                if (it == g_ownedSets.end()) GuestFault_nid_no_patch(caller);
                impl->second = it->second;
            }
        }
    }
    if (impl->first && impl->second && impl->first.get() != impl->second.get()) {
        GuestSet* low = impl->first.get() < impl->second.get() ? impl->first.get() : impl->second.get();
        GuestSet* high = impl->first.get() < impl->second.get() ? impl->second.get() : impl->first.get();
        impl->lockA = std::unique_lock<std::mutex>(low->mutex);
        impl->lockB = std::unique_lock<std::mutex>(high->mutex);
    } else if (impl->first) {
        impl->lockA = std::unique_lock<std::mutex>(impl->first->mutex);
    } else if (impl->second) {
        impl->lockA = std::unique_lock<std::mutex>(impl->second->mutex);
    }
    if ((impl->first && impl->first->magic != SetMagic) ||
        (impl->second && impl->second->magic != SetMagic)) {
        GuestFault_nid_no_patch(caller);
    }
    lease.m_impl = std::move(impl);
    return lease;
}

USet* Icu::WrapOwnedSet(USet* nativeSet) {
    if (!nativeSet) return nullptr;
    std::shared_ptr<GuestSet> wrapped;
    try {
        wrapped = std::make_shared<GuestSet>();
    } catch (const std::bad_alloc&) {
        uset_close(nativeSet);
        return nullptr;
    }
    wrapped->owned = *icu::UnicodeSet::fromUSet(nativeSet);
    uset_close(nativeSet);
    if (wrapped->owned.isBogus() || !RegisterOwnedSet(wrapped)) {
        return nullptr;
    }
    return reinterpret_cast<USet*>(wrapped.get());
}

bool Icu::ReleaseNativeSet(USet* set) {
    auto& target = Check(set);
    if (target.borrowed) return false;
    std::shared_ptr<GuestSet> owned;
    {
        std::lock_guard lock(g_ownedSetsMutex);
        const auto it = g_ownedSets.find(&target);
        if (it == g_ownedSets.end()) return false;
        owned = std::move(it->second);
        g_ownedSets.erase(it);
    }
    {
        std::lock_guard lock(owned->mutex);
        owned->magic = 0;
    }
    return true;
}

extern "C" {

const USet* APS5_VABI u_getBinaryPropertySet_nid_postfix(std::int32_t property, std::int32_t* error) {
    if (!error) APS5_INVALID_ARG_EX;
    std::int32_t incoming = 0;
    const bool readable = GuestCopyIn_nid_no_patch(&incoming, error, sizeof(incoming));
    if (!readable) GuestFault_nid_no_patch(__func__);
    if (incoming > 0) return nullptr;
    if (property < UCHAR_BINARY_START || property >= UCHAR_BINARY_LIMIT) {
        WriteError(error, U_ILLEGAL_ARGUMENT_ERROR, __func__);
        return nullptr;
    }
    static std::array<GuestSet, UCHAR_BINARY_LIMIT> sets;
    static std::mutex mutex;
    const std::lock_guard lock(mutex);
    auto& set = sets[property];
    if (!set.borrowed) {
        auto status = U_ZERO_ERROR;
        const auto* source = u_getBinaryPropertySet(static_cast<UProperty>(property), &status);
        if (U_FAILURE(status)) {
            WriteError(error, status, __func__);
            return nullptr;
        }
        set.borrowed = source;
    }
    return reinterpret_cast<const USet*>(&set);
}

USet* APS5_VABI uset_openEmpty_nid_postfix() {
    std::shared_ptr<GuestSet> created;
    try {
        created = std::make_shared<GuestSet>();
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
    if (!RegisterOwnedSet(created)) {
        return nullptr;
    }
    return reinterpret_cast<USet*>(created.get());
}

void APS5_VABI uset_close_nid_postfix(USet* set) {
    if (!set) return;
    if (Icu::UnicodeSetObject(set)) {
        _ZN6icu_6810UnicodeSetD0Ev_nid_postfix(set);
        return;
    }
    auto& target = Check(set);
    if (target.borrowed) GuestFault_nid_no_patch(__func__);
    std::shared_ptr<GuestSet> owned;
    {
        std::lock_guard lock(g_ownedSetsMutex);
        const auto it = g_ownedSets.find(&target);
        if (it == g_ownedSets.end()) APS5_INVALID_ARG_EX;
        owned = std::move(it->second);
        g_ownedSets.erase(it);
    }
    {
        std::lock_guard lock(owned->mutex);
        owned->magic = 0;
    }
}

void APS5_VABI uset_add_nid_postfix(USet* set, std::int32_t codePoint) {
    if (Icu::UnicodeSetObject(set)) {
        _ZN6icu_6810UnicodeSet3addEi_nid_postfix(set, codePoint);
        return;
    }
    auto& target = Check(set);
    if (!target.borrowed) target.owned.add(codePoint);
}

void APS5_VABI uset_addRange_nid_postfix(USet* set, std::int32_t start, std::int32_t end) {
    if (Icu::UnicodeSetObject(set)) {
        _ZN6icu_6810UnicodeSet3addEii_nid_postfix(set, start, end);
        return;
    }
    auto& target = Check(set);
    if (!target.borrowed) target.owned.add(start, end);
}

void APS5_VABI uset_addAll_nid_postfix(USet* set, const USet* additionalSet) {
    if (Icu::UnicodeSetObject(set)) {
        _ZN6icu_6810UnicodeSet6addAllERKS0__nid_postfix(set, additionalSet);
        return;
    }
    auto& target = Check(set);
    if (!target.borrowed && set != additionalSet) target.owned.addAll(*icu::UnicodeSet::fromUSet(Icu::NativeSet(additionalSet)));
}

std::int8_t APS5_VABI uset_contains_nid_postfix(const USet* set, std::int32_t codePoint) {
    const auto* native = Icu::NativeSet(set);
    return codePoint >= 0 && codePoint <= MaximumCodePoint && uset_contains(native, codePoint);
}

std::int32_t APS5_VABI uset_getItemCount_nid_postfix(const USet* set) {
    return uset_getItemCount(Icu::NativeSet(set));
}

std::int32_t APS5_VABI uset_getItem_nid_postfix(const USet* set, std::int32_t itemIndex, std::int32_t* start, std::int32_t* end,
                                                char16_t* string, std::int32_t capacity, std::int32_t* error) {
    if (!error) APS5_INVALID_ARG_EX;
    std::int32_t incoming = 0;
    const bool readable = GuestCopyIn_nid_no_patch(&incoming, error, sizeof(incoming));
    if (!readable) GuestFault_nid_no_patch(__func__);
    if (incoming > 0) return 0;
    if (itemIndex < 0) {
        WriteError(error, IllegalArgumentError, __func__);
        return -1;
    }
    const auto* native = Icu::NativeSet(set);
    const auto ranges = uset_getRangeCount(native);
    if (itemIndex < ranges) {
        if (!start || !end) APS5_INVALID_ARG_EX;
        auto status = static_cast<UErrorCode>(incoming);
        std::int32_t first = 0, last = 0;
        uset_getItem(native, itemIndex, &first, &last, nullptr, 0, &status);
        if (!GuestCopyOut_nid_no_patch(start, &first, sizeof(first)) || !GuestCopyOut_nid_no_patch(end, &last, sizeof(last))) APS5_INVALID_ARG_EX;
        return 0;
    }
    std::int32_t length = 0;
    const auto* units = uset_getString(native, itemIndex - ranges, &length);
    if (!units) {
        WriteError(error, IndexOutOfBoundsError, __func__);
        return -1;
    }
    std::vector<char16_t> output(string ? static_cast<std::size_t>(length) + 1u : 0u);
    auto status = static_cast<UErrorCode>(incoming);
    icu::UnicodeString(false, units, length).extract(string ? output.data() : nullptr, capacity, status);
    if (string && U_SUCCESS(status)) {
        const auto count = static_cast<std::size_t>(length) + (capacity > length);
        if (!GuestCopyOut_nid_no_patch(string, output.data(), count * sizeof(char16_t))) APS5_INVALID_ARG_EX;
    }
    if (status != incoming) WriteError(error, status, __func__);
    return length;
}

std::int32_t APS5_VABI _ZNK6icu_6810UnicodeSet4spanEPKDsi17USetSpanCondition_nid_postfix(const USet* set, const char16_t* text,
                                                                                    std::int32_t length, std::int32_t condition) {
    const auto* native = icu::UnicodeSet::fromUSet(Icu::NativeSet(set));
    if (!text && length != 0) APS5_INVALID_ARG_EX;
    return text ? native->span(text, length, static_cast<USetSpanCondition>(condition)) : 0;
}

std::int32_t APS5_VABI _ZNK6icu_6810UnicodeSet8spanBackEPKDsi17USetSpanCondition_nid_postfix(const USet* set, const char16_t* text,
                                                                                        std::int32_t length, std::int32_t condition) {
    const auto* native = icu::UnicodeSet::fromUSet(Icu::NativeSet(set));
    if (!text && length != 0) APS5_INVALID_ARG_EX;
    return text ? native->spanBack(text, length, static_cast<USetSpanCondition>(condition)) : 0;
}

std::int32_t APS5_VABI _ZNK6icu_6810UnicodeSet8spanUTF8EPKci17USetSpanCondition_nid_postfix(const USet* set, const char* text,
                                                                                       std::int32_t length, std::int32_t condition) {
    const auto* native = icu::UnicodeSet::fromUSet(Icu::NativeSet(set));
    if (!text && length != 0) APS5_INVALID_ARG_EX;
    return text ? native->spanUTF8(text, length, static_cast<USetSpanCondition>(condition)) : 0;
}

std::int32_t APS5_VABI _ZNK6icu_6810UnicodeSet12spanBackUTF8EPKci17USetSpanCondition_nid_postfix(const USet* set, const char* text,
                                                                                            std::int32_t length,
                                                                                            std::int32_t condition) {
    const auto* native = icu::UnicodeSet::fromUSet(Icu::NativeSet(set));
    if (!text && length != 0) APS5_INVALID_ARG_EX;
    return text ? native->spanBackUTF8(text, length, static_cast<USetSpanCondition>(condition)) : 0;
}

USet* APS5_VABI _ZN6icu_6810UnicodeSet21applyIntPropertyValueE9UPropertyiR10UErrorCode_nid_postfix(USet* set, std::int32_t property,
                                                                                                  std::int32_t value,
                                                                                                  std::int32_t* error) {
    auto* target = Icu::UnicodeSetObject(set) ? nullptr : &Check(set);
    if (!error) APS5_INVALID_ARG_EX;
    std::int32_t incoming = 0;
    if (!GuestCopyIn_nid_no_patch(&incoming, error, sizeof(incoming))) APS5_INVALID_ARG_EX;
    if (incoming > 0 || (target && target->borrowed)) return set;
    auto status = incoming;
    if (target) {
        auto code = static_cast<UErrorCode>(incoming);
        target->owned.applyIntPropertyValue(static_cast<UProperty>(property), value, code);
        status = code;
    } else {
        Icu::ApplyIntPropertyValue(set, property, value, status);
    }
    if (status != incoming) WriteError(error, status, __func__);
    return set;
}

}
