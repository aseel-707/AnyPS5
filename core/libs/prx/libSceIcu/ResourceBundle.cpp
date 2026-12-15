// © 2016 and later: Unicode, Inc. and others.
// License & terms of use: http://www.unicode.org/copyright.html
/*
******************************************************************************
* Copyright (C) 1997-2016, International Business Machines Corporation and
* others. All Rights Reserved.
******************************************************************************
*/
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/uresbund.cpp

#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/ResourceBundleRegistry.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "unicode/uloc.h"
#include "unicode/ures.h"
#include "uinvchar.h"
#include "uresimp.h"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

constexpr auto& IcuUresClose = ures_close;
constexpr auto& IcuUresInitStackObject = ures_initStackObject;

struct BundleRegistryEntry {
    bool isStackObject = false;
    bool initialized = false;
    bool closing = false;
    bool reserved = false;
    bool placeholder = false;
    bool resPathIsHeap = false;
    std::uint64_t generation = 0;
    std::uint32_t magic1 = 0;
    std::uint32_t magic2 = 0;
    const char* key = nullptr;
    UResourceDataEntry* data = nullptr;
    char* version = nullptr;
    UResourceDataEntry* validLocaleDataEntry = nullptr;
    char* resPath = nullptr;
    std::int32_t resPathLen = 0;
    Resource res = 0;
    UBool hasFallback = 0;
    UBool isTopLevel = 0;
    std::int32_t size = 0;
    std::shared_ptr<std::string> ownedKey;
};

void PopulateBundleRegistryEntry(
    BundleRegistryEntry& entry,
    const UResourceBundle& state,
    bool isStackObject,
    bool isInitialized,
    bool resPathIsHeap) {
    entry.isStackObject = isStackObject;
    entry.initialized = isInitialized && state.fData != nullptr;
    entry.magic1 = state.fMagic1;
    entry.magic2 = state.fMagic2;
    entry.key = state.fKey;
    entry.data = state.fData;
    entry.version = state.fVersion;
    entry.validLocaleDataEntry = state.fValidLocaleDataEntry;
    entry.resPath = state.fResPath;
    entry.resPathLen = state.fResPathLen;
    entry.res = state.fRes;
    entry.hasFallback = state.fHasFallback;
    entry.isTopLevel = state.fIsTopLevel;
    entry.size = state.fSize;
    entry.resPathIsHeap = resPathIsHeap;
}

std::mutex BundleRegistryMutex;
std::unordered_map<const UResourceBundle*, BundleRegistryEntry> BundleRegistry;
std::uint64_t NextBundleGeneration = 1;
std::mutex AppDataPackageMutex;
std::unordered_set<std::string> RegisteredAppDataPackages;

std::string_view ExtractPackageBasename(std::string_view packageName) {
    const std::size_t slash = packageName.find_last_of("/\\");
    return slash == std::string_view::npos ? packageName : packageName.substr(slash + 1u);
}

constexpr std::size_t Icu68ResourceBundleSize = 200;
constexpr std::size_t Icu68ResourceDataEntryOffset = 8;
constexpr std::size_t Icu68ResourceOffset = 172;
constexpr std::uint32_t IntegerType = 7;
constexpr std::uint32_t TypeShift = 28;
constexpr std::uint32_t ValueMask = 0x0fffffff;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t ResourceTypeMismatch = 17;

bool CopyIn(void* destination, const void* source, std::size_t bytes, int savedErrno, const char* caller) {
    const bool copied = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!copied) NotImplemented_nid_no_patch(caller);
    return copied;
}

void CopyOut(void* destination, const void* source, std::size_t bytes, int savedErrno, const char* caller) {
    const bool copied = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!copied) NotImplemented_nid_no_patch(caller);
}

bool IsSafeIcuTreeName(std::string_view tree) {
    if (tree.empty() || tree == "." || tree == "..") return false;
    for (const char ch : tree) {
        if (ch == '/' || ch == '\\' || ch == ':') return false;
    }
    return true;
}

constexpr std::int32_t MaxNativeBundleAliasLength = 99;
constexpr std::size_t MaxBundleAliasDepth = 16;

bool IsSafeResourceItemName(std::string_view name) {
    if (name.empty()) return true;
    if (name == "." || name == "..") return false;
    for (const char ch : name) {
        if (ch == '/' || ch == '\\' || ch == ':') return false;
    }
    return true;
}

bool ExtractBaseLocaleName(const char* locale, std::string& baseOut) {
    baseOut.clear();
    if (!locale) return true;
    std::string buffer(static_cast<std::size_t>(ULOC_FULLNAME_CAPACITY), '\0');
    UErrorCode err = U_ZERO_ERROR;
    std::int32_t needed = uloc_getBaseName(locale, buffer.data(), static_cast<std::int32_t>(buffer.size()), &err);
    if (err == U_BUFFER_OVERFLOW_ERROR || err == U_STRING_NOT_TERMINATED_WARNING) {
        if (needed < 0) return false;
        buffer.assign(static_cast<std::size_t>(needed) + 1u, '\0');
        err = U_ZERO_ERROR;
        needed = uloc_getBaseName(locale, buffer.data(), static_cast<std::int32_t>(buffer.size()), &err);
    }
    if (U_FAILURE(err) || needed < 0) return false;
    buffer.resize(static_cast<std::size_t>(needed));
    baseOut = std::move(buffer);
    return true;
}

bool ChopLocaleSegment(std::string& name) {
    if (name.empty() || name == "root") return false;
    const std::size_t pos = name.find_last_of('_');
    if (pos == std::string::npos) return false;
    name.erase(pos);
    return true;
}

enum class BuiltinPackageKind {
    NotBuiltin,
    Valid,
    Invalid,
};

BuiltinPackageKind ClassifyBuiltinIcuPackage(std::string_view package) {
    constexpr std::string_view icuAlias = "ICUDATA";
    constexpr std::string_view icuName = U_ICUDATA_NAME;
    if (package == icuAlias || package == icuName) return BuiltinPackageKind::Valid;
    if (package.size() > icuAlias.size() &&
        package.starts_with(icuAlias) &&
        package[icuAlias.size()] == U_TREE_SEPARATOR) {
        return IsSafeIcuTreeName(package.substr(icuAlias.size() + 1u))
            ? BuiltinPackageKind::Valid
            : BuiltinPackageKind::Invalid;
    }
    if (package.size() > icuName.size() &&
        package.starts_with(icuName) &&
        package[icuName.size()] == U_TREE_SEPARATOR) {
        return IsSafeIcuTreeName(package.substr(icuName.size() + 1u))
            ? BuiltinPackageKind::Valid
            : BuiltinPackageKind::Invalid;
    }
    return BuiltinPackageKind::NotBuiltin;
}

bool EscapesGuestRoot(std::string_view rawPath, bool& failedToQuery) {
    failedToQuery = false;
    std::size_t depth = 0;
    const bool isAbsolute = !rawPath.empty() && (rawPath[0] == '/' || rawPath[0] == '\\');
    if (!isAbsolute) {
        std::filesystem::path cwdHost;
        std::filesystem::path rootHost;
        if (ResolvePathInDirectoryError_nid_no_patch(nullptr, ".", cwdHost) != 0 ||
            ResolvePathInDirectoryError_nid_no_patch(nullptr, "/", rootHost) != 0) {
            failedToQuery = true;
            return true;
        }
        const std::filesystem::path rel = cwdHost.lexically_relative(rootHost);
        if (!rel.empty()) {
            bool first = true;
            for (const auto& part : rel) {
                if (first && part == "..") {
                    depth = 0;
                    break;
                }
                first = false;
                if (part != "." && !part.empty()) ++depth;
            }
        }
    }
    std::size_t pos = 0;
    while (pos < rawPath.size()) {
        while (pos < rawPath.size() && (rawPath[pos] == '/' || rawPath[pos] == '\\')) ++pos;
        const std::size_t start = pos;
        while (pos < rawPath.size() && rawPath[pos] != '/' && rawPath[pos] != '\\') ++pos;
        const std::string_view part = rawPath.substr(start, pos - start);
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (depth == 0) return true;
            --depth;
        } else {
            ++depth;
        }
    }
    return false;
}

}

#undef ures_close

#include "prx/libSceIcu/RecoveredSignatures.hpp"

namespace Icu {

void RegisterAppDataPackage(const std::string& packageName) {
    const std::string_view base = ExtractPackageBasename(packageName);
    if (base.empty()) return;
    const std::lock_guard lock(AppDataPackageMutex);
    RegisteredAppDataPackages.emplace(base);
}

bool IsRegisteredAppDataPackage(std::string_view packageName) {
    if (packageName.empty()) return false;
    const std::lock_guard lock(AppDataPackageMutex);
    return RegisteredAppDataPackages.find(std::string(packageName)) != RegisteredAppDataPackages.end();
}

const char* ResolveResourcePackagePath(
    const char* packageName,
    const std::string& guestPackage,
    std::string& resolvedPackage,
    UErrorCode& status) {
    if (!packageName) return nullptr;
    const BuiltinPackageKind builtinKind = ClassifyBuiltinIcuPackage(guestPackage);
    if (builtinKind == BuiltinPackageKind::Valid) {
        resolvedPackage = guestPackage;
        return resolvedPackage.c_str();
    }
    if (builtinKind == BuiltinPackageKind::Invalid) {
        status = U_FILE_ACCESS_ERROR;
        return nullptr;
    }
    if (guestPackage.find_first_of("/\\") == std::string::npos && IsRegisteredAppDataPackage(guestPackage)) {
        if (guestPackage.find(U_TREE_SEPARATOR) == std::string::npos) {
            resolvedPackage = guestPackage;
            return resolvedPackage.c_str();
        }
        std::filesystem::path rootHost;
        if (ResolvePathInDirectoryError_nid_no_patch(nullptr, "/", rootHost) != 0) {
            status = U_FILE_ACCESS_ERROR;
            return nullptr;
        }
        resolvedPackage = (rootHost / guestPackage).string();
        return resolvedPackage.c_str();
    }
    const std::size_t treeSep = guestPackage.find(U_TREE_SEPARATOR);
    if (treeSep != std::string::npos) {
        const std::string_view pkgPart(guestPackage.data(), treeSep);
        if (pkgPart.find_first_of("/\\") == std::string_view::npos && IsRegisteredAppDataPackage(pkgPart)) {
            const std::string_view treePart = std::string_view(guestPackage).substr(treeSep + 1u);
            if (!IsSafeIcuTreeName(treePart)) {
                status = U_FILE_ACCESS_ERROR;
                return nullptr;
            }
            resolvedPackage = guestPackage;
            return resolvedPackage.c_str();
        }
    }
    bool queryFailed = false;
    if (EscapesGuestRoot(guestPackage, queryFailed) || queryFailed) {
        status = U_FILE_ACCESS_ERROR;
        return nullptr;
    }
    std::filesystem::path hostPath;
    if (ResolvePathInDirectoryError_nid_no_patch(nullptr, guestPackage.c_str(), hostPath) != 0) {
        status = U_FILE_ACCESS_ERROR;
        return nullptr;
    }
    resolvedPackage = hostPath.string();
    return resolvedPackage.c_str();
}

const char* ResolveResourceLocaleName(
    const char* locale,
    const std::string& guestLocale,
    bool isDirect,
    std::string& validatedBaseLocale,
    UErrorCode& status) {
    validatedBaseLocale.clear();
    if (U_FAILURE(status)) return nullptr;
    const char* effectiveLocale = locale ? guestLocale.c_str() : DefaultLocaleName();
    if (!effectiveLocale) return nullptr;
    if (isDirect) {
        if (!IsSafeResourceItemName(effectiveLocale)) {
            status = U_FILE_ACCESS_ERROR;
            return nullptr;
        }
        validatedBaseLocale = effectiveLocale;
        return effectiveLocale;
    }
    const std::string_view rawView(effectiveLocale);
    const std::size_t atPos = rawView.find('@');
    const std::string_view rawBase = atPos == std::string_view::npos ? rawView : rawView.substr(0u, atPos);
    if (!IsSafeResourceItemName(rawBase)) {
        status = U_FILE_ACCESS_ERROR;
        return nullptr;
    }
    if (!ExtractBaseLocaleName(effectiveLocale, validatedBaseLocale)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        return nullptr;
    }
    if (!IsSafeResourceItemName(validatedBaseLocale)) {
        status = U_FILE_ACCESS_ERROR;
        return nullptr;
    }
    return effectiveLocale;
}

bool ValidateResourceBundleOpenChain(
    const char* effectivePackage,
    const char* validatedBaseLocale,
    bool isDirect,
    bool allowDefaultFallback,
    UErrorCode& status) {
    if (U_FAILURE(status)) return false;
    std::vector<std::string> pending;
    std::unordered_set<std::string> visited;

    auto enqueueParents = [&pending](const std::string& item) {
        std::string cur = item;
        while (ChopLocaleSegment(cur)) {
            if (cur.empty()) {
                pending.emplace_back("und");
                break;
            }
            pending.push_back(cur);
        }
        if (item != "root") {
            pending.emplace_back("root");
        }
    };

    const std::string startName =
        (validatedBaseLocale && *validatedBaseLocale != '\0') ? std::string(validatedBaseLocale) : std::string("root");
    pending.push_back(startName);
    if (!isDirect) {
        enqueueParents(startName);
        if (allowDefaultFallback) {
            std::string defaultBase;
            const char* defaultLoc = DefaultLocaleName();
            if (defaultLoc && ExtractBaseLocaleName(defaultLoc, defaultBase)) {
                const std::string defaultName = defaultBase.empty() ? std::string("root") : defaultBase;
                pending.push_back(defaultName);
                enqueueParents(defaultName);
            }
        }
    }

    while (!pending.empty()) {
        std::string current = std::move(pending.back());
        pending.pop_back();
        if (visited.find(current) != visited.end()) continue;

        std::unordered_set<std::string> aliasChain;
        std::size_t aliasDepth = 0;
        while (true) {
            if (!IsSafeResourceItemName(current)) {
                status = U_FILE_ACCESS_ERROR;
                return false;
            }
            if (!aliasChain.insert(current).second) {
                status = U_TOO_MANY_ALIASES_ERROR;
                return false;
            }
            if (visited.find(current) != visited.end()) break;
            visited.insert(current);
            if (!isDirect) {
                enqueueParents(current);
            }

            ResourceData resData{};
            UErrorCode loadStatus = U_ZERO_ERROR;
            res_load(&resData, effectivePackage, current.c_str(), &loadStatus);
            struct ResUnloadGuard {
                ResourceData* data;
                ~ResUnloadGuard() {
                    if (data) res_unload(data);
                }
            } unloadGuard{&resData};
            if (U_FAILURE(loadStatus)) {
                break;
            }
            if (isDirect && !resData.noFallback && current != "root") {
                enqueueParents(current);
            }

            ResourceData poolData{};
            ResUnloadGuard poolUnloadGuard{nullptr};
            if (resData.usesPoolBundle) {
                if (visited.find("pool") == visited.end()) {
                    pending.emplace_back("pool");
                }
                UErrorCode poolStatus = U_ZERO_ERROR;
                res_load(&poolData, effectivePackage, "pool", &poolStatus);
                poolUnloadGuard.data = &poolData;
                if (U_FAILURE(poolStatus) || !poolData.isPoolBundle || !poolData.pRoot || !resData.pRoot) {
                    break;
                }
                const std::int32_t* poolIndexes = poolData.pRoot + 1;
                if (resData.pRoot[1 + URES_INDEX_POOL_CHECKSUM] != poolIndexes[URES_INDEX_POOL_CHECKSUM]) {
                    break;
                }
                resData.poolBundleKeys =
                    reinterpret_cast<const char*>(poolIndexes + (poolIndexes[URES_INDEX_LENGTH] & 0xff));
                resData.poolBundleStrings = poolData.p16BitUnits;
            }

            const Resource aliasRes = res_getResource(&resData, "%%ALIAS");
            if (aliasRes == RES_BOGUS) {
                break;
            }
            std::int32_t aliasLen = 0;
            const char16_t* alias = res_getStringNoTrace(&resData, aliasRes, &aliasLen);
            if (!alias || aliasLen <= 0) {
                break;
            }
            if (aliasLen > MaxNativeBundleAliasLength) {
                status = U_INVALID_FORMAT_ERROR;
                return false;
            }
            std::string aliasName(static_cast<std::size_t>(aliasLen), '\0');
            for (std::int32_t i = 0; i < aliasLen; ++i) {
                const char16_t ch = alias[i];
                if (ch == 0 || ch > 0x7f) {
                    status = U_INVALID_FORMAT_ERROR;
                    return false;
                }
                aliasName[static_cast<std::size_t>(i)] = static_cast<char>(ch);
            }
            if (!uprv_isInvariantUString(alias, aliasLen)) {
                status = U_INVALID_FORMAT_ERROR;
                return false;
            }
            if (!IsSafeResourceItemName(aliasName)) {
                status = U_FILE_ACCESS_ERROR;
                return false;
            }
            ++aliasDepth;
            if (aliasDepth > MaxBundleAliasDepth) {
                status = U_TOO_MANY_ALIASES_ERROR;
                return false;
            }
            current = std::move(aliasName);
        }
    }
    return true;
}

static bool IsExistingHeapBundle(const UResourceBundle* bundle) {
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    return it != BundleRegistry.end() && !it->second.placeholder && !it->second.isStackObject;
}

void StagedFillInBundle::ReleaseReservation() noexcept {
    if (!reserved_ || !guest_) return;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(guest_);
    if (it != BundleRegistry.end() && it->second.generation == expectedGeneration_) {
        if (it->second.placeholder) {
            BundleRegistry.erase(it);
        } else {
            it->second.reserved = false;
        }
    }
    reserved_ = false;
}

StagedFillInBundle::~StagedFillInBundle() {
    ReleaseReservation();
}

StagedFillInBundle::StagedFillInBundle(UResourceBundle* guestFillIn, const char* caller) : guest_(guestFillIn) {
    if (!guest_) return;
    struct CtorRollbackGuard {
        StagedFillInBundle* self;
        bool committed = false;
        ~CtorRollbackGuard() {
            if (!committed) self->ReleaseReservation();
        }
    } rollbackGuard{this};

    bool foundRegistered = false;
    BundleRegistryEntry expectedEntry{};
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(guest_);
        if (it != BundleRegistry.end()) {
            if (it->second.closing || it->second.reserved || it->second.placeholder) {
                throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
            }
            it->second.reserved = true;
            reserved_ = true;
            wasRegistered_ = true;
            isStack_ = it->second.isStackObject;
            expectedGeneration_ = it->second.generation;
            expectedEntry = it->second;
            foundRegistered = true;
        }
    }
    if (foundRegistered && !isStack_) {
        heapFillWrite_.emplace(guest_, sizeof(UResourceBundle));
        before_ = *guest_;
        rollbackGuard.committed = true;
        return;
    }
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&before_, guest_, sizeof(before_));
    errno = savedErrno;
    if (!copied) {
        throw std::invalid_argument(std::string(caller) + ": unreadable resource bundle");
    }
    if (foundRegistered) {
        const bool isFreshZeroedStack =
            before_.fData == nullptr &&
            before_.fMagic1 == 0 &&
            before_.fMagic2 == 0 &&
            before_.fVersion == nullptr &&
            before_.fResPath == nullptr;
        if (!isFreshZeroedStack &&
            (before_.fData != expectedEntry.data ||
             before_.fMagic1 != expectedEntry.magic1 ||
             before_.fMagic2 != expectedEntry.magic2 ||
             before_.fVersion != expectedEntry.version ||
             before_.fResPath != expectedEntry.resPath)) {
            throw std::runtime_error(std::string(caller) + ": corrupted resource bundle handle");
        }
    } else {
        if (before_.fData != nullptr || before_.fVersion != nullptr || before_.fResPath != nullptr) {
            throw std::runtime_error(std::string(caller) + ": corrupted resource bundle handle");
        }
        const std::lock_guard lock(BundleRegistryMutex);
        if (BundleRegistry.find(guest_) != BundleRegistry.end()) {
            throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
        }
        BundleRegistryEntry placeholder{};
        placeholder.isStackObject = true;
        placeholder.initialized = false;
        placeholder.closing = false;
        placeholder.reserved = true;
        placeholder.placeholder = true;
        placeholder.generation = NextBundleGeneration++;
        expectedGeneration_ = placeholder.generation;
        BundleRegistry.emplace(guest_, std::move(placeholder));
        reserved_ = true;
        wasRegistered_ = false;
        isStack_ = true;
    }
    staged_ = before_;
    const auto* guestInline = reinterpret_cast<const char*>(guest_) + offsetof(UResourceBundle, fResBuf);
    if (staged_.fResPath == guestInline) {
        if (staged_.fResPathLen < 0 ||
            static_cast<std::size_t>(staged_.fResPathLen) >= sizeof(staged_.fResBuf)) {
            throw std::runtime_error(std::string(caller) + ": corrupted resource bundle handle");
        }
        const auto expectedLen = static_cast<std::size_t>(staged_.fResPathLen);
        const void* nul = std::memchr(staged_.fResBuf, '\0', expectedLen + 1u);
        if (nul != staged_.fResBuf + expectedLen) {
            throw std::runtime_error(std::string(caller) + ": corrupted resource bundle handle");
        }
        staged_.fResPath = staged_.fResBuf;
    }
    before_ = staged_;
    rollbackGuard.committed = true;
}

UResourceBundle* StagedFillInBundle::Target() {
    if (!guest_) return nullptr;
    return isStack_ ? &staged_ : guest_;
}

const UResourceBundle* StagedFillInBundle::SourceArg(const UResourceBundle* source) {
    if (guest_ && isStack_ && source == guest_) return &staged_;
    return source;
}

UResourceBundle* StagedFillInBundle::MutableSourceArg(UResourceBundle* source) {
    if (guest_ && isStack_ && source == guest_) return &staged_;
    return source;
}

bool StagedFillInBundle::MatchesTarget(const UResourceBundle* result) const {
    if (!guest_) return false;
    return result == (isStack_ ? &staged_ : guest_);
}

void StagedFillInBundle::CommitSuccess(
    const UResourceBundle* source,
    const SourceBundleState& sourceState,
    const char* caller,
    std::shared_ptr<std::string> overrideKey,
    std::size_t overrideKeyOffset) {
    if (!guest_) return;
    UResourceBundle& state = isStack_ ? staged_ : *guest_;
    if (guest_ != source && sourceState.version && state.fVersion == sourceState.version) {
        state.fVersion = nullptr;
    }
    bool resPathIsHeap = false;
    if (isStack_) {
        resPathIsHeap = state.fResPath != nullptr && state.fResPath != state.fResBuf;
        if (state.fResPath == state.fResBuf) {
            state.fResPath = reinterpret_cast<char*>(guest_) + offsetof(UResourceBundle, fResBuf);
        }
    } else {
        const auto* inlineBuf = reinterpret_cast<const char*>(guest_) + offsetof(UResourceBundle, fResBuf);
        resPathIsHeap = state.fResPath != nullptr && state.fResPath != inlineBuf;
    }
    std::shared_ptr<std::string> finalOwnedKey;
    if (overrideKey) {
        state.fKey = overrideKey->c_str() + overrideKeyOffset;
        finalOwnedKey = std::move(overrideKey);
    } else if (sourceState.ownedKey && state.fKey) {
        const auto keyAddr = reinterpret_cast<std::uintptr_t>(state.fKey);
        const auto ownedStart = reinterpret_cast<std::uintptr_t>(sourceState.ownedKey->data());
        const auto ownedEnd = ownedStart + sourceState.ownedKey->size();
        if (keyAddr >= ownedStart && keyAddr <= ownedEnd) {
            finalOwnedKey = sourceState.ownedKey;
        }
    }
    BundleRegistryEntry entry{};
    PopulateBundleRegistryEntry(entry, state, isStack_, true, resPathIsHeap);
    entry.ownedKey = std::move(finalOwnedKey);
    const std::lock_guard lock(BundleRegistryMutex);
    const auto existing = BundleRegistry.find(guest_);
    if (existing == BundleRegistry.end() ||
        !existing->second.reserved ||
        existing->second.closing ||
        existing->second.generation != expectedGeneration_ ||
        existing->second.isStackObject != isStack_) {
        throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
    }
    if (isStack_) {
        const int savedErrno = errno;
        const bool wrote = GuestCopyOut_nid_no_patch(guest_, &state, sizeof(state));
        errno = savedErrno;
        if (!wrote) {
            throw std::invalid_argument(std::string(caller) + ": unwritable resource bundle");
        }
    }
    entry.isStackObject = existing->second.isStackObject;
    entry.generation = existing->second.generation;
    entry.reserved = false;
    entry.placeholder = false;
    existing->second = std::move(entry);
    reserved_ = false;
}

void StagedFillInBundle::CommitFailure(
    const UResourceBundle* source,
    const SourceBundleState& sourceState,
    const char* caller) {
    if (!guest_) return;
    UResourceBundle& state = isStack_ ? staged_ : *guest_;
    if (std::memcmp(&state, &before_, sizeof(UResourceBundle)) == 0) {
        ReleaseReservation();
        return;
    }
    if (guest_ != source && sourceState.version && state.fVersion == sourceState.version) {
        state.fVersion = nullptr;
    }
    bool resPathIsHeap = false;
    if (isStack_) {
        resPathIsHeap = state.fResPath != nullptr && state.fResPath != state.fResBuf;
        if (state.fResPath == state.fResBuf) {
            state.fResPath = reinterpret_cast<char*>(guest_) + offsetof(UResourceBundle, fResBuf);
        }
    } else {
        const auto* inlineBuf = reinterpret_cast<const char*>(guest_) + offsetof(UResourceBundle, fResBuf);
        resPathIsHeap = state.fResPath != nullptr && state.fResPath != inlineBuf;
    }
    const std::lock_guard lock(BundleRegistryMutex);
    auto it = BundleRegistry.find(guest_);
    if (it == BundleRegistry.end() ||
        !it->second.reserved ||
        it->second.closing ||
        it->second.generation != expectedGeneration_ ||
        it->second.isStackObject != isStack_) {
        throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
    }
    if (isStack_) {
        const int savedErrno = errno;
        const bool wrote = GuestCopyOut_nid_no_patch(guest_, &state, sizeof(state));
        errno = savedErrno;
        if (!wrote) {
            throw std::invalid_argument(std::string(caller) + ": unwritable resource bundle");
        }
    }
    if (!wasRegistered_ && !state.fData) {
        BundleRegistry.erase(it);
        reserved_ = false;
        return;
    }
    PopulateBundleRegistryEntry(it->second, state, it->second.isStackObject, true, resPathIsHeap);
    it->second.reserved = false;
    it->second.placeholder = false;
    if (sourceState.ownedKey && state.fKey) {
        const auto keyAddr = reinterpret_cast<std::uintptr_t>(state.fKey);
        const auto ownedStart = reinterpret_cast<std::uintptr_t>(sourceState.ownedKey->data());
        const auto ownedEnd = ownedStart + sourceState.ownedKey->size();
        if (keyAddr >= ownedStart && keyAddr <= ownedEnd) {
            it->second.ownedKey = sourceState.ownedKey;
        }
    }
    reserved_ = false;
}

void RegisterResourceBundleHandle(UResourceBundle* bundle, bool isStackObject, bool isInitialized) {
    if (!bundle) return;
    const bool effectiveIsStack = isStackObject && !IsExistingHeapBundle(bundle);
    UResourceBundle snapshot{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&snapshot, bundle, sizeof(snapshot));
    errno = savedErrno;
    if (!copied) {
        if (effectiveIsStack) throw std::invalid_argument("RegisterResourceBundleHandle: unreadable stack resource bundle");
        std::memcpy(&snapshot, bundle, sizeof(snapshot));
    }
    const auto* inlineBuf = reinterpret_cast<const char*>(bundle) + offsetof(UResourceBundle, fResBuf);
    BundleRegistryEntry entry{};
    PopulateBundleRegistryEntry(
        entry,
        snapshot,
        effectiveIsStack,
        isInitialized,
        snapshot.fResPath != nullptr && snapshot.fResPath != inlineBuf);
    const std::lock_guard lock(BundleRegistryMutex);
    const auto existing = BundleRegistry.find(bundle);
    if (existing != BundleRegistry.end()) {
        if (existing->second.closing || existing->second.reserved) {
            throw std::runtime_error("RegisterResourceBundleHandle: resource bundle handle is busy or closing");
        }
        if (!existing->second.isStackObject) {
            entry.isStackObject = false;
        }
    }
    entry.generation = NextBundleGeneration++;
    BundleRegistry[bundle] = std::move(entry);
}

void RegisterResourceBundleHandleWithKey(
    UResourceBundle* bundle, bool isStackObject, std::string ownedKey, std::size_t keyOffset) {
    if (!bundle) return;
    const bool effectiveIsStack = isStackObject && !IsExistingHeapBundle(bundle);
    auto keyStorage = std::make_shared<std::string>(std::move(ownedKey));
    const char* keyPtr = keyStorage->c_str() + keyOffset;
    if (effectiveIsStack) {
        const int savedErrno = errno;
        const bool wrote = GuestCopyOut_nid_no_patch(
            reinterpret_cast<std::uint8_t*>(bundle) + offsetof(UResourceBundle, fKey), &keyPtr, sizeof(keyPtr));
        errno = savedErrno;
        if (!wrote) throw std::invalid_argument("RegisterResourceBundleHandleWithKey: unwritable resource bundle");
    } else {
        bundle->fKey = keyPtr;
    }
    RegisterResourceBundleHandle(bundle, effectiveIsStack, true);
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    if (it != BundleRegistry.end() && !it->second.closing) {
        it->second.ownedKey = std::move(keyStorage);
    }
}

SourceBundleState CaptureSourceBundleState(const UResourceBundle* source) {
    SourceBundleState state{};
    if (!source) return state;
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(source);
        if (it != BundleRegistry.end() && !it->second.closing) {
            state.version = it->second.version;
            state.ownedKey = it->second.ownedKey;
        }
    }
    if (!state.version) {
        UResourceBundle snapshot{};
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&snapshot, source, sizeof(snapshot));
        errno = savedErrno;
        if (copied) {
            state.version = snapshot.fVersion;
        }
    }
    return state;
}

void DetachSharedResourceBundleVersion(
    UResourceBundle* result, bool isStackObject, const UResourceBundle* source, const char* sourceVersion) {
    if (!result || result == source || !sourceVersion) return;
    const bool effectiveIsStack = isStackObject && !IsExistingHeapBundle(result);
    char* resultVersion = nullptr;
    if (effectiveIsStack) {
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(
            &resultVersion,
            reinterpret_cast<const std::uint8_t*>(result) + offsetof(UResourceBundle, fVersion),
            sizeof(resultVersion));
        errno = savedErrno;
        if (!copied) return;
    } else {
        resultVersion = result->fVersion;
    }
    if (resultVersion != sourceVersion) return;
    char* nullVersion = nullptr;
    if (effectiveIsStack) {
        const int savedErrno = errno;
        const bool wrote = GuestCopyOut_nid_no_patch(
            reinterpret_cast<std::uint8_t*>(result) + offsetof(UResourceBundle, fVersion),
            &nullVersion,
            sizeof(nullVersion));
        errno = savedErrno;
        if (!wrote) throw std::invalid_argument("DetachSharedResourceBundleVersion: unwritable resource bundle");
    } else {
        result->fVersion = nullptr;
    }
}

void FinalizeDerivedResourceBundle(
    UResourceBundle* result, bool isStackObject, const UResourceBundle* source, const SourceBundleState& sourceState) {
    if (!result) return;
    DetachSharedResourceBundleVersion(result, isStackObject, source, sourceState.version);
    RegisterResourceBundleHandle(result, isStackObject, true);
    if (!sourceState.ownedKey) return;
    const bool effectiveIsStack = isStackObject && !IsExistingHeapBundle(result);
    const char* resultKey = nullptr;
    if (effectiveIsStack) {
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(
            &resultKey,
            reinterpret_cast<const std::uint8_t*>(result) + offsetof(UResourceBundle, fKey),
            sizeof(resultKey));
        errno = savedErrno;
        if (!copied) return;
    } else {
        resultKey = result->fKey;
    }
    if (!resultKey) return;
    const auto keyAddr = reinterpret_cast<std::uintptr_t>(resultKey);
    const auto ownedStart = reinterpret_cast<std::uintptr_t>(sourceState.ownedKey->data());
    const auto ownedEnd = ownedStart + sourceState.ownedKey->size();
    if (keyAddr >= ownedStart && keyAddr <= ownedEnd) {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(result);
        if (it != BundleRegistry.end()) {
            it->second.ownedKey = sourceState.ownedKey;
        }
    }
}

bool ValidateResourceBundleVersionBeforeGet(const UResourceBundle* bundle, const char* caller) {
    if (!bundle) return false;
    char* registeredVersion = nullptr;
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(bundle);
        if (it == BundleRegistry.end()) return false;
        if (it->second.closing || it->second.reserved || it->second.placeholder) {
            throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
        }
        registeredVersion = it->second.version;
    }
    UResourceBundle snapshot{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&snapshot, bundle, sizeof(snapshot));
    errno = savedErrno;
    if (!copied) {
        throw std::invalid_argument(std::string(caller) + ": unreadable resource bundle");
    }
    if (snapshot.fVersion != registeredVersion) {
        throw std::runtime_error(std::string(caller) + ": corrupted resource bundle handle");
    }
    return registeredVersion == nullptr;
}

void RefreshResourceBundleVersion(const UResourceBundle* bundle) {
    if (!bundle) return;
    UResourceBundle snapshot{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&snapshot, bundle, sizeof(snapshot));
    errno = savedErrno;
    if (!copied) return;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    if (it != BundleRegistry.end() && !it->second.closing && !it->second.placeholder && it->second.version == nullptr) {
        it->second.version = snapshot.fVersion;
    }
}

bool IsRegisteredResourceBundleHandle(const UResourceBundle* bundle) {
    if (!bundle) return false;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    return it != BundleRegistry.end() && !it->second.closing && !it->second.placeholder;
}

bool IsInitializedResourceBundleHandle(const UResourceBundle* bundle) {
    if (!bundle) return false;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    return it != BundleRegistry.end() && !it->second.closing && !it->second.placeholder && it->second.initialized;
}

bool SnapshotValidatedResourceBundle(
    const UResourceBundle* bundle, UResourceBundle& snapshot, bool& isInitialized, const char* caller) {
    isInitialized = false;
    if (!bundle) return false;
    BundleRegistryEntry entry{};
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(bundle);
        if (it == BundleRegistry.end() || it->second.closing || it->second.reserved || it->second.placeholder) return false;
        entry = it->second;
    }
    isInitialized = entry.initialized;
    if (!isInitialized) return true;
    if (entry.isStackObject) {
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&snapshot, bundle, sizeof(snapshot));
        errno = savedErrno;
        if (!copied) GuestFault_nid_no_patch(caller);
    } else {
        snapshot = *bundle;
    }
    if (snapshot.fKey != entry.key ||
        snapshot.fData != entry.data ||
        snapshot.fVersion != entry.version ||
        snapshot.fValidLocaleDataEntry != entry.validLocaleDataEntry ||
        snapshot.fResPath != entry.resPath ||
        snapshot.fResPathLen != entry.resPathLen ||
        snapshot.fRes != entry.res ||
        snapshot.fHasFallback != entry.hasFallback ||
        snapshot.fIsTopLevel != entry.isTopLevel ||
        snapshot.fMagic1 != entry.magic1 ||
        snapshot.fMagic2 != entry.magic2 ||
        snapshot.fSize != entry.size) {
        GuestFault_nid_no_patch(caller);
    }
    const auto* inlineBuf = reinterpret_cast<const char*>(bundle) + offsetof(UResourceBundle, fResBuf);
    if (snapshot.fResPath == inlineBuf) {
        if (snapshot.fResPathLen < 0 ||
            static_cast<std::size_t>(snapshot.fResPathLen) >= sizeof(snapshot.fResBuf)) {
            GuestFault_nid_no_patch(caller);
        }
        const auto expectedLen = static_cast<std::size_t>(snapshot.fResPathLen);
        const void* nul = std::memchr(snapshot.fResBuf, '\0', expectedLen + 1u);
        if (nul != snapshot.fResBuf + expectedLen) {
            GuestFault_nid_no_patch(caller);
        }
        snapshot.fResPath = snapshot.fResBuf;
    }
    return true;
}

void CloseNativeResourceBundle(UResourceBundle* bundle) {
    if (bundle) IcuUresClose(bundle);
}

}

extern "C" {

void APS5_VABI ures_close(UResourceBundle* resB) {
    if (!resB) {
        return;
    }
    BundleRegistryEntry entry{};
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(resB);
        if (it == BundleRegistry.end() || it->second.closing || it->second.reserved || it->second.placeholder) {
            throw std::runtime_error(std::string(__func__) + ": unknown resource bundle handle");
        }
        it->second.closing = true;
        entry = it->second;
    }
    struct CloseRollbackGuard {
        const UResourceBundle* handle;
        bool committed = false;
        ~CloseRollbackGuard() {
            if (committed) return;
            const std::lock_guard lock(BundleRegistryMutex);
            const auto it = BundleRegistry.find(handle);
            if (it != BundleRegistry.end()) {
                it->second.closing = false;
            }
        }
    } rollbackGuard{resB};
    if (entry.isStackObject) {
        const int savedErrno = errno;
        const bool accessible =
            GuestReadable_nid_no_patch(resB, sizeof(UResourceBundle)) &&
            GuestWritable_nid_no_patch(resB, sizeof(UResourceBundle));
        errno = savedErrno;
        if (!accessible) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");
        const GuestArena::HostWrite bundleWrite(resB, sizeof(UResourceBundle));
        if (!bundleWrite.Open()) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");
        UResourceBundle snapshot{};
        const int copyErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&snapshot, resB, sizeof(snapshot));
        errno = copyErrno;
        if (!copied) throw std::invalid_argument(std::string(__func__) + ": unreadable resource bundle");
        if (snapshot.fData != entry.data ||
            snapshot.fMagic1 != entry.magic1 ||
            snapshot.fMagic2 != entry.magic2 ||
            snapshot.fVersion != entry.version ||
            snapshot.fResPath != entry.resPath) {
            throw std::runtime_error(std::string(__func__) + ": corrupted resource bundle handle");
        }
        snapshot.fData = nullptr;
        snapshot.fVersion = nullptr;
        snapshot.fResPath = nullptr;
        snapshot.fResPathLen = 0;
        const int writeErrno = errno;
        const bool wrote = GuestCopyOut_nid_no_patch(resB, &snapshot, sizeof(snapshot));
        errno = writeErrno;
        if (!wrote) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");
        {
            const std::lock_guard lock(BundleRegistryMutex);
            BundleRegistry.erase(resB);
            rollbackGuard.committed = true;
        }
        UResourceBundle hostBundle{};
        IcuUresInitStackObject(&hostBundle);
        hostBundle.fData = entry.data;
        hostBundle.fVersion = entry.version;
        hostBundle.fResPath = entry.resPathIsHeap ? entry.resPath : nullptr;
        IcuUresClose(&hostBundle);
    } else {
        {
            const std::lock_guard lock(BundleRegistryMutex);
            BundleRegistry.erase(resB);
            rollbackGuard.committed = true;
        }
        IcuUresClose(resB);
    }
}

void APS5_VABI ures_initStackObject_nid_postfix(UResourceBundle* resB) {
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(resB);
        if (it != BundleRegistry.end() && (it->second.closing || it->second.reserved)) {
            throw std::runtime_error(std::string(__func__) + ": resource bundle handle is busy or closing");
        }
    }
    const std::array<std::byte, Icu68ResourceBundleSize> cleared{};
    const int savedErrno = errno;
    const bool written = GuestWritable_nid_no_patch(resB, cleared.size()) && GuestCopyOut_nid_no_patch(resB, cleared.data(), cleared.size());
    errno = savedErrno;
    if (!written) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");
    Icu::RegisterResourceBundleHandle(resB, true, false);
}

const char* APS5_VABI ures_getLocaleInternal_nid_postfix(const UResourceBundle* bundle, std::int32_t* status) {
    if (!status) return nullptr;
    const int savedErrno = errno;
    std::int32_t currentStatus;
    CopyIn(&currentStatus, status, sizeof(currentStatus), savedErrno, __func__);
    if (currentStatus > 0) return nullptr;
    if (!bundle) {
        currentStatus = IllegalArgument;
        CopyOut(status, &currentStatus, sizeof(currentStatus), savedErrno, __func__);
        return nullptr;
    }

    const auto address = reinterpret_cast<std::uintptr_t>(bundle);
    if (address > UINTPTR_MAX - Icu68ResourceDataEntryOffset) NotImplemented_nid_no_patch(__func__);
    const void* entry;
    CopyIn(&entry, reinterpret_cast<const void*>(address + Icu68ResourceDataEntryOffset), sizeof(entry), savedErrno,
           __func__);
    const char* name;
    CopyIn(&name, entry, sizeof(name), savedErrno, __func__);
    return name;
}

const char* APS5_VABI ures_getLocale_nid_postfix(const UResourceBundle* bundle, std::int32_t* status) {
    return ures_getLocaleInternal_nid_postfix(bundle, status);
}

std::uint32_t APS5_VABI ures_getUInt_nid_postfix(const UResourceBundle* resB, std::int32_t* status) {
    constexpr std::uint32_t failure = UINT32_MAX;
    if (!status) return failure;

    const int savedErrno = errno;
    std::int32_t currentStatus;
    CopyIn(&currentStatus, status, sizeof(currentStatus), savedErrno, __func__);
    if (currentStatus > 0) return failure;
    if (!resB) {
        currentStatus = IllegalArgument;
        CopyOut(status, &currentStatus, sizeof(currentStatus), savedErrno, __func__);
        return failure;
    }

    std::uint32_t resource;
    const std::size_t resourceOffset =
        Icu::IsInitializedResourceBundleHandle(resB) ? offsetof(UResourceBundle, fRes) : Icu68ResourceOffset;
    const auto* resourceAddress = reinterpret_cast<const std::uint8_t*>(resB) + resourceOffset;
    CopyIn(&resource, resourceAddress, sizeof(resource), savedErrno, __func__);
    if ((resource >> TypeShift) != IntegerType) {
        currentStatus = ResourceTypeMismatch;
        CopyOut(status, &currentStatus, sizeof(currentStatus), savedErrno, __func__);
        return failure;
    }
    return resource & ValueMask;
}

}
