/*
 * Copyright (C) 2006-2019 Apple Inc. All rights reserved.
 * Copyright (C) Research In Motion Limited 2009-2010. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL APPLE INC. OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
/*
 * Derived from Source/WebCore/platform/SharedBuffer.h@80f77e94c63ee7202eec3d4b5b1a021dd89011ba
 */

#pragma once

#include "prx/libSceNKWebKit/src/WtfMemoryTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace WebCore {

struct SharedBufferCharVector {
    char* buffer;
    std::uint32_t capacity;
    std::uint32_t size;
};

struct SharedBufferByteVector {
    std::uint8_t* buffer;
    std::uint32_t capacity;
    std::uint32_t size;
};

union SharedBufferDataSegmentStorage {
    SharedBufferCharVector vector;
    WTF::MappedFileData mappedFile;
};

struct SharedBufferDataSegment {
    mutable std::uint32_t m_refCount;
    SharedBufferDataSegmentStorage m_storage;
    std::uint8_t m_index;
};

struct SharedBufferDataSegmentVectorEntry {
    std::size_t beginPosition;
    SharedBufferDataSegment* segment;
};

struct SharedBufferDataSegmentVector {
    SharedBufferDataSegmentVectorEntry* buffer;
    std::uint32_t capacity;
    std::uint32_t size;
    SharedBufferDataSegmentVectorEntry inlineBuffer[1];
};

struct SharedBuffer {
    mutable std::uint32_t m_refCount;
    std::size_t m_size;
    mutable SharedBufferDataSegmentVector m_segments;
};

struct SharedBufferDataView {
    std::size_t m_positionWithinSegment;
    SharedBufferDataSegment* m_segment;
};

static_assert(std::is_standard_layout_v<SharedBufferCharVector>);
static_assert(sizeof(SharedBufferCharVector) == 16);
static_assert(alignof(SharedBufferCharVector) == 8);
static_assert(offsetof(SharedBufferCharVector, buffer) == 0);
static_assert(offsetof(SharedBufferCharVector, capacity) == 8);
static_assert(offsetof(SharedBufferCharVector, size) == 12);

static_assert(std::is_standard_layout_v<SharedBufferByteVector>);
static_assert(sizeof(SharedBufferByteVector) == 16);
static_assert(alignof(SharedBufferByteVector) == 8);
static_assert(offsetof(SharedBufferByteVector, buffer) == 0);
static_assert(offsetof(SharedBufferByteVector, capacity) == 8);
static_assert(offsetof(SharedBufferByteVector, size) == 12);

static_assert(std::is_standard_layout_v<SharedBufferDataSegment>);
static_assert(sizeof(SharedBufferDataSegment) == 32);
static_assert(alignof(SharedBufferDataSegment) == 8);
static_assert(offsetof(SharedBufferDataSegment, m_refCount) == 0);
static_assert(offsetof(SharedBufferDataSegment, m_storage) == 8);
static_assert(offsetof(SharedBufferDataSegment, m_index) == 24);

static_assert(std::is_standard_layout_v<SharedBufferDataSegmentVectorEntry>);
static_assert(sizeof(SharedBufferDataSegmentVectorEntry) == 16);
static_assert(alignof(SharedBufferDataSegmentVectorEntry) == 8);
static_assert(offsetof(SharedBufferDataSegmentVectorEntry, beginPosition) == 0);
static_assert(offsetof(SharedBufferDataSegmentVectorEntry, segment) == 8);

static_assert(std::is_standard_layout_v<SharedBufferDataSegmentVector>);
static_assert(sizeof(SharedBufferDataSegmentVector) == 32);
static_assert(alignof(SharedBufferDataSegmentVector) == 8);
static_assert(offsetof(SharedBufferDataSegmentVector, buffer) == 0);
static_assert(offsetof(SharedBufferDataSegmentVector, capacity) == 8);
static_assert(offsetof(SharedBufferDataSegmentVector, size) == 12);
static_assert(offsetof(SharedBufferDataSegmentVector, inlineBuffer) == 16);

static_assert(std::is_standard_layout_v<SharedBuffer>);
static_assert(sizeof(SharedBuffer) == 48);
static_assert(alignof(SharedBuffer) == 8);
static_assert(offsetof(SharedBuffer, m_refCount) == 0);
static_assert(offsetof(SharedBuffer, m_size) == 8);
static_assert(offsetof(SharedBuffer, m_segments) == 16);

static_assert(std::is_standard_layout_v<SharedBufferDataView>);
static_assert(sizeof(SharedBufferDataView) == 16);
static_assert(alignof(SharedBufferDataView) == 8);
static_assert(offsetof(SharedBufferDataView, m_positionWithinSegment) == 0);
static_assert(offsetof(SharedBufferDataView, m_segment) == 8);

}  // namespace WebCore
