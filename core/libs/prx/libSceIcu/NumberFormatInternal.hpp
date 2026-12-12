#pragma once
#include <memory>
#include <mutex>

namespace Icu {

struct NumberFormatHandle {
    void* handle = nullptr;
    std::unique_lock<std::mutex> lock;
    std::shared_ptr<void> owner;
};

bool AcquireNumberFormat(const void* fmt, NumberFormatHandle& out);

}
