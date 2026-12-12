#include "prx/libSceIcu/ConstrainedFieldPositionInternal.hpp"
#include "prx/libSceIcu/FormattedValueBackend.hpp"
#include "prx/libSceIcu/FormattedValueInternal.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace {

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

struct FormattedValueEntry {
    std::weak_ptr<void> owner;
    std::mutex* mutex = nullptr;
};

std::mutex g_formattedValuesMutex;
std::unordered_map<const void*, FormattedValueEntry> g_openFormattedValues;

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

}

namespace Icu {

void RegisterFormattedValue(const void* value, std::weak_ptr<void> owner, std::mutex* mutex) {
    if (!value || !mutex) return;
    std::lock_guard lock(g_formattedValuesMutex);
    g_openFormattedValues[value] = FormattedValueEntry{std::move(owner), mutex};
}

void UnregisterFormattedValue(const void* value) {
    if (!value) return;
    std::lock_guard lock(g_formattedValuesMutex);
    g_openFormattedValues.erase(value);
}

bool AcquireFormattedValue(const void* value, FormattedValueHandle& out) {
    if (!value) return false;
    std::shared_ptr<void> owner;
    std::mutex* mutex = nullptr;
    {
        std::lock_guard lock(g_formattedValuesMutex);
        const auto it = g_openFormattedValues.find(value);
        if (it == g_openFormattedValues.end()) return false;
        owner = it->second.owner.lock();
        mutex = it->second.mutex;
        if (!owner || !mutex) {
            g_openFormattedValues.erase(it);
            return false;
        }
    }
    out.owner = std::move(owner);
    out.lock = std::unique_lock<std::mutex>(*mutex);
    out.value = value;
    return true;
}

}

extern "C" {

const char16_t* APS5_VABI ufmtval_getString_nid_postfix(const UFormattedValue* ufmtval, std::int32_t* pLength, std::int32_t* ec) {
    const auto incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return nullptr;
    if (!ufmtval) {
        WriteStatus(ec, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    Icu::FormattedValueHandle valueHandle;
    if (!Icu::AcquireFormattedValue(ufmtval, valueHandle)) GuestFault_nid_no_patch(__func__);
    if (pLength) {
        ErrnoGuard guard;
        if (!GuestWritable_nid_no_patch(pLength, sizeof(*pLength))) GuestFault_nid_no_patch(__func__);
    }
    std::int32_t length = 0;
    auto local = incoming;
    const char16_t* text = Icu::FormattedValueBackend::GetString(valueHandle.value, pLength ? &length : nullptr, &local);
    if (pLength && local <= 0) {
        ErrnoGuard guard;
        if (!GuestCopyOut_nid_no_patch(pLength, &length, sizeof(length))) GuestFault_nid_no_patch(__func__);
    }
    WriteStatus(ec, incoming, local, __func__);
    return local > 0 ? nullptr : text;
}

std::int8_t APS5_VABI ufmtval_nextPosition_nid_postfix(const UFormattedValue* ufmtval, UConstrainedFieldPosition* ucfpos, std::int32_t* ec) {
    const auto incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return 0;
    if (!ufmtval || !ucfpos) {
        WriteStatus(ec, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    Icu::FormattedValueHandle valueHandle;
    if (!Icu::AcquireFormattedValue(ufmtval, valueHandle)) GuestFault_nid_no_patch(__func__);
    Icu::ConstrainedFieldPositionHandle posHandle;
    Icu::ConstrainedFieldPositionState state;
    if (!Icu::AcquireConstrainedFieldPosition(ucfpos, posHandle, state)) GuestFault_nid_no_patch(__func__);
    auto local = incoming;
    const bool hasMore = Icu::FormattedValueBackend::NextPosition(valueHandle.value, state, &local);
    if (local <= 0) {
        Icu::CommitConstrainedFieldPosition(posHandle, state);
    }
    WriteStatus(ec, incoming, local, __func__);
    return local > 0 ? 0 : (hasMore ? 1 : 0);
}

}
