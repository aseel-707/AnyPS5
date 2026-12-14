#pragma once
#include <memory>
#include <mutex>
#include <string>

struct UBreakIterator;

namespace Icu::BreakIteratorInternal {

struct ResolvedBreakIterator {
    void* nativeHandle = nullptr;
    std::mutex* mutex = nullptr;
    std::shared_ptr<void> keepAlive;

    std::shared_ptr<std::u16string> GetTextStorage() const;
    void SetTextStorage(std::shared_ptr<std::u16string> textStorage) const;
    void RetainTextStorage(std::shared_ptr<std::u16string> textStorage) const;
};

ResolvedBreakIterator Resolve(const UBreakIterator* bi);
void CloseGuestUText(void* guestUText);

}
