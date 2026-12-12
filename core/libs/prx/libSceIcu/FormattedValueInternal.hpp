#pragma once
#include <memory>
#include <mutex>

namespace Icu {

struct FormattedValueHandle {
    std::shared_ptr<void> owner;
    std::unique_lock<std::mutex> lock;
    const void* value = nullptr;
};

void RegisterFormattedValue(const void* value, std::weak_ptr<void> owner, std::mutex* mutex);
void UnregisterFormattedValue(const void* value);
bool AcquireFormattedValue(const void* value, FormattedValueHandle& out);

}
