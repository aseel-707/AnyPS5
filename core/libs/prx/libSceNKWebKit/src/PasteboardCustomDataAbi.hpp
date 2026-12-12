#pragma once

#include "prx/libSceNKWebKit/src/WtfStringAbi.hpp"
#include "prx/libSceNKWebKit/src/WtfVector.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace NKWebKit::WebCoreAbi {

struct SharedBuffer {
    mutable unsigned refCount;
};

struct PasteboardCustomDataPlatformData {
    static constexpr signed char kIndexValueless = -1;
    static constexpr signed char kIndexString = 0;
    static constexpr signed char kIndexSharedBuffer = 1;

    union {
        WtfAbi::StringImpl* string;
        SharedBuffer* buffer;
    };
    signed char index;

    PasteboardCustomDataPlatformData() : string(nullptr), index(kIndexString) {}
    PasteboardCustomDataPlatformData(const PasteboardCustomDataPlatformData&) = delete;
    PasteboardCustomDataPlatformData& operator=(const PasteboardCustomDataPlatformData&) = delete;

    PasteboardCustomDataPlatformData(PasteboardCustomDataPlatformData&& other) noexcept
        : string(std::exchange(other.string, nullptr))
        , index(std::exchange(other.index, kIndexValueless)) {}

    PasteboardCustomDataPlatformData& operator=(PasteboardCustomDataPlatformData&& other) noexcept {
        if (this != &other) {
            release();
            string = std::exchange(other.string, nullptr);
            index = std::exchange(other.index, kIndexValueless);
        }
        return *this;
    }

    ~PasteboardCustomDataPlatformData() {
        release();
    }

    void release() noexcept {
        if (index == kIndexString) {
            WtfAbi::Release(string);
            string = nullptr;
        } else if (index == kIndexSharedBuffer && buffer) {
            if (buffer->refCount > 1u) {
                --buffer->refCount;
            }
            buffer = nullptr;
        }
        index = kIndexValueless;
    }
};

struct PasteboardCustomDataEntry {
    WtfAbi::String type;
    WtfAbi::String customData;
    PasteboardCustomDataPlatformData platformData;

    PasteboardCustomDataEntry() = default;
    PasteboardCustomDataEntry(const PasteboardCustomDataEntry&) = delete;
    PasteboardCustomDataEntry& operator=(const PasteboardCustomDataEntry&) = delete;
    PasteboardCustomDataEntry(PasteboardCustomDataEntry&&) noexcept = default;
    PasteboardCustomDataEntry& operator=(PasteboardCustomDataEntry&&) noexcept = default;
    ~PasteboardCustomDataEntry() = default;
};

struct PasteboardCustomData {
    WtfAbi::String origin;
    WtfAbi::Vector<PasteboardCustomDataEntry> data;

    PasteboardCustomData() = default;
    PasteboardCustomData(const PasteboardCustomData&) = delete;
    PasteboardCustomData& operator=(const PasteboardCustomData&) = delete;
    PasteboardCustomData(PasteboardCustomData&&) noexcept = default;
    PasteboardCustomData& operator=(PasteboardCustomData&&) noexcept = default;
    ~PasteboardCustomData() = default;
};

static_assert(sizeof(SharedBuffer) == 4);
static_assert(offsetof(SharedBuffer, refCount) == 0);

static_assert(sizeof(PasteboardCustomDataPlatformData) == 16);
static_assert(alignof(PasteboardCustomDataPlatformData) == 8);
static_assert(offsetof(PasteboardCustomDataPlatformData, string) == 0);
static_assert(offsetof(PasteboardCustomDataPlatformData, buffer) == 0);
static_assert(offsetof(PasteboardCustomDataPlatformData, index) == 8);
static_assert(!std::is_trivially_destructible_v<PasteboardCustomDataPlatformData>);

static_assert(sizeof(PasteboardCustomDataEntry) == 32);
static_assert(alignof(PasteboardCustomDataEntry) == 8);
static_assert(offsetof(PasteboardCustomDataEntry, type) == 0);
static_assert(offsetof(PasteboardCustomDataEntry, customData) == 8);
static_assert(offsetof(PasteboardCustomDataEntry, platformData) == 16);
static_assert(!std::is_trivially_destructible_v<PasteboardCustomDataEntry>);

static_assert(sizeof(PasteboardCustomData) == 24);
static_assert(alignof(PasteboardCustomData) == 8);
static_assert(offsetof(PasteboardCustomData, origin) == 0);
static_assert(offsetof(PasteboardCustomData, data) == 8);
static_assert(!std::is_trivially_destructible_v<PasteboardCustomData>);

}  // namespace NKWebKit::WebCoreAbi
