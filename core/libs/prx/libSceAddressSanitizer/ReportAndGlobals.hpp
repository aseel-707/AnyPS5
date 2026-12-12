#pragma once

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <mutex>
#include <string>
#include <unordered_map>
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

struct GlobalKey {
    std::uintptr_t beg = 0;
    std::uintptr_t size = 0;
    bool operator==(const GlobalKey& other) const = default;
};

struct GlobalKeyHash {
    std::size_t operator()(const GlobalKey& key) const noexcept {
        const std::size_t h1 = std::hash<std::uintptr_t>{}(key.beg);
        const std::size_t h2 = std::hash<std::uintptr_t>{}(key.size);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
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
    bool hasPlain = false;
    std::vector<std::uintptr_t> elfFlags;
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
inline constexpr std::size_t kMaxRetainedGlobalStringBytes = 8 * 1024 * 1024;
inline constexpr std::size_t kMaxDynamicInitDepth = 4096;
inline constexpr std::size_t kDescriptionCapacity = 128;
inline constexpr std::size_t kReportCapacity = 4096;

struct DynamicInitFrame {
    std::string moduleName;
};

struct ReportMeta {
    bool present = false;
    std::uintptr_t pc = 0;
    std::uintptr_t bp = 0;
    std::uintptr_t sp = 0;
    std::uintptr_t address = 0;
    int accessType = 0;
    std::size_t accessSize = 0;
    std::uint32_t experimentId = 0;
    std::size_t reportSize = 0;
};

struct ReportSnapshot {
    ReportMeta meta{};
    char description[kDescriptionCapacity]{};
    char reportBuffer[kReportCapacity]{};
};

struct State {
    std::mutex mutex;

    ReportSnapshot latestReport{};
    ErrorReportCallback errorReportCallback = nullptr;

    std::vector<RegisteredGlobal> globals;
    std::unordered_map<GlobalKey, std::size_t, GlobalKeyHash> globalIndex;
    std::size_t retainedStringBytes = 0;
    std::unordered_set<std::uintptr_t> registeredImageFlags;
};

inline State& GetState() {
    static State& state = *new State();
    return state;
}

inline std::vector<DynamicInitFrame>& ThreadDynamicInitStack() {
    thread_local std::vector<DynamicInitFrame> stack;
    return stack;
}

inline std::vector<ReportSnapshot>& ThreadCallbackReportStack() {
    thread_local std::vector<ReportSnapshot> stack;
    return stack;
}

inline thread_local std::uint64_t threadNoReturnCount = 0;

class CallbackReportGuard {
public:
    explicit CallbackReportGuard(ReportSnapshot snapshot) {
        ThreadCallbackReportStack().push_back(std::move(snapshot));
    }
    ~CallbackReportGuard() {
        auto& stack = ThreadCallbackReportStack();
        if (!stack.empty()) {
            stack.pop_back();
        }
    }
    CallbackReportGuard(const CallbackReportGuard&) = delete;
    CallbackReportGuard& operator=(const CallbackReportGuard&) = delete;
};

inline std::size_t EntryStringBytes(const RegisteredGlobal& entry) {
    return entry.name.size() + entry.moduleName.size() + entry.filename.size();
}

inline bool HasElfFlag(const RegisteredGlobal& entry, std::uintptr_t flagAddr) {
    return std::find(entry.elfFlags.begin(), entry.elfFlags.end(), flagAddr) != entry.elfFlags.end();
}

inline void AddElfFlag(RegisteredGlobal& entry, std::uintptr_t flagAddr) {
    if (!HasElfFlag(entry, flagAddr)) {
        entry.elfFlags.push_back(flagAddr);
    }
}

inline bool RemoveElfFlag(RegisteredGlobal& entry, std::uintptr_t flagAddr) {
    const auto it = std::find(entry.elfFlags.begin(), entry.elfFlags.end(), flagAddr);
    if (it == entry.elfFlags.end()) return false;
    entry.elfFlags.erase(it);
    return true;
}

inline void EraseGlobalAtLocked(State& state, std::size_t idx) {
    const std::size_t lastIdx = state.globals.size() - 1;
    const GlobalKey eraseKey{state.globals[idx].beg, state.globals[idx].size};
    const std::size_t erasedBytes = EntryStringBytes(state.globals[idx]);
    state.retainedStringBytes = state.retainedStringBytes >= erasedBytes
        ? (state.retainedStringBytes - erasedBytes)
        : 0;
    state.globalIndex.erase(eraseKey);
    if (idx != lastIdx) {
        state.globals[idx] = std::move(state.globals[lastIdx]);
        const GlobalKey movedKey{state.globals[idx].beg, state.globals[idx].size};
        state.globalIndex[movedKey] = idx;
    }
    state.globals.pop_back();
}

inline void ReplaceEntryMetadataLocked(State& state, RegisteredGlobal& existing, RegisteredGlobal&& incoming) {
    const std::size_t oldBytes = EntryStringBytes(existing);
    const std::size_t newBytes = EntryStringBytes(incoming);
    state.retainedStringBytes = state.retainedStringBytes >= oldBytes
        ? (state.retainedStringBytes - oldBytes)
        : 0;
    state.retainedStringBytes += newBytes;
    existing.sizeWithRedzone = incoming.sizeWithRedzone;
    existing.name = std::move(incoming.name);
    existing.moduleName = std::move(incoming.moduleName);
    existing.hasDynamicInit = incoming.hasDynamicInit;
    existing.filename = std::move(incoming.filename);
    existing.lineNo = incoming.lineNo;
    existing.columnNo = incoming.columnNo;
    existing.odrIndicator = incoming.odrIndicator;
}

inline std::vector<RegisteredGlobal> CoalesceBatch(std::vector<RegisteredGlobal>&& decoded) {
    std::vector<RegisteredGlobal> unique;
    unique.reserve(decoded.size());
    std::unordered_map<GlobalKey, std::size_t, GlobalKeyHash> seen;
    seen.reserve(decoded.size());
    for (auto& entry : decoded) {
        const GlobalKey key{entry.beg, entry.size};
        const auto it = seen.find(key);
        if (it != seen.end()) {
            unique[it->second] = std::move(entry);
        } else {
            seen.emplace(key, unique.size());
            unique.push_back(std::move(entry));
        }
    }
    return unique;
}

inline bool CheckBatchBudgetLocked(const State& state, const std::vector<RegisteredGlobal>& batch) {
    std::size_t newEntries = 0;
    std::size_t addedBytes = 0;
    std::size_t removedBytes = 0;
    for (const auto& entry : batch) {
        const GlobalKey key{entry.beg, entry.size};
        const std::size_t entryBytes = EntryStringBytes(entry);
        if (addedBytes > std::numeric_limits<std::size_t>::max() - entryBytes) {
            return false;
        }
        addedBytes += entryBytes;
        const auto it = state.globalIndex.find(key);
        if (it != state.globalIndex.end()) {
            removedBytes += EntryStringBytes(state.globals[it->second]);
        } else {
            ++newEntries;
        }
    }
    if (newEntries > kMaxRegisteredGlobals || state.globals.size() > kMaxRegisteredGlobals - newEntries) {
        return false;
    }
    const std::size_t baseBytes = state.retainedStringBytes >= removedBytes
        ? (state.retainedStringBytes - removedBytes)
        : 0;
    if (addedBytes > kMaxRetainedGlobalStringBytes || baseBytes > kMaxRetainedGlobalStringBytes - addedBytes) {
        return false;
    }
    return true;
}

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
    std::size_t decodedStringBytes = 0;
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
        const std::size_t entryBytes = EntryStringBytes(entry);
        if (entryBytes > kMaxRetainedGlobalStringBytes || decodedStringBytes > kMaxRetainedGlobalStringBytes - entryBytes) {
            GuestFault_nid_no_patch(funcName);
        }
        decodedStringBytes += entryBytes;
        decoded.push_back(std::move(entry));
    }
    return CoalesceBatch(std::move(decoded));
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

inline bool ReadActiveOrLatestMeta(ReportMeta& out) {
    const auto& stack = ThreadCallbackReportStack();
    if (!stack.empty()) {
        out = stack.back().meta;
        return out.present;
    }
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    out = state.latestReport.meta;
    return out.present;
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
    ReportSnapshot snapshot{};

    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);

        const RegisteredGlobal* global = FindGlobalLocked(state, address);
        const char* description = "unknown-crash";
        std::string locationDetail;
        if (global != nullptr) {
            const auto& initStack = ThreadDynamicInitStack();
            const bool initOrderFiasco =
                global->hasDynamicInit &&
                !initStack.empty() &&
                initStack.back().moduleName != global->moduleName;
            description = initOrderFiasco ? "initialization-order-fiasco" : "global-buffer-overflow";
            locationDetail = FormatGlobalLocationLocked(*global, address);
        }

        snapshot.meta.present = true;
        snapshot.meta.pc = pc;
        snapshot.meta.bp = bp;
        snapshot.meta.sp = sp;
        snapshot.meta.address = address;
        snapshot.meta.accessType = isWrite ? 1 : 0;
        snapshot.meta.accessSize = accessSize;
        snapshot.meta.experimentId = experimentId;

        std::snprintf(snapshot.description, sizeof(snapshot.description), "%s", description);

        int written = 0;
        if (!locationDetail.empty()) {
            written = std::snprintf(
                snapshot.reportBuffer,
                sizeof(snapshot.reportBuffer),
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
                snapshot.reportBuffer,
                sizeof(snapshot.reportBuffer),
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
            snapshot.reportBuffer[0] = '\0';
            snapshot.meta.reportSize = 0;
        } else {
            const std::size_t clamped = std::min(static_cast<std::size_t>(written), sizeof(snapshot.reportBuffer) - 1);
            snapshot.reportBuffer[clamped] = '\0';
            snapshot.meta.reportSize = clamped;
        }

        state.latestReport = snapshot;
        callback = state.errorReportCallback;
    }

    if (callback != nullptr) {
        CallbackReportGuard guard(snapshot);
        callback(ThreadCallbackReportStack().back().reportBuffer);
    }

    if (abortOnReport) {
        GuestFault_nid_no_patch(funcName);
    }
}

inline int ReportPresent() {
    ReportMeta meta{};
    return ReadActiveOrLatestMeta(meta) ? 1 : 0;
}

inline void* GetReportPc() {
    ReportMeta meta{};
    return ReadActiveOrLatestMeta(meta) ? reinterpret_cast<void*>(meta.pc) : nullptr;
}

inline void* GetReportBp() {
    ReportMeta meta{};
    return ReadActiveOrLatestMeta(meta) ? reinterpret_cast<void*>(meta.bp) : nullptr;
}

inline void* GetReportSp() {
    ReportMeta meta{};
    return ReadActiveOrLatestMeta(meta) ? reinterpret_cast<void*>(meta.sp) : nullptr;
}

inline void* GetReportAddress() {
    ReportMeta meta{};
    return ReadActiveOrLatestMeta(meta) ? reinterpret_cast<void*>(meta.address) : nullptr;
}

inline int GetReportAccessType() {
    ReportMeta meta{};
    return ReadActiveOrLatestMeta(meta) ? meta.accessType : 0;
}

inline std::size_t GetReportAccessSize() {
    ReportMeta meta{};
    return ReadActiveOrLatestMeta(meta) ? meta.accessSize : 0;
}

inline const char* GetReportDescription() {
    thread_local char tlsDescription[kDescriptionCapacity]{};
    const auto& stack = ThreadCallbackReportStack();
    if (!stack.empty()) {
        if (!stack.back().meta.present) return nullptr;
        std::memcpy(tlsDescription, stack.back().description, sizeof(tlsDescription));
        tlsDescription[kDescriptionCapacity - 1] = '\0';
        return tlsDescription;
    }
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.latestReport.meta.present) return nullptr;
    std::memcpy(tlsDescription, state.latestReport.description, sizeof(tlsDescription));
    tlsDescription[kDescriptionCapacity - 1] = '\0';
    return tlsDescription;
}

inline const char* CurrentErrorReport() {
    thread_local char tlsReportBuffer[kReportCapacity]{};
    const auto& stack = ThreadCallbackReportStack();
    if (!stack.empty()) {
        if (!stack.back().meta.present) return nullptr;
        std::memcpy(tlsReportBuffer, stack.back().reportBuffer, sizeof(tlsReportBuffer));
        tlsReportBuffer[kReportCapacity - 1] = '\0';
        return tlsReportBuffer;
    }
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.latestReport.meta.present) return nullptr;
    std::memcpy(tlsReportBuffer, state.latestReport.reportBuffer, sizeof(tlsReportBuffer));
    tlsReportBuffer[kReportCapacity - 1] = '\0';
    return tlsReportBuffer;
}

inline std::size_t CurrentErrorReportSize() {
    ReportMeta meta{};
    return ReadActiveOrLatestMeta(meta) ? meta.reportSize : 0;
}

inline void SetErrorReportCallback(ErrorReportCallback callback) {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.errorReportCallback = callback;
}

inline void RegisterGlobals(void* globals, std::size_t count, const char* funcName) {
    ErrnoGuard errnoGuard;
    auto batch = DecodeGlobalsFromGuest(globals, count, funcName);
    if (batch.empty()) return;

    bool fits = false;
    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        fits = CheckBatchBudgetLocked(state, batch);
        if (fits) {
            for (auto& entry : batch) {
                const GlobalKey key{entry.beg, entry.size};
                const auto it = state.globalIndex.find(key);
                if (it != state.globalIndex.end()) {
                    auto& existing = state.globals[it->second];
                    ReplaceEntryMetadataLocked(state, existing, std::move(entry));
                    existing.hasPlain = true;
                } else {
                    entry.hasPlain = true;
                    state.retainedStringBytes += EntryStringBytes(entry);
                    state.globalIndex.emplace(key, state.globals.size());
                    state.globals.push_back(std::move(entry));
                }
            }
        }
    }
    if (!fits) {
        GuestFault_nid_no_patch(funcName);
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
        const GlobalKey key{raw.beg, raw.size};
        const auto it = state.globalIndex.find(key);
        if (it != state.globalIndex.end()) {
            auto& entry = state.globals[it->second];
            entry.hasPlain = false;
            if (!entry.hasPlain && entry.elfFlags.empty()) {
                EraseGlobalAtLocked(state, it->second);
            }
        }
    }
}

struct ElfRegisterUndo {
    GlobalKey key{};
    bool wasPresent = false;
    RegisteredGlobal previous{};
};

inline void RegisterElfGlobals(std::uintptr_t* flag, void* start, void* stop, const char* funcName) {
    ErrnoGuard errnoGuard;
    if (flag == nullptr) GuestFault_nid_no_patch(funcName);

    std::size_t count = 0;
    if (start != nullptr && stop != nullptr) {
        const auto startAddr = reinterpret_cast<std::uintptr_t>(start);
        const auto stopAddr = reinterpret_cast<std::uintptr_t>(stop);
        if (stopAddr < startAddr) GuestFault_nid_no_patch(funcName);
        const std::uintptr_t byteSpan = stopAddr - startAddr;
        if (byteSpan != 0 && (byteSpan % sizeof(AsanGlobal)) != 0) {
            GuestFault_nid_no_patch(funcName);
        }
        count = static_cast<std::size_t>(byteSpan / sizeof(AsanGlobal));
    }

    std::uintptr_t flagValue = 0;
    if (!GuestCopyIn_nid_no_patch(&flagValue, flag, sizeof(flagValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (flagValue != 0) return;

    if (start == nullptr || stop == nullptr) return;

    auto batch = DecodeGlobalsFromGuest(start, count, funcName);

    if (!GuestWritable_nid_no_patch(flag, sizeof(std::uintptr_t))) {
        GuestFault_nid_no_patch(funcName);
    }

    const auto flagAddr = reinterpret_cast<std::uintptr_t>(flag);
    std::vector<ElfRegisterUndo> undoLog;
    bool fits = true;
    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        fits = CheckBatchBudgetLocked(state, batch);
        if (fits) {
            undoLog.reserve(batch.size());
            for (auto& entry : batch) {
                const GlobalKey key{entry.beg, entry.size};
                const auto it = state.globalIndex.find(key);
                if (it != state.globalIndex.end()) {
                    auto& existing = state.globals[it->second];
                    undoLog.push_back(ElfRegisterUndo{key, true, existing});
                    ReplaceEntryMetadataLocked(state, existing, std::move(entry));
                    AddElfFlag(existing, flagAddr);
                } else {
                    undoLog.push_back(ElfRegisterUndo{key, false, {}});
                    entry.hasPlain = false;
                    entry.elfFlags.push_back(flagAddr);
                    state.retainedStringBytes += EntryStringBytes(entry);
                    state.globalIndex.emplace(key, state.globals.size());
                    state.globals.push_back(std::move(entry));
                }
            }
        }
    }
    if (!fits) {
        GuestFault_nid_no_patch(funcName);
    }

    const std::uintptr_t one = 1;
    if (!GuestCopyOut_nid_no_patch(flag, &one, sizeof(one))) {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        for (auto itUndo = undoLog.rbegin(); itUndo != undoLog.rend(); ++itUndo) {
            const auto it = state.globalIndex.find(itUndo->key);
            if (it == state.globalIndex.end()) continue;
            auto& entry = state.globals[it->second];
            if (!itUndo->wasPresent) {
                RemoveElfFlag(entry, flagAddr);
                if (!entry.hasPlain && entry.elfFlags.empty()) {
                    EraseGlobalAtLocked(state, it->second);
                }
            } else {
                RegisteredGlobal restoreMeta = itUndo->previous;
                ReplaceEntryMetadataLocked(state, entry, std::move(restoreMeta));
                if (!HasElfFlag(itUndo->previous, flagAddr)) {
                    RemoveElfFlag(entry, flagAddr);
                }
                if (!entry.hasPlain && entry.elfFlags.empty()) {
                    EraseGlobalAtLocked(state, it->second);
                }
            }
        }
        GuestFault_nid_no_patch(funcName);
    }
}

inline void UnregisterElfGlobals(std::uintptr_t* flag, void* start, void* stop, const char* funcName) {
    ErrnoGuard errnoGuard;
    if (flag == nullptr) GuestFault_nid_no_patch(funcName);

    std::size_t count = 0;
    if (start != nullptr && stop != nullptr) {
        const auto startAddr = reinterpret_cast<std::uintptr_t>(start);
        const auto stopAddr = reinterpret_cast<std::uintptr_t>(stop);
        if (stopAddr < startAddr) GuestFault_nid_no_patch(funcName);
        const std::uintptr_t byteSpan = stopAddr - startAddr;
        if (byteSpan != 0 && (byteSpan % sizeof(AsanGlobal)) != 0) {
            GuestFault_nid_no_patch(funcName);
        }
        count = static_cast<std::size_t>(byteSpan / sizeof(AsanGlobal));
    }

    std::uintptr_t flagValue = 0;
    if (!GuestCopyIn_nid_no_patch(&flagValue, flag, sizeof(flagValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (flagValue == 0) return;

    std::vector<AsanGlobal> rawGlobals;
    if (start != nullptr && stop != nullptr && count > 0) {
        if (count > kMaxGlobalsBatch || count > std::numeric_limits<std::size_t>::max() / sizeof(AsanGlobal)) {
            GuestFault_nid_no_patch(funcName);
        }
        rawGlobals.resize(count);
        if (!GuestCopyIn_nid_no_patch(rawGlobals.data(), start, count * sizeof(AsanGlobal))) {
            GuestFault_nid_no_patch(funcName);
        }
    }

    if (!GuestWritable_nid_no_patch(flag, sizeof(std::uintptr_t))) {
        GuestFault_nid_no_patch(funcName);
    }

    const auto flagAddr = reinterpret_cast<std::uintptr_t>(flag);
    std::vector<RegisteredGlobal> undoRemoved;
    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        std::unordered_set<GlobalKey, GlobalKeyHash> seenKeys;
        seenKeys.reserve(rawGlobals.size());
        for (const auto& raw : rawGlobals) {
            const GlobalKey key{raw.beg, raw.size};
            if (!seenKeys.insert(key).second) continue;
            const auto it = state.globalIndex.find(key);
            if (it == state.globalIndex.end()) continue;
            auto& entry = state.globals[it->second];
            if (!HasElfFlag(entry, flagAddr)) continue;
            undoRemoved.push_back(entry);
            RemoveElfFlag(entry, flagAddr);
            if (!entry.hasPlain && entry.elfFlags.empty()) {
                EraseGlobalAtLocked(state, it->second);
            }
        }
    }

    const std::uintptr_t zero = 0;
    if (!GuestCopyOut_nid_no_patch(flag, &zero, sizeof(zero))) {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        for (auto itUndo = undoRemoved.rbegin(); itUndo != undoRemoved.rend(); ++itUndo) {
            const GlobalKey key{itUndo->beg, itUndo->size};
            const auto it = state.globalIndex.find(key);
            if (it != state.globalIndex.end()) {
                AddElfFlag(state.globals[it->second], flagAddr);
            } else {
                RegisteredGlobal restored = *itUndo;
                restored.hasPlain = false;
                restored.elfFlags.clear();
                restored.elfFlags.push_back(flagAddr);
                state.retainedStringBytes += EntryStringBytes(restored);
                state.globalIndex.emplace(key, state.globals.size());
                state.globals.push_back(std::move(restored));
            }
        }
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

    const auto flagAddr = reinterpret_cast<std::uintptr_t>(flag);
    bool inserted = false;
    bool fits = true;
    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        if (state.registeredImageFlags.find(flagAddr) == state.registeredImageFlags.end()) {
            if (state.registeredImageFlags.size() >= kMaxRegisteredGlobals) {
                fits = false;
            } else {
                state.registeredImageFlags.insert(flagAddr);
                inserted = true;
            }
        }
    }
    if (!fits) {
        GuestFault_nid_no_patch(funcName);
    }

    const std::uintptr_t one = 1;
    if (!GuestCopyOut_nid_no_patch(flag, &one, sizeof(one))) {
        if (inserted) {
            State& state = GetState();
            std::lock_guard<std::mutex> lock(state.mutex);
            state.registeredImageFlags.erase(flagAddr);
        }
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

    const auto flagAddr = reinterpret_cast<std::uintptr_t>(flag);
    bool erased = false;
    {
        State& state = GetState();
        std::lock_guard<std::mutex> lock(state.mutex);
        erased = state.registeredImageFlags.erase(flagAddr) > 0;
    }

    const std::uintptr_t zero = 0;
    if (!GuestCopyOut_nid_no_patch(flag, &zero, sizeof(zero))) {
        if (erased) {
            State& state = GetState();
            std::lock_guard<std::mutex> lock(state.mutex);
            state.registeredImageFlags.insert(flagAddr);
        }
        GuestFault_nid_no_patch(funcName);
    }
}

inline void BeforeDynamicInit(const char* moduleName, const char* funcName) {
    ErrnoGuard errnoGuard;
    std::string moduleNameCopy;
    ReadOptionalGuestString(moduleName, moduleNameCopy, funcName);

    auto& stack = ThreadDynamicInitStack();
    if (stack.size() >= kMaxDynamicInitDepth) {
        GuestFault_nid_no_patch(funcName);
    }
    stack.push_back(DynamicInitFrame{std::move(moduleNameCopy)});
}

inline void AfterDynamicInit() {
    auto& stack = ThreadDynamicInitStack();
    if (!stack.empty()) {
        stack.pop_back();
    }
}

inline void HandleNoReturn() {
    ++threadNoReturnCount;
    ThreadDynamicInitStack().clear();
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
