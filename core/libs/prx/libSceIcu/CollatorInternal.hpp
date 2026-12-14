#pragma once
#include <memory>

namespace Icu::CollatorInternal {

struct StagedBorrowedCollator {
    struct Impl;
    std::unique_ptr<Impl> impl;

    StagedBorrowedCollator() noexcept;
    explicit StagedBorrowedCollator(std::unique_ptr<Impl> state) noexcept;
    StagedBorrowedCollator(StagedBorrowedCollator&&) noexcept;
    StagedBorrowedCollator& operator=(StagedBorrowedCollator&&) noexcept;
    ~StagedBorrowedCollator() noexcept;

    void* NativeHandle() const noexcept;
    void Commit() noexcept;
};

class BorrowedCollatorLock {
public:
    BorrowedCollatorLock() noexcept = default;
    BorrowedCollatorLock(const StagedBorrowedCollator& collator, const char* caller);
    BorrowedCollatorLock(const BorrowedCollatorLock&) = delete;
    BorrowedCollatorLock& operator=(const BorrowedCollatorLock&) = delete;
    ~BorrowedCollatorLock() noexcept;

private:
    const void* slot_ = nullptr;
    void* mutex_ = nullptr;
};

StagedBorrowedCollator StageBorrowedCollator(void* nativeCollator);

}
