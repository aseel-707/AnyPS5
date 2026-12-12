#pragma once
#include <cstdint>
#include <memory>
#include <mutex>

struct UConstrainedFieldPosition;

namespace Icu {

enum class ConstrainedFieldConstraint : std::int8_t {
    None,
    Category,
    Field
};

struct ConstrainedFieldPositionState {
    std::int32_t category = 0;
    std::int32_t field = 0;
    std::int32_t start = 0;
    std::int32_t limit = 0;
    std::int64_t context = 0;
    ConstrainedFieldConstraint constraint = ConstrainedFieldConstraint::None;
};

struct ConstrainedFieldPositionHandle {
    std::shared_ptr<void> owner;
    std::unique_lock<std::mutex> lock;
    void* slot = nullptr;
};

bool AcquireConstrainedFieldPosition(UConstrainedFieldPosition* handle, ConstrainedFieldPositionHandle& out,
                                     ConstrainedFieldPositionState& state);
void CommitConstrainedFieldPosition(ConstrainedFieldPositionHandle& handle, const ConstrainedFieldPositionState& state);

}
