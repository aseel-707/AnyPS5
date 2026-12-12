#pragma once

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace AsanSlice6 {

using ErrorReportCallback = void (APS5_VABI*)(const char*);

struct AsanGlobalSourceLocation {
    const char* filename;
    std::int32_t lineNo;
    std::int32_t columnNo;
};

struct AsanGlobal {
    std::uintptr_t beg;
    std::uintptr_t size;
    std::uintptr_t sizeWithRedzone;
    const char* name;
    const char* moduleName;
    std::uintptr_t hasDynamicInit;
    AsanGlobalSourceLocation* location;
    std::uintptr_t odrIndicator;
};

struct RegisteredGlobal {
    std::uintptr_t beg = 0;
    std::uintptr_t size = 0;
    std::uintptr_t sizeWithRedzone = 0;
    std::string name;
    std::string moduleName;
    bool hasDynamicInit = false;
    std::string filename;
    std::int32_t lineNo = 0;
    std::int32_t columnNo = 0;
    std::uintptr_t odrIndicator = 0;
};

class ErrnoGuard {
public:
    ErrnoGuard() : savedErrno(errno) {}
    ~ErrnoGuard() { errno = savedErrno; }
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;

private:
    int savedErrno;
};

inline constexpr std::size_t kMaxGlobalsBatch = 65536;
inline constexpr std::size_t kMaxRegisteredGlobals = 131072;
inline constexpr std::size_t kMaxGlobalStringLength = 4096;
inline constexpr std::size_t kDescriptionCapacity = 128;
inline constexpr std::size_t kReportCapacity = 4096;

struct DynamicInitFrame {
    std::string moduleName;
};

struct State {
    std::mutex mutex;

    bool reportPresent = false;
    std::uintptr_t reportPc = 0;
    std::uintptr_t reportBp = 0;
    std::uintptr_t reportSp = 0;
    std::uintptr_t reportAddress = 0;
    int reportAccessType = 0;
    std::size_t reportAccessSize = 0;
    std::uint32_t reportExperimentId = 0;
    char reportDescription[kDescriptionCapacity]{};
    char reportBuffer[kReportCapacity]{};
    std::size_t reportSize = 0;
    ErrorReportCallback errorReportCallback = nullptr;

    std::vector<RegisteredGlobal> globals;
    std::unordered_set<std::uintptr_t> registeredImageFlags;
    std::vector<DynamicInitFrame> dynamicInitStack;
};

inline State& GetState() {
    static State state;
    return state;
}

inline thread_local std::size_t threadDynamicInitDepth = 0;
inline thread_local std::uint64_t threadNoReturnCount = 0;

inline const RegisteredGlobal* FindGlobalLocked(const State& state, std::uintptr_t address) {
    for (const auto& entry : state.globals) {
        const std::uintptr_t span = entry.sizeWithRedzone >= entry.size ? entry.sizeWithRedzone : entry.size;
        if (span == 0) {
            if (address == entry.beg) return &entry;
            continue;
        }
        const std::uintptr_t maxEnd = std::numeric_limits<std::uintptr_t>::max();
        const std::uintptr_t end = (entry.beg <= maxEnd - span) ? (entry.beg + span) : maxEnd;
        if (address >= entry.beg && address < end) return &entry;
    }
    return nullptr;
}

inline bool ReadOptionalGuestString(const char* guestStr, std::string& out, const char* funcName) {
    out.clear();
    if (guestStr == nullptr) return true;
    const int status = CopyGuestString_nid_no_patch(guestStr, kMaxGlobalStringLength, out);
    if (status == 0) return true;
    if (status == 63) {
        std::vector<char> truncated(kMaxGlobalStringLength - 1);
        if (!GuestCopyIn_nid_no_patch(truncated.data(), guestStr, truncated.size())) {
            GuestFault_nid_no_patch(funcName);
        }
        out.assign(truncated.data(), truncated.size());
        return true;
    }
    GuestFault_nid_no_patch(funcName);
}

inline std::vector<RegisteredGlobal> DecodeGlobalsFromGuest(const void* globalsPtr, std::size_t count, const char* funcName) {
    std::vector<RegisteredGlobal> decoded;
    if (count == 0) return decoded;
    if (globalsPtr == nullptr) GuestFault_nid_no_patch(funcName);
    if (count > kMaxGlobalsBatch || count > std::numeric_limits<std::size_t>::max() / sizeof(AsanGlobal)) {
        GuestFault_nid_no_patch(funcName);
    }

    const std::size_t totalBytes = count * sizeof(AsanGlobal);
    std::vector<AsanGlobal> rawGlobals(count);
    if (!GuestCopyIn_nid_no_patch(rawGlobals.data(), globalsPtr, totalBytes)) {
        GuestFault_nid_no_patch(funcName);
    }

    decoded.reserve(count);
    for (const auto& raw : rawGlobals) {
        RegisteredGlobal entry;
        entry.beg = raw.beg;
        entry.size = raw.size;
        entry.sizeWithRedzone = raw.sizeWithRedzone;
        entry.hasDynamicInit = raw.hasDynamicInit != 0;
        entry.odrIndicator = raw.odrIndicator;
        ReadOptionalGuestString(raw.name, entry.name, funcName);
        ReadOptionalGuestString(raw.moduleName, entry.moduleName, funcName);
        if (raw.location != nullptr) {
            AsanGlobalSourceLocation loc{};
            if (!GuestCopyIn_nid_no_patch(&loc, raw.location, sizeof(loc))) {
                GuestFault_nid_no_patch(funcName);
            }
            ReadOptionalGuestString(loc.filename, entry.filename, funcName);
            entry.lineNo = loc.lineNo;
            entry.columnNo = loc.columnNo;
        }
        decoded.push_back(std::move(entry));
    }
    return decoded;
}

inline std::string FormatGlobalLocationLocked(const RegisteredGlobal& entry, std::uintptr_t address) {
    char buffer[512];
    const char* globalName = entry.name.empty() ? "<unnamed>" : entry.name.c_str();
    const char* moduleName = entry.moduleName.empty() ? "<unknown>" : entry.moduleName.c_str();
    if (address >= entry.beg && address - entry.beg < entry.size) {
        std::snprintf(
            buffer,
            sizeof(buffer),
            "0x%llx is located %llu bytes inside of global variable '%s' defined in '%s' (0x%llx) of size %llu",
            static_cast<unsigned long long>(address),
            static_cast<unsigned long long>(address - entry.beg),
            globalName,
            moduleName,
            static_cast<unsigned long long>(entry.beg),
            static_cast<unsigned long long>(entry.size));
    } else {
        const std::uintptr_t afterOffset = address >= entry.beg + entry.size ? (address - (entry.beg + entry.size)) : 0;
        std::snprintf(
            buffer,
            sizeof(buffer),
            "0x%llx is located %llu bytes after global variable '%s' defined in '%s' (0x%llx) of size %llu",
            static_cast<unsigned long long>(address),
            static_cast<unsigned long long>(afterOffset),
            globalName,
            moduleName,
            static_cast<unsigned long long>(entry.beg),
            static_cast<unsigned long long>(entry.size));
    }
    return std::string(buffer);
}

inline void RecordExpReport(
    std::uintptr_t address,
    std::size_t accessSize,
    bool isWrite,
    std::uint32_t experimentId,
    std::uintptr_t pc,
    std::uintptr_t bp,
    std::uintptr_t sp,
    bool abortOnReport,
    const char* funcName) {
    ErrnoGuard errnoGuard;
    ErrorReportCallback callback = nullptr;
    std::string reportSnapshot;

    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);

        const RegisteredGlobal* global = FindGlobalLocked(state, address);
        const char* description = "unknown-crash";
        std::string locationDetail;
        if (global != nullptr) {
            const bool initOrderFiasco =
                global->hasDynamicInit &&
                !state.dynamicInitStack.empty() &&
                state.dynamicInitStack.back().moduleName != global->moduleName;
            description = initOrderFiasco ? "initialization-order-fiasco" : "global-buffer-overflow";
            locationDetail = FormatGlobalLocationLocked(*global, address);
        }

        state.reportPresent = true;
        state.reportPc = pc;
        state.reportBp = bp;
        state.reportSp = sp;
        state.reportAddress = address;
        state.reportAccessType = isWrite ? 1 : 0;
        state.reportAccessSize = accessSize;
        state.reportExperimentId = experimentId;

        std::snprintf(state.reportDescription, sizeof(state.reportDescription), "%s", description);

        int written = 0;
        if (!locationDetail.empty()) {
            written = std::snprintf(
                state.reportBuffer,
                sizeof(state.reportBuffer),
                "ERROR: AddressSanitizer: %s on address 0x%llx (pc 0x%llx bp 0x%llx sp 0x%llx)\n"
                "%s of size %llu at 0x%llx (experiment %u)\n"
                "%s\n",
                description,
                static_cast<unsigned long long>(address),
                static_cast<unsigned long long>(pc),
                static_cast<unsigned long long>(bp),
                static_cast<unsigned long long>(sp),
                isWrite ? "WRITE" : "READ",
                static_cast<unsigned long long>(accessSize),
                static_cast<unsigned long long>(address),
                static_cast<unsigned>(experimentId),
                locationDetail.c_str());
        } else {
            written = std::snprintf(
                state.reportBuffer,
                sizeof(state.reportBuffer),
                "ERROR: AddressSanitizer: %s on address 0x%llx (pc 0x%llx bp 0x%llx sp 0x%llx)\n"
                "%s of size %llu at 0x%llx (experiment %u)\n",
                description,
                static_cast<unsigned long long>(address),
                static_cast<unsigned long long>(pc),
                static_cast<unsigned long long>(bp),
                static_cast<unsigned long long>(sp),
                isWrite ? "WRITE" : "READ",
                static_cast<unsigned long long>(accessSize),
                static_cast<unsigned long long>(address),
                static_cast<unsigned>(experimentId));
        }

        if (written < 0) {
            state.reportBuffer[0] = '\0';
            state.reportSize = 0;
        } else {
            const std::size_t clamped = std::min(static_cast<std::size_t>(written), sizeof(state.reportBuffer) - 1);
            state.reportBuffer[clamped] = '\0';
            state.reportSize = clamped;
        }

        callback = state.errorReportCallback;
        if (callback != nullptr) {
            reportSnapshot.assign(state.reportBuffer, state.reportSize);
        }
    }

    if (callback != nullptr) {
        callback(reportSnapshot.c_str());
    }

    if (abortOnReport) {
        GuestFault_nid_no_patch(funcName);
    }
}

inline int ReportPresent() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? 1 : 0;
}

inline void* GetReportPc() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? reinterpret_cast<void*>(state.reportPc) : nullptr;
}

inline void* GetReportBp() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? reinterpret_cast<void*>(state.reportBp) : nullptr;
}

inline void* GetReportSp() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? reinterpret_cast<void*>(state.reportSp) : nullptr;
}

inline void* GetReportAddress() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? reinterpret_cast<void*>(state.reportAddress) : nullptr;
}

inline int GetReportAccessType() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? state.reportAccessType : 0;
}

inline std::size_t GetReportAccessSize() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? state.reportAccessSize : 0;
}

inline const char* GetReportDescription() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? state.reportDescription : nullptr;
}

inline const char* CurrentErrorReport() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? state.reportBuffer : nullptr;
}

inline std::size_t CurrentErrorReportSize() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportPresent ? state.reportSize : 0;
}

inline void SetErrorReportCallback(ErrorReportCallback callback) {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.errorReportCallback = callback;
}

inline void RegisterGlobals(void* globals, std::size_t count, const char* funcName) {
    ErrnoGuard errnoGuard;
    auto decoded = DecodeGlobalsFromGuest(globals, count, funcName);
    if (decoded.empty()) return;

    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    for (auto& entry : decoded) {
        bool updated = false;
        for (auto& existing : state.globals) {
            if (existing.beg == entry.beg && existing.size == entry.size) {
                existing = std::move(entry);
                updated = true;
                break;
            }
        }
        if (!updated && state.globals.size() < kMaxRegisteredGlobals) {
            state.globals.push_back(std::move(entry));
        }
    }
}

inline void UnregisterGlobals(void* globals, std::size_t count, const char* funcName) {
    ErrnoGuard errnoGuard;
    if (count == 0) return;
    if (globals == nullptr) GuestFault_nid_no_patch(funcName);
    if (count > kMaxGlobalsBatch || count > std::numeric_limits<std::size_t>::max() / sizeof(AsanGlobal)) {
        GuestFault_nid_no_patch(funcName);
    }

    std::vector<AsanGlobal> rawGlobals(count);
    if (!GuestCopyIn_nid_no_patch(rawGlobals.data(), globals, count * sizeof(AsanGlobal))) {
        GuestFault_nid_no_patch(funcName);
    }

    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    for (const auto& raw : rawGlobals) {
        state.globals.erase(
            std::remove_if(
                state.globals.begin(),
                state.globals.end(),
                [&raw](const RegisteredGlobal& entry) {
                    return entry.beg == raw.beg && entry.size == raw.size;
                }),
            state.globals.end());
    }
}

inline void RegisterElfGlobals(std::uintptr_t* flag, void* start, void* stop, const char* funcName) {
    ErrnoGuard errnoGuard;
    if (flag == nullptr) GuestFault_nid_no_patch(funcName);

    std::uintptr_t flagValue = 0;
    if (!GuestCopyIn_nid_no_patch(&flagValue, flag, sizeof(flagValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (flagValue != 0) return;

    if (start == nullptr || stop == nullptr) return;
    const auto startAddr = reinterpret_cast<std::uintptr_t>(start);
    const auto stopAddr = reinterpret_cast<std::uintptr_t>(stop);
    if (stopAddr < startAddr) GuestFault_nid_no_patch(funcName);

    const std::size_t count = static_cast<std::size_t>(stopAddr - startAddr) / sizeof(AsanGlobal);
    auto decoded = DecodeGlobalsFromGuest(start, count, funcName);

    if (!GuestWritable_nid_no_patch(flag, sizeof(std::uintptr_t))) {
        GuestFault_nid_no_patch(funcName);
    }

    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        for (auto& entry : decoded) {
            bool updated = false;
            for (auto& existing : state.globals) {
                if (existing.beg == entry.beg && existing.size == entry.size) {
                    existing = std::move(entry);
                    updated = true;
                    break;
                }
            }
            if (!updated && state.globals.size() < kMaxRegisteredGlobals) {
                state.globals.push_back(std::move(entry));
            }
        }
    }

    const std::uintptr_t one = 1;
    if (!GuestCopyOut_nid_no_patch(flag, &one, sizeof(one))) {
        GuestFault_nid_no_patch(funcName);
    }
}

inline void UnregisterElfGlobals(std::uintptr_t* flag, void* start, void* stop, const char* funcName) {
    ErrnoGuard errnoGuard;
    if (flag == nullptr) GuestFault_nid_no_patch(funcName);

    std::uintptr_t flagValue = 0;
    if (!GuestCopyIn_nid_no_patch(&flagValue, flag, sizeof(flagValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (flagValue == 0) return;

    std::vector<AsanGlobal> rawGlobals;
    if (start != nullptr && stop != nullptr) {
        const auto startAddr = reinterpret_cast<std::uintptr_t>(start);
        const auto stopAddr = reinterpret_cast<std::uintptr_t>(stop);
        if (stopAddr < startAddr) GuestFault_nid_no_patch(funcName);
        const std::size_t count = static_cast<std::size_t>(stopAddr - startAddr) / sizeof(AsanGlobal);
        if (count > kMaxGlobalsBatch || count > std::numeric_limits<std::size_t>::max() / sizeof(AsanGlobal)) {
            GuestFault_nid_no_patch(funcName);
        }
        if (count > 0) {
            rawGlobals.resize(count);
            if (!GuestCopyIn_nid_no_patch(rawGlobals.data(), start, count * sizeof(AsanGlobal))) {
                GuestFault_nid_no_patch(funcName);
            }
        }
    }

    if (!GuestWritable_nid_no_patch(flag, sizeof(std::uintptr_t))) {
        GuestFault_nid_no_patch(funcName);
    }

    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        for (const auto& raw : rawGlobals) {
            state.globals.erase(
                std::remove_if(
                    state.globals.begin(),
                    state.globals.end(),
                    [&raw](const RegisteredGlobal& entry) {
                        return entry.beg == raw.beg && entry.size == raw.size;
                    }),
                state.globals.end());
        }
    }

    const std::uintptr_t zero = 0;
    if (!GuestCopyOut_nid_no_patch(flag, &zero, sizeof(zero))) {
        GuestFault_nid_no_patch(funcName);
    }
}

inline void RegisterImageGlobals(std::uintptr_t* flag, const char* funcName) {
    ErrnoGuard errnoGuard;
    if (flag == nullptr) GuestFault_nid_no_patch(funcName);

    std::uintptr_t flagValue = 0;
    if (!GuestCopyIn_nid_no_patch(&flagValue, flag, sizeof(flagValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (flagValue != 0) return;

    if (!GuestWritable_nid_no_patch(flag, sizeof(std::uintptr_t))) {
        GuestFault_nid_no_patch(funcName);
    }

    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        if (state.registeredImageFlags.size() < kMaxRegisteredGlobals) {
            state.registeredImageFlags.insert(reinterpret_cast<std::uintptr_t>(flag));
        }
    }

    const std::uintptr_t one = 1;
    if (!GuestCopyOut_nid_no_patch(flag, &one, sizeof(one))) {
        GuestFault_nid_no_patch(funcName);
    }
}

inline void UnregisterImageGlobals(std::uintptr_t* flag, const char* funcName) {
    ErrnoGuard errnoGuard;
    if (flag == nullptr) GuestFault_nid_no_patch(funcName);

    std::uintptr_t flagValue = 0;
    if (!GuestCopyIn_nid_no_patch(&flagValue, flag, sizeof(flagValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (flagValue == 0) return;

    if (!GuestWritable_nid_no_patch(flag, sizeof(std::uintptr_t))) {
        GuestFault_nid_no_patch(funcName);
    }

    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        state.registeredImageFlags.erase(reinterpret_cast<std::uintptr_t>(flag));
    }

    const std::uintptr_t zero = 0;
    if (!GuestCopyOut_nid_no_patch(flag, &zero, sizeof(zero))) {
        GuestFault_nid_no_patch(funcName);
    }
}

inline void BeforeDynamicInit(const char* moduleName, const char* funcName) {
    ErrnoGuard errnoGuard;
    std::string moduleNameCopy;
    ReadOptionalGuestString(moduleName, moduleNameCopy, funcName);

    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.dynamicInitStack.push_back(DynamicInitFrame{std::move(moduleNameCopy)});
    ++threadDynamicInitDepth;
}

inline void AfterDynamicInit() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.dynamicInitStack.empty()) {
        state.dynamicInitStack.pop_back();
    }
    if (threadDynamicInitDepth > 0) {
        --threadDynamicInitDepth;
    }
}

inline void HandleNoReturn() {
    ++threadNoReturnCount;
    if (threadDynamicInitDepth == 0) return;

    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    while (threadDynamicInitDepth > 0) {
        if (!state.dynamicInitStack.empty()) {
            state.dynamicInitStack.pop_back();
        }
        --threadDynamicInitDepth;
    }
}

inline const char* LocateAddress(
    void* addr,
    char* name,
    std::size_t nameSize,
    void** regionAddress,
    std::size_t* regionSize,
    const char* funcName) {
    ErrnoGuard errnoGuard;

    const char* kind = "unknown";
    std::string foundName;
    void* foundRegionAddress = nullptr;
    std::size_t foundRegionSize = 0;

    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        const RegisteredGlobal* global = FindGlobalLocked(state, reinterpret_cast<std::uintptr_t>(addr));
        if (global != nullptr) {
            kind = "global";
            foundName = global->name;
            foundRegionAddress = reinterpret_cast<void*>(global->beg);
            foundRegionSize = static_cast<std::size_t>(global->size);
        }
    }

    std::string nameToWrite;
    std::size_t nameWriteBytes = 0;
    if (name != nullptr && nameSize > 0) {
        const std::size_t copyLen = std::min(foundName.size(), nameSize - 1);
        nameToWrite.assign(foundName.data(), copyLen);
        nameToWrite.push_back('\0');
        nameWriteBytes = nameToWrite.size();
        if (!GuestWritable_nid_no_patch(name, nameWriteBytes)) {
            GuestFault_nid_no_patch(funcName);
        }
    }
    if (regionAddress != nullptr && !GuestWritable_nid_no_patch(regionAddress, sizeof(void*))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (regionSize != nullptr && !GuestWritable_nid_no_patch(regionSize, sizeof(std::size_t))) {
        GuestFault_nid_no_patch(funcName);
    }

    if (nameWriteBytes > 0) {
        if (!GuestCopyOut_nid_no_patch(name, nameToWrite.data(), nameWriteBytes)) {
            GuestFault_nid_no_patch(funcName);
        }
    }
    if (regionAddress != nullptr) {
        if (!GuestCopyOut_nid_no_patch(regionAddress, &foundRegionAddress, sizeof(foundRegionAddress))) {
            GuestFault_nid_no_patch(funcName);
        }
    }
    if (regionSize != nullptr) {
        if (!GuestCopyOut_nid_no_patch(regionSize, &foundRegionSize, sizeof(foundRegionSize))) {
            GuestFault_nid_no_patch(funcName);
        }
    }

    return kind;
}

inline void DescribeAddress(void* addr) {
    ErrnoGuard errnoGuard;
    const auto address = reinterpret_cast<std::uintptr_t>(addr);
    std::string message;
    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        const RegisteredGlobal* global = FindGlobalLocked(state, address);
        if (global != nullptr) {
            message = FormatGlobalLocationLocked(*global, address);
        } else {
            char buffer[160];
            std::snprintf(
                buffer,
                sizeof(buffer),
                "Address 0x%llx is located at unknown address",
                static_cast<unsigned long long>(address));
            message.assign(buffer);
        }
    }
    std::fprintf(stderr, "%s\n", message.c_str());
    std::fflush(stderr);
}

}
