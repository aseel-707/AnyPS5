#pragma once
#include <memory>

struct UBreakIterator;

namespace Icu::BreakIteratorInternal {

struct ResolvedBreakIterator {
    void* nativeHandle = nullptr;
    std::shared_ptr<void> keepAlive;
};

ResolvedBreakIterator Resolve(const UBreakIterator* bi);

}
