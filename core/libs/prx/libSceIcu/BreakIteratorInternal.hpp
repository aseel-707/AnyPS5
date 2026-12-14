#pragma once
#include <memory>
#include <string>

struct UBreakIterator;

namespace Icu::BreakIteratorInternal {

class ScopedLock {
public:
    ScopedLock() noexcept = default;
    ScopedLock(const void* slot, const char* caller);
    ScopedLock(ScopedLock&& other) noexcept;
    ScopedLock& operator=(ScopedLock&& other) noexcept;
    ScopedLock(const ScopedLock&) = delete;
    ScopedLock& operator=(const ScopedLock&) = delete;
    ~ScopedLock() noexcept;

private:
    const void* slot_ = nullptr;
};

struct ResolvedBreakIterator {
    void* nativeHandle = nullptr;
    std::shared_ptr<void> keepAlive;

    ScopedLock Lock(const char* caller) const;
    bool IsActive() const;
    void SetTextStorage(std::shared_ptr<std::u16string> textStorage) const;
    void RetainTextStorage(std::shared_ptr<std::u16string> textStorage) const;
};

ResolvedBreakIterator Resolve(const UBreakIterator* bi);

}
