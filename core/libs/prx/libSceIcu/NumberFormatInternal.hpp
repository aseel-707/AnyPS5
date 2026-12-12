#pragma once
#include <memory>
#include <mutex>

namespace Icu {

struct NumberFormatHandle {
    void* handle = nullptr;
    std::shared_ptr<void> owner;
    std::unique_lock<std::mutex> lock;
};

bool AcquireNumberFormat(const void* fmt, NumberFormatHandle& out);

}
