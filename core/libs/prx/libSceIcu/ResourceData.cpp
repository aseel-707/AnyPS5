#include "prx/libSceIcu/Identified.hpp"
#include "prx/libc/include/General.hpp"
#include "uresdata.h"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr std::size_t MaximumGuestStringLength = 0x10000;

void ReadGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool readable = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!readable) throw std::invalid_argument(std::string(caller) + ": unreadable guest memory");
}

void WriteGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool writable = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable guest memory");
}

ResourceData ReadResourceData(const ResourceData* pResData, const char* caller) {
    if (!pResData) throw std::invalid_argument(std::string(caller) + ": null ResourceData");
    ResourceData local{};
    ReadGuest(&local, pResData, sizeof(local), caller);
    return local;
}

std::string ReadGuestString(const char* source, const char* caller) {
    if (!source) throw std::invalid_argument(std::string(caller) + ": null string");
    std::string copy;
    const int savedErrno = errno;
    const int error = CopyGuestString_nid_no_patch(source, MaximumGuestStringLength, copy);
    errno = savedErrno;
    if (error != 0) throw std::invalid_argument(std::string(caller) + ": unreadable guest string");
    return copy;
}

}

extern "C" {

void APS5_VABI res_read_nid_postfix(
    ResourceData* pResData, const void* pInfo, const void* inBytes, std::int32_t length, std::int32_t* errorCode) {
    if (!errorCode) return;
    std::int32_t incoming = 0;
    ReadGuest(&incoming, errorCode, sizeof(incoming), __func__);
    if (incoming > 0) return;
    if (!pResData || !pInfo) {
        const std::int32_t illegalArg = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        WriteGuest(errorCode, &illegalArg, sizeof(illegalArg), __func__);
        return;
    }
    UDataInfo localInfo{};
    ReadGuest(&localInfo, pInfo, sizeof(localInfo), __func__);
    if (inBytes && length > 0) {
        std::vector<std::uint8_t> scratch(static_cast<std::size_t>(length));
        ReadGuest(scratch.data(), inBytes, scratch.size(), __func__);
    } else if (inBytes && length == -1) {
        std::uint32_t probe = 0;
        ReadGuest(&probe, inBytes, sizeof(probe), __func__);
    }
    ResourceData localData{};
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    res_read(&localData, &localInfo, inBytes, length, &localStatus);
    WriteGuest(pResData, &localData, sizeof(localData), __func__);
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(errorCode, &outgoing, sizeof(outgoing), __func__);
}

std::uint32_t APS5_VABI res_getResource_nid_postfix(const ResourceData* pResData, const char* key) {
    const ResourceData localData = ReadResourceData(pResData, __func__);
    const std::string hostKey = ReadGuestString(key, __func__);
    return static_cast<std::uint32_t>(res_getResource(&localData, hostKey.c_str()));
}

std::int32_t APS5_VABI res_countArrayItems_nid_postfix(const ResourceData* pResData, std::uint32_t res) {
    const ResourceData localData = ReadResourceData(pResData, __func__);
    return res_countArrayItems(&localData, static_cast<Resource>(res));
}

std::uint32_t APS5_VABI res_getArrayItem_nid_postfix(
    const ResourceData* pResData, std::uint32_t array, std::int32_t indexS) {
    const ResourceData localData = ReadResourceData(pResData, __func__);
    return static_cast<std::uint32_t>(res_getArrayItem(&localData, static_cast<Resource>(array), indexS));
}

std::uint32_t APS5_VABI res_getTableItemByIndex_nid_postfix(
    const ResourceData* pResData, std::uint32_t table, std::int32_t indexS, const char** key) {
    const ResourceData localData = ReadResourceData(pResData, __func__);
    const char* localKey = nullptr;
    const Resource result = res_getTableItemByIndex(
        &localData, static_cast<Resource>(table), indexS, key ? &localKey : nullptr);
    if (key) WriteGuest(key, &localKey, sizeof(localKey), __func__);
    return static_cast<std::uint32_t>(result);
}

std::uint32_t APS5_VABI res_getTableItemByKey_nid_postfix(
    const ResourceData* pResData, std::uint32_t table, std::int32_t* indexS, const char** key) {
    const ResourceData localData = ReadResourceData(pResData, __func__);
    if (!key) return RES_BOGUS;
    const char* guestKeyPtr = nullptr;
    ReadGuest(&guestKeyPtr, key, sizeof(guestKeyPtr), __func__);
    if (!guestKeyPtr) return RES_BOGUS;
    const std::string hostKey = ReadGuestString(guestKeyPtr, __func__);
    const char* localKey = hostKey.c_str();
    std::int32_t localIndex = 0;
    if (indexS) ReadGuest(&localIndex, indexS, sizeof(localIndex), __func__);
    const Resource result = res_getTableItemByKey(
        &localData, static_cast<Resource>(table), indexS ? &localIndex : nullptr, &localKey);
    if (indexS) WriteGuest(indexS, &localIndex, sizeof(localIndex), __func__);
    if (localKey != hostKey.c_str()) WriteGuest(key, &localKey, sizeof(localKey), __func__);
    return static_cast<std::uint32_t>(result);
}

const char16_t* APS5_VABI res_getStringNoTrace_nid_postfix(
    const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength) {
    const ResourceData localData = ReadResourceData(pResData, __func__);
    std::int32_t localLength = 0;
    if (pLength) ReadGuest(&localLength, pLength, sizeof(localLength), __func__);
    const char16_t* result = reinterpret_cast<const char16_t*>(
        res_getStringNoTrace(&localData, static_cast<Resource>(res), pLength ? &localLength : nullptr));
    if (pLength) WriteGuest(pLength, &localLength, sizeof(localLength), __func__);
    return result;
}

const std::uint8_t* APS5_VABI res_getBinaryNoTrace_nid_postfix(
    const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength) {
    const ResourceData localData = ReadResourceData(pResData, __func__);
    std::int32_t localLength = 0;
    if (pLength) ReadGuest(&localLength, pLength, sizeof(localLength), __func__);
    const std::uint8_t* result =
        res_getBinaryNoTrace(&localData, static_cast<Resource>(res), pLength ? &localLength : nullptr);
    if (pLength) WriteGuest(pLength, &localLength, sizeof(localLength), __func__);
    return result;
}

const std::int32_t* APS5_VABI res_getIntVectorNoTrace_nid_postfix(
    const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength) {
    const ResourceData localData = ReadResourceData(pResData, __func__);
    std::int32_t localLength = 0;
    if (pLength) ReadGuest(&localLength, pLength, sizeof(localLength), __func__);
    const std::int32_t* result =
        res_getIntVectorNoTrace(&localData, static_cast<Resource>(res), pLength ? &localLength : nullptr);
    if (pLength) WriteGuest(pLength, &localLength, sizeof(localLength), __func__);
    return result;
}

const char16_t* APS5_VABI res_getAlias_nid_postfix(
    const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength) {
    const ResourceData localData = ReadResourceData(pResData, __func__);
    std::int32_t localLength = 0;
    if (pLength) ReadGuest(&localLength, pLength, sizeof(localLength), __func__);
    const char16_t* result = reinterpret_cast<const char16_t*>(
        res_getAlias(&localData, static_cast<Resource>(res), pLength ? &localLength : nullptr));
    if (pLength) WriteGuest(pLength, &localLength, sizeof(localLength), __func__);
    return result;
}

}
