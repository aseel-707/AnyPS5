#pragma once

#include "prx/libSceNKWebKit/src/NodeAbi.hpp"
#include "prx/libSceNKWebKit/src/WtfStringAbi.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace NKWebKit::WebCoreAbi {

constexpr std::uint32_t NodeFlagIsCharacterData = 1u << 0;
constexpr std::uint32_t NodeFlagIsTextNode = 1u << 1;
constexpr std::uint32_t NodeFlagIsDocumentNode = 1u << 8;

constexpr std::int32_t NodeTypeElement = 1;
constexpr std::int32_t NodeTypeText = 3;
constexpr std::int32_t NodeTypeCdataSection = 4;
constexpr std::int32_t NodeTypeProcessingInstruction = 7;
constexpr std::int32_t NodeTypeComment = 8;
constexpr std::int32_t NodeTypeDocument = 9;
constexpr std::int32_t NodeTypeDocumentType = 10;
constexpr std::int32_t NodeTypeDocumentFragment = 11;

constexpr std::int32_t ExceptionCodeIndexSizeError = 0;
constexpr std::int32_t ExceptionCodeWrongDocumentError = 2;
constexpr std::int32_t ExceptionCodeNotFoundError = 5;
constexpr std::int32_t ExceptionCodeNotSupportedError = 6;
constexpr std::int32_t ExceptionCodeInvalidNodeTypeError = 20;

constexpr std::uint16_t RangeCompareStartToStart = 0;
constexpr std::uint16_t RangeCompareStartToEnd = 1;
constexpr std::uint16_t RangeCompareEndToEnd = 2;
constexpr std::uint16_t RangeCompareEndToStart = 3;

constexpr std::int16_t RangeCompareNodeBefore = 0;
constexpr std::int16_t RangeCompareNodeAfter = 1;
constexpr std::int16_t RangeCompareNodeBeforeAndAfter = 2;
constexpr std::int16_t RangeCompareNodeInside = 3;

struct CharacterData : Node {
    NKWebKit::WtfAbi::StringImpl* data;
};

struct OptionalUnsigned {
    bool engaged;
    std::uint32_t value;
};

struct RangeBoundaryPoint {
    Node* containerNode;
    OptionalUnsigned offsetInContainer;
    Node* childBeforeBoundary;
};

struct Range {
    std::uint32_t refCount;
    Node* ownerDocument;
    RangeBoundaryPoint start;
    RangeBoundaryPoint end;
};

struct RangeException {
    std::int32_t code;
    NKWebKit::WtfAbi::StringImpl* message;
};

struct ExceptionOrVoid {
    union {
        RangeException exception;
    };
    bool hasValue;
};

struct ExceptionOrInt16 {
    union {
        std::int16_t value;
        RangeException exception;
    };
    bool hasValue;
};

struct ExceptionOrBool {
    union {
        bool value;
        RangeException exception;
    };
    bool hasValue;
};

static_assert(sizeof(CharacterData) == 0x58);
static_assert(alignof(CharacterData) == 8);
static_assert(sizeof(Node) == 0x50);

static_assert(sizeof(OptionalUnsigned) == 8);
static_assert(alignof(OptionalUnsigned) == 4);
static_assert(offsetof(OptionalUnsigned, engaged) == 0);
static_assert(offsetof(OptionalUnsigned, value) == 4);
static_assert(std::is_trivially_copyable_v<OptionalUnsigned>);

static_assert(sizeof(RangeBoundaryPoint) == 24);
static_assert(alignof(RangeBoundaryPoint) == 8);
static_assert(offsetof(RangeBoundaryPoint, containerNode) == 0);
static_assert(offsetof(RangeBoundaryPoint, offsetInContainer) == 8);
static_assert(offsetof(RangeBoundaryPoint, childBeforeBoundary) == 16);
static_assert(std::is_trivially_copyable_v<RangeBoundaryPoint>);

static_assert(sizeof(Range) == 64);
static_assert(alignof(Range) == 8);
static_assert(offsetof(Range, refCount) == 0);
static_assert(offsetof(Range, ownerDocument) == 8);
static_assert(offsetof(Range, start) == 16);
static_assert(offsetof(Range, end) == 40);
static_assert(std::is_standard_layout_v<Range>);
static_assert(std::is_trivially_copyable_v<Range>);

static_assert(sizeof(RangeException) == 16);
static_assert(alignof(RangeException) == 8);
static_assert(offsetof(RangeException, code) == 0);
static_assert(offsetof(RangeException, message) == 8);

static_assert(sizeof(ExceptionOrVoid) == 24);
static_assert(alignof(ExceptionOrVoid) == 8);
static_assert(offsetof(ExceptionOrVoid, exception) == 0);
static_assert(offsetof(ExceptionOrVoid, hasValue) == 16);
static_assert(std::is_trivially_copyable_v<ExceptionOrVoid>);

static_assert(sizeof(ExceptionOrInt16) == 24);
static_assert(alignof(ExceptionOrInt16) == 8);
static_assert(offsetof(ExceptionOrInt16, value) == 0);
static_assert(offsetof(ExceptionOrInt16, exception) == 0);
static_assert(offsetof(ExceptionOrInt16, hasValue) == 16);
static_assert(std::is_trivially_copyable_v<ExceptionOrInt16>);

static_assert(sizeof(ExceptionOrBool) == 24);
static_assert(alignof(ExceptionOrBool) == 8);
static_assert(offsetof(ExceptionOrBool, value) == 0);
static_assert(offsetof(ExceptionOrBool, exception) == 0);
static_assert(offsetof(ExceptionOrBool, hasValue) == 16);
static_assert(std::is_trivially_copyable_v<ExceptionOrBool>);

}  // namespace NKWebKit::WebCoreAbi
