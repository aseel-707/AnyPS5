#include "prx/libSceIcu/BreakIteratorBackend.hpp"
#include "prx/libSceIcu/BreakIteratorInternal.hpp"
#include "prx/libSceIcu/CollatorInternal.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libSceIcu/StringSearchBackend.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/HostThreadLocal.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

constexpr std::int32_t Done = -1;
constexpr std::int32_t AttributeCount = 3;
constexpr std::int32_t AttributeValueCount = 5;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

bool CopyIn(void* destination, const void* source, std::size_t bytes) {
    const ErrnoGuard guard;
    return GuestCopyIn_nid_no_patch(destination, source, bytes);
}

bool CopyOut(void* destination, const void* source, std::size_t bytes) {
    const ErrnoGuard guard;
    return GuestCopyOut_nid_no_patch(destination, source, bytes);
}

std::int32_t ReadStatus(const std::int32_t* status, const char* caller) {
    if (!status) GuestFault_nid_no_patch(caller);
    std::int32_t value = 0;
    if (!CopyIn(&value, status, sizeof(value))) GuestFault_nid_no_patch(caller);
    return value;
}

void WriteStatus(std::int32_t* status, std::int32_t incoming, std::int32_t outgoing, const char* caller) {
    if (outgoing == incoming) return;
    if (!CopyOut(status, &outgoing, sizeof(outgoing))) GuestFault_nid_no_patch(caller);
}

std::string ReadGuestCString(const char* source, const char* caller) {
    std::string text;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    for (;;) {
        if (text.size() > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        char chunk[0x1000];
        const auto address = base + text.size();
        const std::size_t count = sizeof(chunk) - (address % sizeof(chunk));
        if (!CopyIn(chunk, reinterpret_cast<const void*>(address), count)) GuestFault_nid_no_patch(caller);
        const auto* end = static_cast<const char*>(std::memchr(chunk, 0, count));
        text.append(chunk, end ? static_cast<std::size_t>(end - chunk) : count);
        if (end) return text;
    }
}

std::u16string ReadGuestU16String(const char16_t* source, std::int32_t length, const char* caller) {
    std::u16string text;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    if (length >= 0) {
        std::size_t remaining = static_cast<std::size_t>(length);
        std::size_t byteOffset = 0;
        char16_t chunk[2048];
        while (remaining > 0) {
            if (byteOffset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
            const std::size_t units = std::min<std::size_t>(remaining, sizeof(chunk) / sizeof(char16_t));
            const std::size_t bytes = units * sizeof(char16_t);
            if (!CopyIn(chunk, reinterpret_cast<const void*>(base + byteOffset), bytes)) GuestFault_nid_no_patch(caller);
            text.append(chunk, units);
            byteOffset += bytes;
            remaining -= units;
        }
        return text;
    }
    std::size_t byteOffset = 0;
    for (;;) {
        if (byteOffset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        const auto address = base + byteOffset;
        const std::size_t pageRemaining = 4096 - (address % 4096);
        if (pageRemaining < sizeof(char16_t)) {
            char16_t unit = 0;
            if (!CopyIn(&unit, reinterpret_cast<const void*>(address), sizeof(unit))) GuestFault_nid_no_patch(caller);
            if (unit == 0) return text;
            text.push_back(unit);
            byteOffset += sizeof(char16_t);
            continue;
        }
        const std::size_t units = std::min<std::size_t>(pageRemaining / sizeof(char16_t), 256);
        char16_t chunk[256];
        if (!CopyIn(chunk, reinterpret_cast<const void*>(address), units * sizeof(char16_t))) {
            GuestFault_nid_no_patch(caller);
        }
        for (std::size_t i = 0; i < units; ++i) {
            if (chunk[i] == 0) {
                text.append(chunk, i);
                return text;
            }
        }
        text.append(chunk, units);
        byteOffset += units * sizeof(char16_t);
    }
}

struct SearchDeleter {
    void operator()(void* search) const noexcept {
        if (search) Icu::StringSearchBackend::Close(search);
    }
};

using OwnedSearch = std::unique_ptr<void, SearchDeleter>;

struct SearchSlot {
    void* handle = nullptr;
    std::mutex mutex;
    Icu::CollatorInternal::StagedBorrowedCollator borrowedCollator;
    std::shared_ptr<std::u16string> patternStorage;
    std::vector<std::shared_ptr<std::u16string>> retainedPatternStorage;
    std::shared_ptr<std::u16string> textStorage;
    std::vector<std::shared_ptr<std::u16string>> retainedTextStorage;
    Icu::BreakIteratorInternal::ResolvedBreakIterator breakIterator;

    ~SearchSlot() {
        borrowedCollator = {};
        if (handle) Icu::StringSearchBackend::Close(handle);
    }
};

using ActiveSearchList = std::vector<const SearchSlot*>;

struct ActiveSearchesTag {};

ActiveSearchList& ActiveSearches() {
    return HostThreadLocal<ActiveSearchList, ActiveSearchesTag>();
}

bool IsActiveSearch(const SearchSlot* slot) {
    const auto& active = ActiveSearches();
    return std::find(active.begin(), active.end(), slot) != active.end();
}

class SearchSlotLock {
public:
    SearchSlotLock(SearchSlot& slot, const char* caller) {
        if (IsActiveSearch(&slot)) GuestFault_nid_no_patch(caller);
        slot.mutex.lock();
        try {
            ActiveSearches().push_back(&slot);
        } catch (...) {
            slot.mutex.unlock();
            throw;
        }
        slot_ = &slot;
    }

    SearchSlotLock(const SearchSlotLock&) = delete;
    SearchSlotLock& operator=(const SearchSlotLock&) = delete;

    ~SearchSlotLock() noexcept {
        if (!slot_) return;
        auto& active = ActiveSearches();
        const auto it = std::find(active.rbegin(), active.rend(), slot_);
        if (it != active.rend()) active.erase(std::next(it).base());
        slot_->mutex.unlock();
    }

private:
    SearchSlot* slot_ = nullptr;
};

std::mutex g_searchesMutex;
std::map<const void*, std::shared_ptr<SearchSlot>> g_openSearches;

std::shared_ptr<SearchSlot> RequireSlot(const void* search, const char* caller) {
    std::lock_guard lock(g_searchesMutex);
    const auto it = g_openSearches.find(search);
    if (it == g_openSearches.end()) GuestFault_nid_no_patch(caller);
    return it->second;
}

}

extern "C" {

UCollator* APS5_VABI usearch_getCollator_nid_postfix(const UStringSearch* search) {
    if (search == nullptr) return nullptr;
    auto slot = RequireSlot(search, __func__);
    SearchSlotLock lock(*slot, __func__);
    return static_cast<UCollator*>(slot->borrowedCollator.NativeHandle());
}

std::int32_t APS5_VABI usearch_getMatchedLength_nid_postfix(const UStringSearch* search) {
    if (search == nullptr) return Done;
    auto slot = RequireSlot(search, __func__);
    SearchSlotLock lock(*slot, __func__);
    Icu::CollatorInternal::BorrowedCollatorLock collLock(slot->borrowedCollator, __func__);
    return Icu::StringSearchBackend::GetMatchedLength(slot->handle);
}

std::int32_t APS5_VABI usearch_next_nid_postfix(UStringSearch* search, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0 || search == nullptr) return Done;
    auto slot = RequireSlot(search, __func__);
    auto local = incoming;
    std::int32_t pos = Done;
    {
        SearchSlotLock lock(*slot, __func__);
        Icu::CollatorInternal::BorrowedCollatorLock collLock(slot->borrowedCollator, __func__);
        auto biLock = slot->breakIterator.Lock(__func__);
        pos = Icu::StringSearchBackend::Next(slot->handle, &local);
    }
    WriteStatus(status, incoming, local, __func__);
    return pos;
}

UStringSearch* APS5_VABI usearch_open_nid_postfix(const char16_t* pattern, std::int32_t patternLength,
                                                  const char16_t* text, std::int32_t textLength,
                                                  const char* locale, UBreakIterator* breakIterator,
                                                  std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (locale == nullptr) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    const std::string hostLocale = ReadGuestCString(locale, __func__);
    Icu::BreakIteratorInternal::ResolvedBreakIterator resolvedBi;
    if (breakIterator != nullptr) {
        resolvedBi = Icu::BreakIteratorInternal::Resolve(breakIterator);
        if (!resolvedBi.nativeHandle) GuestFault_nid_no_patch(__func__);
    }
    auto slot = std::make_shared<SearchSlot>();
    slot->breakIterator = resolvedBi;
    const char16_t* patternPtr = nullptr;
    std::int32_t hostPatternLength = patternLength;
    if (pattern != nullptr) {
        if (patternLength < -1) {
            slot->patternStorage = std::make_shared<std::u16string>();
            patternPtr = slot->patternStorage->c_str();
        } else {
            slot->patternStorage = std::make_shared<std::u16string>(
                ReadGuestU16String(pattern, patternLength, __func__));
            patternPtr = slot->patternStorage->c_str();
            hostPatternLength = static_cast<std::int32_t>(slot->patternStorage->size());
        }
    }
    const char16_t* textPtr = nullptr;
    std::int32_t hostTextLength = textLength;
    if (text != nullptr) {
        if (textLength < -1) {
            slot->textStorage = std::make_shared<std::u16string>();
            textPtr = slot->textStorage->c_str();
        } else {
            slot->textStorage = std::make_shared<std::u16string>(
                ReadGuestU16String(text, textLength, __func__));
            textPtr = slot->textStorage->c_str();
            hostTextLength = static_cast<std::int32_t>(slot->textStorage->size());
        }
    }
    auto local = incoming;
    OwnedSearch owned(Icu::StringSearchBackend::Open(patternPtr, hostPatternLength, textPtr, hostTextLength,
                                                     hostLocale.c_str(), nullptr, &local));
    if (local != incoming && !CopyOut(status, &local, sizeof(local))) {
        owned.reset();
        GuestFault_nid_no_patch(__func__);
    }
    if (local > 0 || !owned) return nullptr;
    slot->borrowedCollator = Icu::CollatorInternal::StageBorrowedCollator(
        Icu::StringSearchBackend::GetCollator(owned.get()));
    std::map<const void*, std::shared_ptr<SearchSlot>> staging;
    staging.emplace(owned.get(), slot);
    auto searchNode = staging.extract(owned.get());
    if (resolvedBi.nativeHandle) {
        auto attachStatus = local;
        bool attachStatusWriteFailed = false;
        {
            auto biLock = resolvedBi.Lock(__func__);
            Icu::StringSearchBackend::SetBreakIterator(owned.get(), resolvedBi.nativeHandle, &attachStatus);
            if (attachStatus != local && !CopyOut(status, &attachStatus, sizeof(attachStatus))) {
                attachStatusWriteFailed = true;
            }
            if (attachStatusWriteFailed || attachStatus > 0) {
                owned.reset();
                if (slot->textStorage
                    && Icu::BreakIteratorBackend::UsesTextBuffer(resolvedBi.nativeHandle, textPtr)) {
                    resolvedBi.RetainTextStorage(slot->textStorage);
                }
            } else {
                resolvedBi.SetTextStorage(slot->textStorage);
            }
        }
        if (attachStatusWriteFailed) GuestFault_nid_no_patch(__func__);
        if (attachStatus > 0) return nullptr;
    }
    slot->handle = owned.release();
    void* handle = slot->handle;
    slot->borrowedCollator.Commit();
    {
        std::lock_guard lock(g_searchesMutex);
        g_openSearches.insert(std::move(searchNode));
    }
    return static_cast<UStringSearch*>(handle);
}

void APS5_VABI usearch_reset_nid_postfix(UStringSearch* search) {
    if (search == nullptr) return;
    auto slot = RequireSlot(search, __func__);
    SearchSlotLock lock(*slot, __func__);
    Icu::CollatorInternal::BorrowedCollatorLock collLock(slot->borrowedCollator, __func__);
    auto biLock = slot->breakIterator.Lock(__func__);
    Icu::StringSearchBackend::Reset(slot->handle);
}

void APS5_VABI usearch_setAttribute_nid_postfix(UStringSearch* search, std::int32_t attribute,
                                                std::int32_t value, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    auto local = incoming;
    if (local <= 0 && search != nullptr) {
        if (attribute < 0 || attribute >= AttributeCount) {
            local = Icu::IllegalArgument;
        } else {
            auto slot = RequireSlot(search, __func__);
            SearchSlotLock lock(*slot, __func__);
            Icu::CollatorInternal::BorrowedCollatorLock collLock(slot->borrowedCollator, __func__);
            auto biLock = slot->breakIterator.Lock(__func__);
            Icu::StringSearchBackend::SetAttribute(slot->handle, attribute, value, &local);
        }
    }
    if (value == AttributeValueCount) {
        local = Icu::IllegalArgument;
        if (!CopyOut(status, &local, sizeof(local))) GuestFault_nid_no_patch(__func__);
        return;
    }
    WriteStatus(status, incoming, local, __func__);
}

void APS5_VABI usearch_setOffset_nid_postfix(UStringSearch* search, std::int32_t position, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0 || search == nullptr) return;
    auto slot = RequireSlot(search, __func__);
    auto local = incoming;
    {
        SearchSlotLock lock(*slot, __func__);
        Icu::CollatorInternal::BorrowedCollatorLock collLock(slot->borrowedCollator, __func__);
        auto biLock = slot->breakIterator.Lock(__func__);
        Icu::StringSearchBackend::SetOffset(slot->handle, position, &local);
    }
    WriteStatus(status, incoming, local, __func__);
}

void APS5_VABI usearch_setPattern_nid_postfix(UStringSearch* search, const char16_t* pattern,
                                              std::int32_t patternLength, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    if (search == nullptr || pattern == nullptr || patternLength == 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    if (patternLength == -1) {
        char16_t firstUnit = 0;
        if (!CopyIn(&firstUnit, pattern, sizeof(firstUnit))) GuestFault_nid_no_patch(__func__);
        if (firstUnit == 0) {
            WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
            return;
        }
    }
    auto slot = RequireSlot(search, __func__);
    if (patternLength < -1) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    auto newPattern = std::make_shared<std::u16string>(ReadGuestU16String(pattern, patternLength, __func__));
    auto local = incoming;
    {
        SearchSlotLock lock(*slot, __func__);
        Icu::CollatorInternal::BorrowedCollatorLock collLock(slot->borrowedCollator, __func__);
        auto biLock = slot->breakIterator.Lock(__func__);
        slot->retainedPatternStorage.reserve(slot->retainedPatternStorage.size() + 1);
        Icu::StringSearchBackend::SetPattern(slot->handle, newPattern->c_str(),
                                             static_cast<std::int32_t>(newPattern->size()), &local);
        if (local <= 0) {
            slot->patternStorage = std::move(newPattern);
            slot->retainedPatternStorage.clear();
        } else {
            if (slot->patternStorage) slot->retainedPatternStorage.push_back(std::move(slot->patternStorage));
            slot->patternStorage = std::move(newPattern);
        }
    }
    WriteStatus(status, incoming, local, __func__);
}

void APS5_VABI usearch_setText_nid_postfix(UStringSearch* search, const char16_t* text,
                                           std::int32_t textLength, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    if (search == nullptr || text == nullptr || textLength < -1 || textLength == 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    auto slot = RequireSlot(search, __func__);
    auto newText = std::make_shared<std::u16string>(ReadGuestU16String(text, textLength, __func__));
    auto local = incoming;
    {
        SearchSlotLock lock(*slot, __func__);
        Icu::CollatorInternal::BorrowedCollatorLock collLock(slot->borrowedCollator, __func__);
        auto biLock = slot->breakIterator.Lock(__func__);
        slot->retainedTextStorage.reserve(slot->retainedTextStorage.size() + 1);
        Icu::StringSearchBackend::SetText(slot->handle, newText->c_str(),
                                          textLength == -1 ? -1 : static_cast<std::int32_t>(newText->size()), &local);
        if (local <= 0) {
            slot->textStorage = newText;
            slot->retainedTextStorage.clear();
            if (slot->breakIterator.nativeHandle) slot->breakIterator.SetTextStorage(newText);
        } else {
            if (slot->textStorage) slot->retainedTextStorage.push_back(std::move(slot->textStorage));
            slot->textStorage = newText;
            if (slot->breakIterator.nativeHandle) slot->breakIterator.RetainTextStorage(newText);
        }
    }
    WriteStatus(status, incoming, local, __func__);
}

}
