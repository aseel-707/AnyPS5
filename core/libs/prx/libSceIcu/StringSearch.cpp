#include "prx/libSceIcu/BreakIteratorBackend.hpp"
#include "prx/libSceIcu/BreakIteratorInternal.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libSceIcu/StringSearchBackend.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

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
    for (;;) {
        char chunk[0x1000];
        const auto address = reinterpret_cast<std::uintptr_t>(source) + text.size();
        const std::size_t count = sizeof(chunk) - (address % sizeof(chunk));
        if (!CopyIn(chunk, source + text.size(), count)) GuestFault_nid_no_patch(caller);
        const auto* end = static_cast<const char*>(std::memchr(chunk, 0, count));
        text.append(chunk, end ? static_cast<std::size_t>(end - chunk) : count);
        if (end) return text;
    }
}

std::u16string ReadGuestU16String(const char16_t* source, std::int32_t length, const char* caller) {
    std::u16string text;
    if (length >= 0) {
        if (length == 0) return text;
        const auto count = static_cast<std::size_t>(length);
        if (count > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)) GuestFault_nid_no_patch(caller);
        text.resize(count);
        if (!CopyIn(text.data(), source, count * sizeof(char16_t))) GuestFault_nid_no_patch(caller);
        return text;
    }
    for (;;) {
        char16_t unit = 0;
        if (!CopyIn(&unit, source + text.size(), sizeof(unit))) GuestFault_nid_no_patch(caller);
        if (unit == 0) return text;
        text.push_back(unit);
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
    std::shared_ptr<std::u16string> patternStorage;
    std::shared_ptr<std::u16string> retainedPatternStorage;
    std::shared_ptr<std::u16string> textStorage;
    std::shared_ptr<std::u16string> retainedTextStorage;
    Icu::BreakIteratorInternal::ResolvedBreakIterator breakIterator;

    ~SearchSlot() {
        if (handle) Icu::StringSearchBackend::Close(handle);
    }
};

std::mutex g_searchesMutex;
std::unordered_map<const void*, std::shared_ptr<SearchSlot>> g_openSearches;

void RegisterSlot(void* handle, std::shared_ptr<SearchSlot> slot) {
    if (!handle || !slot) return;
    std::lock_guard lock(g_searchesMutex);
    g_openSearches.emplace(handle, std::move(slot));
}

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
    std::lock_guard lock(slot->mutex);
    return static_cast<UCollator*>(Icu::StringSearchBackend::GetCollator(slot->handle));
}

std::int32_t APS5_VABI usearch_getMatchedLength_nid_postfix(const UStringSearch* search) {
    if (search == nullptr) return Done;
    auto slot = RequireSlot(search, __func__);
    std::lock_guard lock(slot->mutex);
    return Icu::StringSearchBackend::GetMatchedLength(slot->handle);
}

std::int32_t APS5_VABI usearch_next_nid_postfix(UStringSearch* search, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0 || search == nullptr) return Done;
    auto slot = RequireSlot(search, __func__);
    auto local = incoming;
    std::int32_t pos = Done;
    {
        std::lock_guard lock(slot->mutex);
        std::unique_lock<std::mutex> biLock;
        if (slot->breakIterator.mutex) biLock = std::unique_lock<std::mutex>(*slot->breakIterator.mutex);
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
    OwnedSearch owned;
    bool statusWriteFailed = false;
    {
        std::unique_lock<std::mutex> biLock;
        if (resolvedBi.mutex) biLock = std::unique_lock<std::mutex>(*resolvedBi.mutex);
        std::shared_ptr<std::u16string> previousText = resolvedBi.GetTextStorage();
        const std::int32_t previousPos =
            resolvedBi.nativeHandle ? Icu::BreakIteratorBackend::Current(resolvedBi.nativeHandle) : 0;
        owned.reset(Icu::StringSearchBackend::Open(patternPtr, hostPatternLength, textPtr, hostTextLength,
                                                   hostLocale.c_str(), resolvedBi.nativeHandle, &local));
        const bool boundBreakIterator =
            resolvedBi.nativeHandle && slot->textStorage
            && Icu::BreakIteratorBackend::UsesTextBuffer(resolvedBi.nativeHandle, textPtr);
        if (local != incoming && !CopyOut(status, &local, sizeof(local))) {
            statusWriteFailed = true;
            owned.reset();
        }
        if (statusWriteFailed || local > 0 || !owned) {
            owned.reset();
            if (boundBreakIterator) {
                if (previousText) {
                    std::int32_t restoreStatus = 0;
                    Icu::BreakIteratorBackend::SetText(resolvedBi.nativeHandle, previousText->c_str(),
                                                       static_cast<std::int32_t>(previousText->size()),
                                                       &restoreStatus);
                    if (restoreStatus <= 0) {
                        if (previousPos > 0) {
                            Icu::BreakIteratorBackend::IsBoundary(resolvedBi.nativeHandle, previousPos);
                        }
                    } else {
                        resolvedBi.RetainTextStorage(slot->textStorage);
                    }
                } else {
                    resolvedBi.RetainTextStorage(slot->textStorage);
                }
            }
        } else {
            if (boundBreakIterator) {
                resolvedBi.SetTextStorage(slot->textStorage);
            }
            slot->handle = owned.release();
        }
    }
    if (statusWriteFailed) GuestFault_nid_no_patch(__func__);
    if (!slot->handle) return nullptr;
    void* handle = slot->handle;
    RegisterSlot(handle, std::move(slot));
    return static_cast<UStringSearch*>(handle);
}

void APS5_VABI usearch_reset_nid_postfix(UStringSearch* search) {
    if (search == nullptr) return;
    auto slot = RequireSlot(search, __func__);
    std::lock_guard lock(slot->mutex);
    std::unique_lock<std::mutex> biLock;
    if (slot->breakIterator.mutex) biLock = std::unique_lock<std::mutex>(*slot->breakIterator.mutex);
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
            std::lock_guard lock(slot->mutex);
            std::unique_lock<std::mutex> biLock;
            if (slot->breakIterator.mutex) biLock = std::unique_lock<std::mutex>(*slot->breakIterator.mutex);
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
        std::lock_guard lock(slot->mutex);
        std::unique_lock<std::mutex> biLock;
        if (slot->breakIterator.mutex) biLock = std::unique_lock<std::mutex>(*slot->breakIterator.mutex);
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
        std::lock_guard lock(slot->mutex);
        std::unique_lock<std::mutex> biLock;
        if (slot->breakIterator.mutex) biLock = std::unique_lock<std::mutex>(*slot->breakIterator.mutex);
        Icu::StringSearchBackend::SetPattern(slot->handle, newPattern->c_str(),
                                             static_cast<std::int32_t>(newPattern->size()), &local);
        if (local <= 0) {
            slot->patternStorage = std::move(newPattern);
            slot->retainedPatternStorage.reset();
        } else {
            slot->retainedPatternStorage = std::move(slot->patternStorage);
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
        std::lock_guard lock(slot->mutex);
        std::unique_lock<std::mutex> biLock;
        if (slot->breakIterator.mutex) biLock = std::unique_lock<std::mutex>(*slot->breakIterator.mutex);
        Icu::StringSearchBackend::SetText(slot->handle, newText->c_str(),
                                          textLength == -1 ? -1 : static_cast<std::int32_t>(newText->size()), &local);
        if (local <= 0) {
            slot->textStorage = newText;
            slot->retainedTextStorage.reset();
            if (slot->breakIterator.nativeHandle) slot->breakIterator.SetTextStorage(newText);
        } else {
            slot->retainedTextStorage = slot->textStorage;
            slot->textStorage = newText;
            if (slot->breakIterator.nativeHandle) slot->breakIterator.RetainTextStorage(newText);
        }
    }
    WriteStatus(status, incoming, local, __func__);
}

}
