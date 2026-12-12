#include "prx/libSceIcu/ConstrainedFieldPositionInternal.hpp"
#include "prx/libSceIcu/FormattedValueBackend.hpp"
#include "prx/libSceIcu/FormattedValueInternal.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <cstdint>
#include <mutex>
#include <unordered_set>

namespace {

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

std::mutex g_formattedValuesMutex;
std::unordered_set<const void*> g_openFormattedValues;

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

void RegisterFormattedValue(const void* value) {
    if (!value) return;
    std::lock_guard lock(g_formattedValuesMutex);
    g_openFormattedValues.insert(value);
}

void UnregisterFormattedValue(const void* value) {
    if (!value) return;
    std::lock_guard lock(g_formattedValuesMutex);
    g_openFormattedValues.erase(value);
}

bool IsRegisteredFormattedValue(const void* value) {
    if (!value) return false;
    std::lock_guard lock(g_formattedValuesMutex);
    return g_openFormattedValues.contains(value);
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
    if (!Icu::IsRegisteredFormattedValue(ufmtval)) GuestFault_nid_no_patch(__func__);
    if (pLength) {
        ErrnoGuard guard;
        if (!GuestWritable_nid_no_patch(pLength, sizeof(*pLength))) GuestFault_nid_no_patch(__func__);
    }
    std::int32_t length = 0;
    auto local = incoming;
    const char16_t* text = Icu::FormattedValueBackend::GetString(ufmtval, pLength ? &length : nullptr, &local);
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
    if (!Icu::IsRegisteredFormattedValue(ufmtval)) GuestFault_nid_no_patch(__func__);
    Icu::ConstrainedFieldPositionState state;
    if (!Icu::ReadConstrainedFieldPosition(ucfpos, state)) GuestFault_nid_no_patch(__func__);
    auto local = incoming;
    const bool hasMore = Icu::FormattedValueBackend::NextPosition(ufmtval, state, &local);
    if (local <= 0) {
        if (!Icu::WriteConstrainedFieldPosition(ucfpos, state)) GuestFault_nid_no_patch(__func__);
    }
    WriteStatus(ec, incoming, local, __func__);
    return local > 0 ? 0 : (hasMore ? 1 : 0);
}

}
