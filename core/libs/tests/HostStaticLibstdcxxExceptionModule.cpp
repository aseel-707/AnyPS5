#include <exception>
#include <stdexcept>
#include <string>

namespace {

struct CleanupGuard {
    int& count;
    ~CleanupGuard() { ++count; }
};

[[gnu::noinline]] void ThrowRuntimeError(const char* message) {
    throw std::runtime_error(message);
}

[[gnu::noinline]] void ThrowThroughCleanup(int& count, const char* message) {
    CleanupGuard guard {count};
    ThrowRuntimeError(message);
}

[[gnu::noinline]] void RethrowThroughCatch(int& count) {
    try {
        ThrowThroughCleanup(count, "rethrown");
    } catch (const std::runtime_error&) {
        throw;
    }
}

bool CatchesConversion() {
    try {
        (void)std::stoi("x");
    } catch (const std::invalid_argument& error) {
        return std::string(error.what()) == "stoi";
    }
    return false;
}

bool CatchesAcrossCleanup() {
    int destroyed = 0;
    try {
        ThrowThroughCleanup(destroyed, "cleanup");
    } catch (const std::runtime_error& error) {
        return destroyed == 1 && std::string(error.what()) == "cleanup";
    }
    return false;
}

bool CatchesRethrow() {
    int destroyed = 0;
    try {
        RethrowThroughCatch(destroyed);
    } catch (const std::runtime_error& error) {
        return destroyed == 1 && std::string(error.what()) == "rethrown";
    }
    return false;
}

bool CatchesExceptionPtr() {
    std::exception_ptr stored;
    try {
        ThrowRuntimeError("stored");
    } catch (...) {
        stored = std::current_exception();
    }
    if (!stored) return false;
    try {
        std::rethrow_exception(stored);
    } catch (const std::runtime_error& error) {
        return std::string(error.what()) == "stored";
    }
    return false;
}

bool CatchesRepeated() {
    constexpr int Throws = 1000;
    int caught = 0;
    for (int i = 0; i < Throws; ++i) {
        try {
            ThrowRuntimeError("repeat");
        } catch (const std::runtime_error&) {
            ++caught;
        }
    }
    return caught == Throws;
}

}

extern "C" const char* HostStaticLibstdcxxExceptionFailure() {
    if (!CatchesConversion()) return "std::stoi failure was not caught as std::invalid_argument";
    if (!CatchesAcrossCleanup()) return "std::runtime_error was not caught across cleanup";
    if (!CatchesRethrow()) return "rethrown std::runtime_error was not caught";
    if (!CatchesExceptionPtr()) return "std::rethrow_exception was not caught";
    if (!CatchesRepeated()) return "repeated std::runtime_error was not caught every time";
    return nullptr;
}
