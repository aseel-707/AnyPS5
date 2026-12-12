#pragma once
#include <memory>
#include <mutex>

namespace Icu::CalendarInternal {

void RegisterBorrowedCalendar(const void* handle, std::shared_ptr<void> owner, std::mutex* ownerMutex);
void UnregisterBorrowedCalendar(const void* handle);

}
