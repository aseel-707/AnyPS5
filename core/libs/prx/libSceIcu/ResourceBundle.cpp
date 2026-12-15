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
#include "ucmndata.h"
#include "udatamem.h"
#include "unicode/udata.h"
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
#include <fstream>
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

struct HostBundleRecord {
    UResourceBundle* hostBundle = nullptr;
    bool hostAllocatedByIcu = false;
    bool isStackHandle = false;
    bool initialized = false;
    bool closing = false;
    bool placeholder = false;
    std::size_t activeReaders = 0;
    bool exclusiveBusy = false;
    std::uint64_t generation = 0;
    std::shared_ptr<std::string> ownedKey;
};

std::mutex BundleRegistryMutex;
std::unordered_map<const UResourceBundle*, HostBundleRecord> BundleRegistry;
std::uint64_t NextBundleGeneration = 1;

std::mutex AppDataPackageMutex;
std::unordered_set<std::string> RegisteredAppDataPackages;
std::unordered_map<std::string, std::unique_ptr<std::vector<std::uint8_t>>> AdmittedPackageStorage;

void DestroyHostBundle(UResourceBundle* hostBundle, bool hostAllocatedByIcu) noexcept {
    if (!hostBundle) return;
    IcuUresClose(hostBundle);
    if (!hostAllocatedByIcu) {
        delete hostBundle;
    }
}

void DestroyOpaqueHandle(const UResourceBundle* guestHandle, bool isStackHandle) noexcept {
    if (!guestHandle || isStackHandle) return;
    delete reinterpret_cast<const std::uint64_t*>(guestHandle);
}

std::string_view ExtractPackageBasename(std::string_view packageName) {
    const std::size_t slash = packageName.find_last_of("/\\");
    return slash == std::string_view::npos ? packageName : packageName.substr(slash + 1u);
}

std::string FormatRegisteredPackageName(std::string_view pkgBasename) {
    if (pkgBasename.find(U_TREE_SEPARATOR) == std::string_view::npos) {
        return std::string(pkgBasename);
    }
    return std::string(2u, U_FILE_SEP_CHAR) + std::string(pkgBasename);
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

bool AdmitGuestDatPackage(const std::string& guestDatPath, std::string& pkgBasenameOut, UErrorCode& status) {
    std::filesystem::path hostPath;
    if (ResolvePathInDirectoryError_nid_no_patch(nullptr, guestDatPath.c_str(), hostPath) != 0) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(hostPath, ec) || ec) {
        return false;
    }
    std::ifstream input(hostPath, std::ios::binary | std::ios::ate);
    if (!input) {
        status = U_FILE_ACCESS_ERROR;
        return false;
    }
    const std::streamoff endPos = input.tellg();
    if (endPos <= 0) {
        status = U_INVALID_FORMAT_ERROR;
        return false;
    }
    auto bytes = std::make_unique<std::vector<std::uint8_t>>(static_cast<std::size_t>(endPos));
    input.seekg(0, std::ios::beg);
    input.read(reinterpret_cast<char*>(bytes->data()), endPos);
    if (!input || input.gcount() != endPos) {
        status = U_FILE_ACCESS_ERROR;
        return false;
    }
    UDataMemory memory;
    UDataMemory_init(&memory);
    UDataMemory_setData(&memory, bytes->data());
    UErrorCode checkStatus = U_ZERO_ERROR;
    udata_checkCommonData(&memory, &checkStatus);
    if (U_FAILURE(checkStatus)) {
        status = checkStatus;
        return false;
    }
    const std::string pkgBasename = hostPath.stem().string();
    if (pkgBasename.empty()) {
        status = U_FILE_ACCESS_ERROR;
        return false;
    }
    const std::lock_guard lock(AppDataPackageMutex);
    if (RegisteredAppDataPackages.find(pkgBasename) == RegisteredAppDataPackages.end()) {
        const std::uint8_t* rawPtr = bytes->data();
        AdmittedPackageStorage.emplace(pkgBasename, std::move(bytes));
        UErrorCode regStatus = U_ZERO_ERROR;
        udata_setAppData(pkgBasename.c_str(), rawPtr, &regStatus);
        if (U_FAILURE(regStatus)) {
            AdmittedPackageStorage.erase(pkgBasename);
            status = regStatus;
            return false;
        }
        RegisteredAppDataPackages.emplace(pkgBasename);
    }
    pkgBasenameOut = pkgBasename;
    return true;
}

bool ValidateInvariantResourceName(
    const char16_t* text, std::int32_t length, std::int32_t maxLength, std::string& out, UErrorCode& status) {
    if (length > maxLength) {
        status = U_INVALID_FORMAT_ERROR;
        return false;
    }
    out.assign(static_cast<std::size_t>(length), '\0');
    for (std::int32_t i = 0; i < length; ++i) {
        const char16_t ch = text[i];
        if (ch == 0 || ch > 0x7f) {
            status = U_INVALID_FORMAT_ERROR;
            return false;
        }
        out[static_cast<std::size_t>(i)] = static_cast<char>(ch);
    }
    if (!uprv_isInvariantUString(text, length)) {
        status = U_INVALID_FORMAT_ERROR;
        return false;
    }
    if (!IsSafeResourceItemName(out)) {
        status = U_FILE_ACCESS_ERROR;
        return false;
    }
    return true;
}

std::shared_ptr<std::string> ResolveOwnedKey(
    const UResourceBundle* target,
    const std::shared_ptr<std::string>& sourceOwnedKey,
    std::shared_ptr<std::string> overrideKey,
    std::size_t overrideKeyOffset) {
    if (overrideKey) {
        return overrideKey;
    }
    if (sourceOwnedKey && target && target->fKey) {
        const auto keyAddr = reinterpret_cast<std::uintptr_t>(target->fKey);
        const auto ownedStart = reinterpret_cast<std::uintptr_t>(sourceOwnedKey->data());
        const auto ownedEnd = ownedStart + sourceOwnedKey->size();
        if (keyAddr >= ownedStart && keyAddr <= ownedEnd) {
            return sourceOwnedKey;
        }
    }
    (void)overrideKeyOffset;
    return {};
}

}

#undef ures_close

#include "prx/libSceIcu/RecoveredSignatures.hpp"

namespace Icu {

void EnsureNoFileAccess() {
    static std::once_flag once;
    std::call_once(once, []() {
        UErrorCode status = U_ZERO_ERROR;
        udata_setFileAccess(UDATA_NO_FILES, &status);
    });
}

void RegisterAppDataPackage(const std::string& packageName) {
    EnsureNoFileAccess();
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
    EnsureNoFileAccess();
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
        resolvedPackage = FormatRegisteredPackageName(guestPackage);
        return resolvedPackage.c_str();
    }
    const std::size_t bareTreeSep = guestPackage.find(U_TREE_SEPARATOR);
    if (bareTreeSep != std::string::npos) {
        const std::string_view pkgPart(guestPackage.data(), bareTreeSep);
        if (pkgPart.find_first_of("/\\") == std::string_view::npos && IsRegisteredAppDataPackage(pkgPart)) {
            const std::string_view treePart = std::string_view(guestPackage).substr(bareTreeSep + 1u);
            if (!IsSafeIcuTreeName(treePart)) {
                status = U_FILE_ACCESS_ERROR;
                return nullptr;
            }
            resolvedPackage = guestPackage;
            return resolvedPackage.c_str();
        }
    }
    if (guestPackage.size() >= 2u &&
        std::isalpha(static_cast<unsigned char>(guestPackage[0])) != 0 &&
        guestPackage[1] == ':') {
        status = U_FILE_ACCESS_ERROR;
        return nullptr;
    }
    bool queryFailed = false;
    if (EscapesGuestRoot(guestPackage, queryFailed) || queryFailed) {
        status = U_FILE_ACCESS_ERROR;
        return nullptr;
    }
    const std::string directDat =
        guestPackage.ends_with(".dat") ? guestPackage : (guestPackage + ".dat");
    std::string admittedBase;
    if (AdmitGuestDatPackage(directDat, admittedBase, status)) {
        resolvedPackage = FormatRegisteredPackageName(admittedBase);
        return resolvedPackage.c_str();
    }
    if (U_FAILURE(status)) {
        return nullptr;
    }
    const std::size_t lastSlash = guestPackage.find_last_of("/\\");
    const std::size_t baseStart = lastSlash == std::string::npos ? 0u : (lastSlash + 1u);
    const std::size_t pathTreeSep = guestPackage.find(U_TREE_SEPARATOR, baseStart);
    if (pathTreeSep != std::string::npos) {
        const std::string_view treePart = std::string_view(guestPackage).substr(pathTreeSep + 1u);
        if (!IsSafeIcuTreeName(treePart)) {
            status = U_FILE_ACCESS_ERROR;
            return nullptr;
        }
        const std::string prefixDat = guestPackage.substr(0u, pathTreeSep) + ".dat";
        if (AdmitGuestDatPackage(prefixDat, admittedBase, status)) {
            resolvedPackage = admittedBase + U_TREE_SEPARATOR + std::string(treePart);
            return resolvedPackage.c_str();
        }
        if (U_FAILURE(status)) {
            return nullptr;
        }
    }
    std::filesystem::path hostPath;
    if (ResolvePathInDirectoryError_nid_no_patch(nullptr, guestPackage.c_str(), hostPath) == 0) {
        const std::string_view base = ExtractPackageBasename(guestPackage);
        if (IsRegisteredAppDataPackage(base)) {
            resolvedPackage = FormatRegisteredPackageName(base);
            return resolvedPackage.c_str();
        }
        const std::size_t baseTreeSep = base.find(U_TREE_SEPARATOR);
        if (baseTreeSep != std::string_view::npos) {
            const std::string_view pkgPart = base.substr(0u, baseTreeSep);
            const std::string_view treePart = base.substr(baseTreeSep + 1u);
            if (IsRegisteredAppDataPackage(pkgPart)) {
                if (!IsSafeIcuTreeName(treePart)) {
                    status = U_FILE_ACCESS_ERROR;
                    return nullptr;
                }
                resolvedPackage = std::string(pkgPart) + U_TREE_SEPARATOR + std::string(treePart);
                return resolvedPackage.c_str();
            }
        }
        status = U_MISSING_RESOURCE_ERROR;
        return nullptr;
    }
    status = U_FILE_ACCESS_ERROR;
    return nullptr;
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

struct PendingBundleItem {
    std::string package;
    bool isBuiltin = false;
    std::string item;
    bool isDirect = false;
};

bool ConvertInvariantAliasString(const char16_t* text, std::int32_t length, std::string& out, UErrorCode& status) {
    out.assign(static_cast<std::size_t>(length), '\0');
    for (std::int32_t i = 0; i < length; ++i) {
        const char16_t ch = text[i];
        if (ch == 0 || ch > 0x7f) {
            status = U_INVALID_FORMAT_ERROR;
            return false;
        }
        out[static_cast<std::size_t>(i)] = static_cast<char>(ch);
    }
    if (!uprv_isInvariantUString(text, length)) {
        status = U_INVALID_FORMAT_ERROR;
        return false;
    }
    return true;
}

bool ResolveAliasSecondaryPackage(
    const std::string& aliasPkg,
    std::string& targetPackageOut,
    bool& isBuiltinOut,
    UErrorCode& status) {
    targetPackageOut.clear();
    isBuiltinOut = false;
    const BuiltinPackageKind builtinKind = ClassifyBuiltinIcuPackage(aliasPkg);
    if (builtinKind == BuiltinPackageKind::Valid) {
        targetPackageOut = aliasPkg;
        isBuiltinOut = true;
        return true;
    }
    if (builtinKind == BuiltinPackageKind::Invalid) {
        status = U_FILE_ACCESS_ERROR;
        return false;
    }
    if (aliasPkg.empty() ||
        aliasPkg == "." ||
        aliasPkg == ".." ||
        aliasPkg.find_first_of("/\\:") != std::string::npos) {
        status = U_FILE_ACCESS_ERROR;
        return false;
    }
    const std::size_t treeSep = aliasPkg.find(U_TREE_SEPARATOR);
    const std::string pkgPart = treeSep == std::string::npos ? aliasPkg : aliasPkg.substr(0u, treeSep);
    if (pkgPart.empty()) {
        status = U_FILE_ACCESS_ERROR;
        return false;
    }
    if (treeSep != std::string::npos) {
        const std::string_view treePart = std::string_view(aliasPkg).substr(treeSep + 1u);
        if (!IsSafeIcuTreeName(treePart)) {
            status = U_FILE_ACCESS_ERROR;
            return false;
        }
    }
    if (!Icu::IsRegisteredAppDataPackage(pkgPart)) {
        const std::string datName = pkgPart + ".dat";
        bool queryFailed = false;
        if (EscapesGuestRoot(datName, queryFailed) || queryFailed) {
            status = U_FILE_ACCESS_ERROR;
            return false;
        }
        std::string admittedBase;
        UErrorCode admitStatus = U_ZERO_ERROR;
        if (!AdmitGuestDatPackage(datName, admittedBase, admitStatus) ||
            U_FAILURE(admitStatus) ||
            admittedBase != pkgPart) {
            status = U_FILE_ACCESS_ERROR;
            return false;
        }
    }
    targetPackageOut = aliasPkg;
    return true;
}

bool ScanResourceAliases(
    const ResourceData& resData,
    const std::string& currentPackage,
    std::vector<PendingBundleItem>& pending,
    UErrorCode& status) {
    std::vector<Resource> stack;
    std::unordered_set<Resource> seen;
    stack.push_back(resData.rootRes);
    while (!stack.empty()) {
        const Resource r = stack.back();
        stack.pop_back();
        if (r == RES_BOGUS || !seen.insert(r).second) continue;
        const std::int32_t type = RES_GET_TYPE(r);
        if (type == URES_ALIAS) {
            std::int32_t aliasLen = 0;
            const char16_t* alias = res_getAlias(&resData, r, &aliasLen);
            if (!alias || aliasLen <= 0) continue;
            std::string chAlias;
            if (!ConvertInvariantAliasString(alias, aliasLen, chAlias, status)) {
                return false;
            }
            if (chAlias[0] == '/') {
                const std::size_t sep1 = chAlias.find('/', 1u);
                const std::string aliasPkg =
                    sep1 == std::string::npos ? chAlias.substr(1u) : chAlias.substr(1u, sep1 - 1u);
                if (aliasPkg == "LOCALE") continue;
                std::string aliasLocale;
                if (sep1 != std::string::npos) {
                    const std::size_t sep2 = chAlias.find('/', sep1 + 1u);
                    aliasLocale = sep2 == std::string::npos
                        ? chAlias.substr(sep1 + 1u)
                        : chAlias.substr(sep1 + 1u, sep2 - (sep1 + 1u));
                }
                if (!IsSafeResourceItemName(aliasLocale)) {
                    status = U_FILE_ACCESS_ERROR;
                    return false;
                }
                if (aliasPkg == "ICUDATA") continue;
                std::string targetPackage;
                bool targetIsBuiltin = false;
                if (!ResolveAliasSecondaryPackage(aliasPkg, targetPackage, targetIsBuiltin, status)) {
                    return false;
                }
                if (!targetIsBuiltin) {
                    pending.push_back(PendingBundleItem{
                        std::move(targetPackage),
                        false,
                        aliasLocale.empty() ? std::string("root") : std::move(aliasLocale),
                        true,
                    });
                }
            } else {
                const std::size_t sep1 = chAlias.find('/');
                const std::string aliasLocale = sep1 == std::string::npos ? chAlias : chAlias.substr(0u, sep1);
                if (!IsSafeResourceItemName(aliasLocale)) {
                    status = U_FILE_ACCESS_ERROR;
                    return false;
                }
                pending.push_back(PendingBundleItem{
                    currentPackage,
                    false,
                    aliasLocale.empty() ? std::string("root") : std::move(aliasLocale),
                    true,
                });
            }
        } else if (URES_IS_TABLE(type)) {
            const std::int32_t count = res_countArrayItems(&resData, r);
            for (std::int32_t i = 0; i < count; ++i) {
                const char* unusedKey = nullptr;
                const Resource child = res_getTableItemByIndex(&resData, r, i, &unusedKey);
                if (child != RES_BOGUS) stack.push_back(child);
            }
        } else if (URES_IS_ARRAY(type)) {
            const std::int32_t count = res_countArrayItems(&resData, r);
            for (std::int32_t i = 0; i < count; ++i) {
                const Resource child = res_getArrayItem(&resData, r, i);
                if (child != RES_BOGUS) stack.push_back(child);
            }
        }
    }
    return true;
}

std::string MakeVisitedBundleKey(const std::string& pkg, const std::string& item) {
    std::string key;
    key.reserve(pkg.size() + 1u + item.size());
    key.append(pkg);
    key.push_back('\0');
    key.append(item);
    return key;
}

bool ValidateResourceBundleOpenChain(
    const char* effectivePackage,
    const char* validatedBaseLocale,
    bool isDirect,
    bool allowDefaultFallback,
    UErrorCode& status) {
    EnsureNoFileAccess();
    if (U_FAILURE(status)) return false;
    std::vector<PendingBundleItem> pending;
    std::unordered_set<std::string> visited;

    const std::string rootPkg = effectivePackage ? std::string(effectivePackage) : std::string();
    const bool rootIsBuiltin =
        !effectivePackage || ClassifyBuiltinIcuPackage(rootPkg) == BuiltinPackageKind::Valid;

    auto enqueueParents = [&pending](const std::string& pkg, bool pkgBuiltin, const std::string& item) {
        std::string cur = item;
        while (ChopLocaleSegment(cur)) {
            if (cur.empty()) {
                pending.push_back(PendingBundleItem{pkg, pkgBuiltin, "und", false});
                break;
            }
            pending.push_back(PendingBundleItem{pkg, pkgBuiltin, cur, false});
        }
        if (item != "root") {
            pending.push_back(PendingBundleItem{pkg, pkgBuiltin, "root", false});
        }
    };

    const std::string startName =
        (validatedBaseLocale && *validatedBaseLocale != '\0') ? std::string(validatedBaseLocale) : std::string("root");
    pending.push_back(PendingBundleItem{rootPkg, rootIsBuiltin, startName, isDirect});
    if (!isDirect) {
        enqueueParents(rootPkg, rootIsBuiltin, startName);
        if (allowDefaultFallback) {
            std::string defaultBase;
            const char* defaultLoc = DefaultLocaleName();
            if (defaultLoc && ExtractBaseLocaleName(defaultLoc, defaultBase)) {
                const std::string defaultName = defaultBase.empty() ? std::string("root") : defaultBase;
                pending.push_back(PendingBundleItem{rootPkg, rootIsBuiltin, defaultName, false});
                enqueueParents(rootPkg, rootIsBuiltin, defaultName);
            }
        }
    }

    while (!pending.empty()) {
        PendingBundleItem entry = std::move(pending.back());
        pending.pop_back();
        const std::string currentPkg = std::move(entry.package);
        const bool currentIsBuiltin = entry.isBuiltin;
        const bool currentIsDirect = entry.isDirect;
        const char* currentPkgPtr = currentPkg.empty() ? nullptr : currentPkg.c_str();
        std::string current = std::move(entry.item);

        if (visited.find(MakeVisitedBundleKey(currentPkg, current)) != visited.end()) continue;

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
            const std::string visitedKey = MakeVisitedBundleKey(currentPkg, current);
            if (visited.find(visitedKey) != visited.end()) break;
            visited.insert(visitedKey);
            if (!currentIsDirect) {
                enqueueParents(currentPkg, currentIsBuiltin, current);
            }

            ResourceData resData{};
            UErrorCode loadStatus = U_ZERO_ERROR;
            res_load(&resData, currentPkgPtr, current.c_str(), &loadStatus);
            struct ResUnloadGuard {
                ResourceData* data;
                ~ResUnloadGuard() {
                    if (data) res_unload(data);
                }
            } unloadGuard{&resData};
            if (U_FAILURE(loadStatus)) {
                break;
            }
            if (currentIsDirect && !resData.noFallback && current != "root") {
                enqueueParents(currentPkg, currentIsBuiltin, current);
            }

            ResourceData poolData{};
            ResUnloadGuard poolUnloadGuard{nullptr};
            if (resData.usesPoolBundle) {
                if (visited.find(MakeVisitedBundleKey(currentPkg, "pool")) == visited.end()) {
                    pending.push_back(PendingBundleItem{currentPkg, currentIsBuiltin, "pool", true});
                }
                UErrorCode poolStatus = U_ZERO_ERROR;
                res_load(&poolData, currentPkgPtr, "pool", &poolStatus);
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

            if (!currentIsBuiltin && !ScanResourceAliases(resData, currentPkg, pending, status)) {
                return false;
            }

            if (!resData.noFallback && res_getResource(&resData, "%%ParentIsRoot") == RES_BOGUS) {
                const Resource parentRes = res_getResource(&resData, "%%Parent");
                if (parentRes != RES_BOGUS) {
                    std::int32_t parentLen = 0;
                    const char16_t* parentStr = res_getStringNoTrace(&resData, parentRes, &parentLen);
                    if (parentStr && parentLen > 0) {
                        std::string parentName;
                        if (!ValidateInvariantResourceName(
                                parentStr, parentLen, ULOC_FULLNAME_CAPACITY - 1, parentName, status)) {
                            return false;
                        }
                        if (visited.find(MakeVisitedBundleKey(currentPkg, parentName)) == visited.end()) {
                            pending.push_back(PendingBundleItem{currentPkg, currentIsBuiltin, std::move(parentName), false});
                        }
                    }
                }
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
            std::string aliasName;
            if (!ValidateInvariantResourceName(alias, aliasLen, MaxNativeBundleAliasLength, aliasName, status)) {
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

HostBundleReadLease::HostBundleReadLease(const UResourceBundle* guestHandle, const char* caller) {
    if (!guestHandle) return;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(guestHandle);
    if (it == BundleRegistry.end() || it->second.closing || it->second.placeholder || it->second.exclusiveBusy) {
        throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
    }
    ++it->second.activeReaders;
    guest_ = guestHandle;
    host_ = it->second.hostBundle;
    initialized_ = it->second.initialized;
    active_ = true;
}

bool HostBundleReadLease::TryAcquire(const UResourceBundle* guestHandle, bool& isInitialized, const char* caller) {
    Release();
    isInitialized = false;
    if (!guestHandle) return false;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(guestHandle);
    if (it == BundleRegistry.end()) return false;
    if (it->second.closing || it->second.placeholder || it->second.exclusiveBusy) {
        throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
    }
    ++it->second.activeReaders;
    guest_ = guestHandle;
    host_ = it->second.hostBundle;
    initialized_ = it->second.initialized;
    isInitialized = initialized_;
    active_ = true;
    return true;
}

void HostBundleReadLease::Release() noexcept {
    if (!active_) return;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(guest_);
    if (it != BundleRegistry.end() && it->second.activeReaders > 0) {
        --it->second.activeReaders;
    }
    guest_ = nullptr;
    host_ = nullptr;
    initialized_ = false;
    active_ = false;
}

HostBundleReadLease::~HostBundleReadLease() noexcept {
    Release();
}

HostBundleWriteLease::HostBundleWriteLease(UResourceBundle* guestHandle, const char* caller) {
    if (!guestHandle) return;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(guestHandle);
    if (it == BundleRegistry.end() ||
        it->second.closing ||
        it->second.placeholder ||
        it->second.exclusiveBusy ||
        it->second.activeReaders > 0) {
        throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
    }
    it->second.exclusiveBusy = true;
    guest_ = guestHandle;
    host_ = it->second.hostBundle;
    active_ = true;
}

void HostBundleWriteLease::Release() noexcept {
    if (!active_) return;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(guest_);
    if (it != BundleRegistry.end()) {
        it->second.exclusiveBusy = false;
    }
    guest_ = nullptr;
    host_ = nullptr;
    active_ = false;
}

HostBundleWriteLease::~HostBundleWriteLease() noexcept {
    Release();
}

HostBundleCall::HostBundleCall(
    const UResourceBundle* sourceHandle,
    UResourceBundle* fillInHandle,
    bool sourceMutates,
    const char* caller)
    : sourceGuest_(sourceHandle),
      fillInGuest_(fillInHandle),
      sameHandle_(sourceHandle != nullptr && sourceHandle == fillInHandle),
      sourceMutates_(sourceMutates) {
    std::unique_ptr<UResourceBundle> freshFillIn;
    if (fillInHandle != nullptr && !sameHandle_) {
        bool alreadyRegistered = false;
        {
            const std::lock_guard lock(BundleRegistryMutex);
            alreadyRegistered = BundleRegistry.find(fillInHandle) != BundleRegistry.end();
        }
        if (!alreadyRegistered) {
            UResourceBundle guestBytes{};
            const int savedErrno = errno;
            const bool readable = GuestCopyIn_nid_no_patch(&guestBytes, fillInHandle, sizeof(guestBytes));
            const bool writable = readable && GuestWritable_nid_no_patch(fillInHandle, sizeof(guestBytes));
            errno = savedErrno;
            if (!readable) throw std::invalid_argument(std::string(caller) + ": unreadable resource bundle");
            if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable resource bundle");
            if (guestBytes.fData != nullptr ||
                guestBytes.fVersion != nullptr ||
                guestBytes.fResPath != nullptr ||
                guestBytes.fMagic1 != 0 ||
                guestBytes.fMagic2 != 0) {
                throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
            }
            freshFillIn = std::make_unique<UResourceBundle>();
            IcuUresInitStackObject(freshFillIn.get());
        }
    }

    const std::lock_guard lock(BundleRegistryMutex);
    if (sameHandle_) {
        const auto it = BundleRegistry.find(sourceHandle);
        if (it == BundleRegistry.end() ||
            it->second.closing ||
            it->second.placeholder ||
            it->second.exclusiveBusy ||
            it->second.activeReaders > 0) {
            throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
        }
        it->second.exclusiveBusy = true;
        sourceHost_ = it->second.hostBundle;
        fillInHost_ = it->second.hostBundle;
        sourceVersion_ = sourceHost_ ? sourceHost_->fVersion : nullptr;
        sourceOwnedKey_ = it->second.ownedKey;
        sourceActive_ = true;
        fillInActive_ = true;
        return;
    }

    HostBundleRecord* sourceRec = nullptr;
    if (sourceHandle != nullptr) {
        const auto it = BundleRegistry.find(sourceHandle);
        if (it == BundleRegistry.end() ||
            it->second.closing ||
            it->second.placeholder ||
            it->second.exclusiveBusy ||
            (sourceMutates && it->second.activeReaders > 0)) {
            throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
        }
        sourceRec = &it->second;
    }

    if (fillInHandle != nullptr) {
        const auto it = BundleRegistry.find(fillInHandle);
        if (it != BundleRegistry.end()) {
            if (it->second.closing ||
                it->second.placeholder ||
                it->second.exclusiveBusy ||
                it->second.activeReaders > 0) {
                throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
            }
            it->second.exclusiveBusy = true;
            fillInHost_ = it->second.hostBundle;
            fillInActive_ = true;
            fillInPlaceholder_ = false;
        } else {
            if (!freshFillIn) {
                throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
            }
            HostBundleRecord placeholder{};
            placeholder.hostBundle = freshFillIn.release();
            placeholder.hostAllocatedByIcu = false;
            placeholder.isStackHandle = true;
            placeholder.initialized = false;
            placeholder.closing = false;
            placeholder.placeholder = true;
            placeholder.exclusiveBusy = true;
            placeholder.generation = NextBundleGeneration++;
            fillInHost_ = placeholder.hostBundle;
            BundleRegistry.emplace(fillInHandle, std::move(placeholder));
            fillInActive_ = true;
            fillInPlaceholder_ = true;
        }
    }

    if (sourceRec != nullptr) {
        if (sourceMutates) {
            sourceRec->exclusiveBusy = true;
        } else {
            ++sourceRec->activeReaders;
        }
        sourceHost_ = sourceRec->hostBundle;
        sourceVersion_ = sourceHost_ ? sourceHost_->fVersion : nullptr;
        sourceOwnedKey_ = sourceRec->ownedKey;
        sourceActive_ = true;
    }
}

void HostBundleCall::CommitFillInSuccess(
    std::shared_ptr<std::string> overrideKey,
    std::size_t overrideKeyOffset) {
    if (!fillInActive_ || !fillInHost_) return;
    if (!sameHandle_ && sourceVersion_ && fillInHost_->fVersion == sourceVersion_) {
        fillInHost_->fVersion = nullptr;
    }
    if (overrideKey) {
        fillInHost_->fKey = overrideKey->c_str() + overrideKeyOffset;
    }
    std::shared_ptr<std::string> finalOwnedKey =
        ResolveOwnedKey(fillInHost_, sourceOwnedKey_, std::move(overrideKey), overrideKeyOffset);
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(fillInGuest_);
    if (it != BundleRegistry.end()) {
        it->second.initialized = fillInHost_->fData != nullptr;
        it->second.placeholder = false;
        it->second.ownedKey = std::move(finalOwnedKey);
        it->second.exclusiveBusy = false;
    }
    fillInCommitted_ = true;
    fillInActive_ = false;
    if (sameHandle_) {
        sourceActive_ = false;
    }
}

void HostBundleCall::CommitFillInFailure() {
    if (!fillInActive_ || !fillInHost_) return;
    if (!sameHandle_ && sourceVersion_ && fillInHost_->fVersion == sourceVersion_) {
        fillInHost_->fVersion = nullptr;
    }
    UResourceBundle* toDestroy = nullptr;
    bool toDestroyIcu = false;
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(fillInGuest_);
        if (it != BundleRegistry.end()) {
            if (fillInPlaceholder_ && fillInHost_->fData == nullptr) {
                toDestroy = it->second.hostBundle;
                toDestroyIcu = it->second.hostAllocatedByIcu;
                BundleRegistry.erase(it);
            } else {
                it->second.initialized = fillInHost_->fData != nullptr;
                it->second.placeholder = false;
                it->second.exclusiveBusy = false;
            }
        }
    }
    fillInCommitted_ = true;
    fillInActive_ = false;
    if (sameHandle_) {
        sourceActive_ = false;
    }
    if (toDestroy) {
        DestroyHostBundle(toDestroy, toDestroyIcu);
    }
}

UResourceBundle* HostBundleCall::WrapNewResult(
    UResourceBundle* nativeResult,
    std::shared_ptr<std::string> overrideKey,
    std::size_t overrideKeyOffset) {
    if (!nativeResult) return nullptr;
    if (sourceVersion_ && nativeResult->fVersion == sourceVersion_) {
        nativeResult->fVersion = nullptr;
    }
    if (overrideKey) {
        nativeResult->fKey = overrideKey->c_str() + overrideKeyOffset;
    }
    std::shared_ptr<std::string> finalOwnedKey =
        ResolveOwnedKey(nativeResult, sourceOwnedKey_, std::move(overrideKey), overrideKeyOffset);
    return RegisterNewHeapBundle(nativeResult, std::move(finalOwnedKey));
}

void HostBundleCall::Release() noexcept {
    UResourceBundle* toDestroy = nullptr;
    bool toDestroyIcu = false;
    {
        const std::lock_guard lock(BundleRegistryMutex);
        if (fillInActive_ && !fillInCommitted_) {
            const auto it = BundleRegistry.find(fillInGuest_);
            if (it != BundleRegistry.end()) {
                if (fillInPlaceholder_ && fillInHost_ && fillInHost_->fData == nullptr) {
                    toDestroy = it->second.hostBundle;
                    toDestroyIcu = it->second.hostAllocatedByIcu;
                    BundleRegistry.erase(it);
                } else {
                    it->second.initialized = fillInHost_ && fillInHost_->fData != nullptr;
                    it->second.placeholder = false;
                    it->second.exclusiveBusy = false;
                }
            }
            fillInActive_ = false;
            if (sameHandle_) {
                sourceActive_ = false;
            }
        }
        if (sourceActive_) {
            const auto it = BundleRegistry.find(sourceGuest_);
            if (it != BundleRegistry.end()) {
                if (sourceMutates_ || sameHandle_) {
                    it->second.exclusiveBusy = false;
                } else if (it->second.activeReaders > 0) {
                    --it->second.activeReaders;
                }
            }
            sourceActive_ = false;
        }
    }
    if (toDestroy) {
        DestroyHostBundle(toDestroy, toDestroyIcu);
    }
}

HostBundleCall::~HostBundleCall() noexcept {
    Release();
}

UResourceBundle* RegisterNewHeapBundle(UResourceBundle* nativeBundle, std::shared_ptr<std::string> ownedKey) {
    if (!nativeBundle) return nullptr;
    auto token = std::make_unique<std::uint64_t>(0);
    HostBundleRecord record{};
    record.hostBundle = nativeBundle;
    record.hostAllocatedByIcu = true;
    record.isStackHandle = false;
    record.initialized = nativeBundle->fData != nullptr;
    record.ownedKey = std::move(ownedKey);
    const std::lock_guard lock(BundleRegistryMutex);
    record.generation = NextBundleGeneration++;
    *token = record.generation;
    auto* guestHandle = reinterpret_cast<UResourceBundle*>(token.release());
    BundleRegistry.emplace(guestHandle, std::move(record));
    return guestHandle;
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

void CloseNativeResourceBundle(UResourceBundle* bundle) {
    if (bundle) IcuUresClose(bundle);
}

}

extern "C" {

void APS5_VABI ures_close(UResourceBundle* resB) {
    if (!resB) {
        return;
    }
    UResourceBundle* hostBundle = nullptr;
    bool hostAllocatedByIcu = false;
    bool isStackHandle = false;
    std::shared_ptr<std::string> ownedKey;
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(resB);
        if (it == BundleRegistry.end() ||
            it->second.closing ||
            it->second.placeholder ||
            it->second.exclusiveBusy ||
            it->second.activeReaders > 0) {
            throw std::runtime_error(std::string(__func__) + ": unknown resource bundle handle");
        }
        hostBundle = it->second.hostBundle;
        hostAllocatedByIcu = it->second.hostAllocatedByIcu;
        isStackHandle = it->second.isStackHandle;
        ownedKey = std::move(it->second.ownedKey);
        BundleRegistry.erase(it);
    }
    DestroyHostBundle(hostBundle, hostAllocatedByIcu);
    DestroyOpaqueHandle(resB, isStackHandle);
}

void APS5_VABI ures_initStackObject_nid_postfix(UResourceBundle* resB) {
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(resB);
        if (it != BundleRegistry.end() &&
            (!it->second.isStackHandle ||
             it->second.closing ||
             it->second.placeholder ||
             it->second.exclusiveBusy ||
             it->second.activeReaders > 0)) {
            throw std::runtime_error(std::string(__func__) + ": resource bundle handle is busy or closing");
        }
    }
    const std::array<std::byte, Icu68ResourceBundleSize> cleared{};
    const int savedErrno = errno;
    const bool written =
        GuestWritable_nid_no_patch(resB, cleared.size()) &&
        GuestCopyOut_nid_no_patch(resB, cleared.data(), cleared.size());
    errno = savedErrno;
    if (!written) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");

    auto freshHost = std::make_unique<UResourceBundle>();
    IcuUresInitStackObject(freshHost.get());

    UResourceBundle* oldHost = nullptr;
    bool oldAllocatedByIcu = false;
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(resB);
        if (it != BundleRegistry.end()) {
            if (!it->second.isStackHandle ||
                it->second.closing ||
                it->second.placeholder ||
                it->second.exclusiveBusy ||
                it->second.activeReaders > 0) {
                throw std::runtime_error(std::string(__func__) + ": resource bundle handle is busy or closing");
            }
            oldHost = it->second.hostBundle;
            oldAllocatedByIcu = it->second.hostAllocatedByIcu;
            it->second.hostBundle = freshHost.release();
            it->second.hostAllocatedByIcu = false;
            it->second.initialized = false;
            it->second.ownedKey.reset();
            it->second.generation = NextBundleGeneration++;
        } else {
            HostBundleRecord record{};
            record.hostBundle = freshHost.release();
            record.hostAllocatedByIcu = false;
            record.isStackHandle = true;
            record.initialized = false;
            record.generation = NextBundleGeneration++;
            BundleRegistry.emplace(resB, std::move(record));
        }
    }
    if (oldHost) {
        DestroyHostBundle(oldHost, oldAllocatedByIcu);
    }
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

    Icu::HostBundleReadLease lease;
    bool isInitialized = false;
    if (lease.TryAcquire(bundle, isInitialized, __func__)) {
        const UResourceBundle* host = lease.HostBundle();
        if (!host || !host->fData) return nullptr;
        return host->fData->fName;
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

    std::uint32_t resource = 0;
    Icu::HostBundleReadLease lease;
    bool isInitialized = false;
    if (lease.TryAcquire(resB, isInitialized, __func__)) {
        resource = lease.HostBundle() ? lease.HostBundle()->fRes : 0u;
    } else {
        const auto* resourceAddress = reinterpret_cast<const std::uint8_t*>(resB) + Icu68ResourceOffset;
        CopyIn(&resource, resourceAddress, sizeof(resource), savedErrno, __func__);
    }
    if ((resource >> TypeShift) != IntegerType) {
        currentStatus = ResourceTypeMismatch;
        CopyOut(status, &currentStatus, sizeof(currentStatus), savedErrno, __func__);
        return failure;
    }
    return resource & ValueMask;
}

}
