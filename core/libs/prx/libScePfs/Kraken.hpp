#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

enum class KrakenStatus {
    Ok,
    UnsupportedCodec,
    InvalidStream,
};

constexpr std::size_t KrakenBlockSize = 0x40000;
constexpr std::size_t KrakenSubChunkSize = 0x20000;
constexpr unsigned KrakenMaxHuffBits = 11;
constexpr std::size_t KrakenHuffTableSize = 1u << KrakenMaxHuffBits;
constexpr unsigned KrakenMaxMultiArrayDepth = 4;

std::uint16_t ReadBe16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

std::uint32_t ReadBe24(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 16) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           static_cast<std::uint32_t>(p[2]);
}

std::uint32_t ReadBe32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

std::uint32_t KrakenCrc24(const std::uint8_t* data, std::size_t size) {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return (~crc) & 0xffffffu;
}

bool ReadVarint(const std::uint8_t*& p, const std::uint8_t* end, std::uint32_t& out) {
    std::uint32_t value = 0;
    unsigned shift = 0;
    while (p < end && shift < 28) {
        const std::uint8_t byte = *p++;
        value |= static_cast<std::uint32_t>(byte & 0x7fu) << shift;
        if ((byte & 0x80u) == 0) {
            out = value;
            return true;
        }
        shift += 7;
    }
    return false;
}

struct KrakenHuffTable {
    std::array<std::uint8_t, KrakenHuffTableSize> symbols{};
    std::array<std::uint8_t, KrakenHuffTableSize> lengths{};
};

bool BuildKrakenHuffTable(const std::array<std::uint8_t, 256>& codeLengths, KrakenHuffTable& table) {
    std::array<std::uint32_t, KrakenMaxHuffBits + 1> counts{};
    std::uint32_t totalSymbols = 0;
    std::uint8_t singleSymbol = 0;
    for (std::size_t sym = 0; sym < 256; ++sym) {
        const std::uint8_t len = codeLengths[sym];
        if (len > KrakenMaxHuffBits) return false;
        if (len != 0) {
            ++counts[len];
            ++totalSymbols;
            singleSymbol = static_cast<std::uint8_t>(sym);
        }
    }
    if (totalSymbols == 0) return false;
    if (totalSymbols == 1 && codeLengths[singleSymbol] == 1) {
        table.symbols.fill(singleSymbol);
        table.lengths.fill(1);
        return true;
    }
    std::uint32_t weight = 0;
    for (unsigned len = 1; len <= KrakenMaxHuffBits; ++len) {
        weight += counts[len] << (KrakenMaxHuffBits - len);
    }
    if (weight != KrakenHuffTableSize) return false;

    std::array<std::uint32_t, KrakenMaxHuffBits + 1> nextCode{};
    std::uint32_t code = 0;
    for (unsigned len = 1; len <= KrakenMaxHuffBits; ++len) {
        code = (code + counts[len - 1]) << 1;
        nextCode[len] = code;
    }
    for (std::size_t sym = 0; sym < 256; ++sym) {
        const std::uint8_t len = codeLengths[sym];
        if (len == 0) continue;
        const std::uint32_t c = nextCode[len]++;
        const std::size_t shift = KrakenMaxHuffBits - len;
        const std::size_t base = static_cast<std::size_t>(c) << shift;
        const std::size_t span = std::size_t{1} << shift;
        if (base + span > KrakenHuffTableSize) return false;
        for (std::size_t i = 0; i < span; ++i) {
            table.symbols[base + i] = static_cast<std::uint8_t>(sym);
            table.lengths[base + i] = len;
        }
    }
    return true;
}

class ForwardBitReader {
public:
    ForwardBitReader(const std::uint8_t* start, const std::uint8_t* end)
        : cur_(start), end_(end) {}

    bool ReadBits(unsigned count, std::uint32_t& out) {
        Refill();
        if (count == 0 || count > 24 || bits_ < count) return false;
        out = static_cast<std::uint32_t>(buf_ >> (64 - count));
        buf_ <<= count;
        bits_ -= count;
        bitsRead_ += count;
        return true;
    }

    bool DecodeSymbol(const KrakenHuffTable& table, std::uint8_t& out) {
        Refill();
        if (bits_ == 0) return false;
        const std::uint32_t peek = static_cast<std::uint32_t>((buf_ >> (64 - KrakenMaxHuffBits)) & (KrakenHuffTableSize - 1));
        const std::uint8_t len = table.lengths[peek];
        if (len == 0 || len > bits_) return false;
        out = table.symbols[peek];
        buf_ <<= len;
        bits_ -= len;
        bitsRead_ += len;
        return true;
    }

    std::size_t BytesConsumed() const {
        return (bitsRead_ + 7u) / 8u;
    }

    bool ValidEnd() const {
        return cur_ == end_ && bits_ < 8;
    }

private:
    void Refill() {
        while (bits_ <= 56 && cur_ < end_) {
            buf_ |= static_cast<std::uint64_t>(*cur_++) << (56 - bits_);
            bits_ += 8;
        }
    }

    const std::uint8_t* cur_;
    const std::uint8_t* end_;
    std::uint64_t buf_ = 0;
    unsigned bits_ = 0;
    std::size_t bitsRead_ = 0;
};

class BackwardBitReader {
public:
    BackwardBitReader(const std::uint8_t* start, const std::uint8_t* end)
        : start_(start), cur_(end) {}

    bool DecodeSymbol(const KrakenHuffTable& table, std::uint8_t& out) {
        Refill();
        if (bits_ == 0) return false;
        const std::uint32_t peek = static_cast<std::uint32_t>((buf_ >> (64 - KrakenMaxHuffBits)) & (KrakenHuffTableSize - 1));
        const std::uint8_t len = table.lengths[peek];
        if (len == 0 || len > bits_) return false;
        out = table.symbols[peek];
        buf_ <<= len;
        bits_ -= len;
        return true;
    }

    bool ValidEnd() const {
        return cur_ == start_ && bits_ < 8;
    }

private:
    void Refill() {
        while (bits_ <= 56 && cur_ > start_) {
            buf_ |= static_cast<std::uint64_t>(*--cur_) << (56 - bits_);
            bits_ += 8;
        }
    }

    const std::uint8_t* start_;
    const std::uint8_t* cur_;
    std::uint64_t buf_ = 0;
    unsigned bits_ = 0;
};

bool ParseKrakenHuffTable(const std::uint8_t*& p, const std::uint8_t* end, KrakenHuffTable& table,
                          bool& isSingleSymbol, std::uint8_t& singleSymbol) {
    isSingleSymbol = false;
    singleSymbol = 0;
    const std::uint8_t* start = p;
    ForwardBitReader reader(start, end);
    std::uint32_t useNew = 0;
    std::uint32_t golombMode = 0;
    std::uint32_t numSyms = 0;
    if (!reader.ReadBits(1, useNew) || useNew != 0) return false;
    if (!reader.ReadBits(1, golombMode) || golombMode != 0) return false;
    if (!reader.ReadBits(8, numSyms) || numSyms == 0) return false;

    if (numSyms == 1) {
        std::uint32_t sym = 0;
        if (!reader.ReadBits(8, sym) || !reader.ValidEnd()) return false;
        isSingleSymbol = true;
        singleSymbol = static_cast<std::uint8_t>(sym);
        p = end;
        return true;
    }

    std::array<std::uint8_t, 256> codeLengths{};
    for (std::uint32_t i = 0; i < numSyms; ++i) {
        std::uint32_t sym = 0;
        std::uint32_t len = 0;
        if (!reader.ReadBits(8, sym) || !reader.ReadBits(4, len)) return false;
        if (len == 0 || len > KrakenMaxHuffBits || codeLengths[sym] != 0) return false;
        codeLengths[sym] = static_cast<std::uint8_t>(len);
    }
    const std::size_t consumed = reader.BytesConsumed();
    if (consumed > static_cast<std::size_t>(end - start)) return false;
    p = start + consumed;
    return BuildKrakenHuffTable(codeLengths, table);
}

bool DecodeEntropyStream(const std::uint8_t*& p, const std::uint8_t* end, std::vector<std::uint8_t>& out,
                         std::size_t maxOutLen, unsigned depth = 0) {
    if (p >= end || depth > KrakenMaxMultiArrayDepth) return false;
    const std::uint8_t b0 = *p++;
    const unsigned type = (b0 >> 4) & 7u;
    const bool shortForm = (b0 & 0x80u) != 0;

    if (type == 1 || type == 2) {
        std::size_t decodedLen = 0;
        std::size_t compLen = 0;
        if (shortForm) {
            if (end - p < 2) return false;
            const std::uint32_t v = (static_cast<std::uint32_t>(b0 & 0x0fu) << 16) |
                                    (static_cast<std::uint32_t>(p[0]) << 8) |
                                    static_cast<std::uint32_t>(p[1]);
            p += 2;
            decodedLen = static_cast<std::size_t>((v >> 10) & 0x3ffu) + 1u;
            compLen = static_cast<std::size_t>(v & 0x3ffu);
        } else {
            if (end - p < 4) return false;
            const std::uint32_t word = ReadBe32(p);
            p += 4;
            decodedLen = ((static_cast<std::size_t>(b0 & 0x0fu) << 14) |
                          static_cast<std::size_t>((word >> 18) & 0x3fffu)) + 1u;
            compLen = static_cast<std::size_t>(word & 0x3ffffu);
        }
        if (decodedLen > maxOutLen || static_cast<std::size_t>(end - p) < compLen) return false;
        out.resize(decodedLen);
        const std::uint8_t* streamCur = p;
        const std::uint8_t* streamEnd = p + compLen;
        p += compLen;

        KrakenHuffTable table{};
        bool isSingleSymbol = false;
        std::uint8_t singleSymbol = 0;
        if (!ParseKrakenHuffTable(streamCur, streamEnd, table, isSingleSymbol, singleSymbol)) return false;
        if (isSingleSymbol) {
            std::fill(out.begin(), out.end(), singleSymbol);
            return true;
        }

        if (type == 1) {
            ForwardBitReader reader(streamCur, streamEnd);
            for (std::size_t i = 0; i < decodedLen; ++i) {
                if (!reader.DecodeSymbol(table, out[i])) return false;
            }
            return reader.ValidEnd();
        }

        if (streamEnd - streamCur < 4) return false;
        const std::size_t s0Len = ReadBe16(streamCur);
        const std::size_t s1Len = ReadBe16(streamCur + 2);
        streamCur += 4;
        const std::size_t remaining = static_cast<std::size_t>(streamEnd - streamCur);
        if (s0Len > remaining || s1Len > remaining - s0Len) return false;
        const std::uint8_t* s0 = streamCur;
        const std::uint8_t* s1 = s0 + s0Len;
        const std::uint8_t* s2 = s1 + s1Len;

        const std::size_t n0 = decodedLen / 3;
        const std::size_t n1 = (decodedLen - n0) / 2;
        const std::size_t n2 = decodedLen - n0 - n1;

        ForwardBitReader r0(s0, s1);
        for (std::size_t i = 0; i < n0; ++i) {
            if (!r0.DecodeSymbol(table, out[i])) return false;
        }
        BackwardBitReader r1(s1, s2);
        for (std::size_t i = 0; i < n1; ++i) {
            if (!r1.DecodeSymbol(table, out[n0 + i])) return false;
        }
        ForwardBitReader r2(s2, streamEnd);
        for (std::size_t i = 0; i < n2; ++i) {
            if (!r2.DecodeSymbol(table, out[n0 + n1 + i])) return false;
        }
        return r0.ValidEnd() && r1.ValidEnd() && r2.ValidEnd();
    }

    std::size_t decodedLen = 0;
    if (shortForm) {
        if (p >= end) return false;
        decodedLen = (static_cast<std::size_t>(b0 & 0x0fu) << 8) | *p++;
    } else {
        if (end - p < 2) return false;
        decodedLen = (static_cast<std::size_t>(b0 & 0x0fu) << 16) |
                     (static_cast<std::size_t>(p[0]) << 8) |
                     static_cast<std::size_t>(p[1]);
        p += 2;
    }
    if (decodedLen > maxOutLen) return false;
    out.resize(decodedLen);

    if (type == 0) {
        if (static_cast<std::size_t>(end - p) < decodedLen) return false;
        if (decodedLen != 0) std::memcpy(out.data(), p, decodedLen);
        p += decodedLen;
        return true;
    }

    if (type == 5) {
        if (p >= end) return false;
        const std::uint8_t fill = *p++;
        std::fill(out.begin(), out.end(), fill);
        return true;
    }

    if (type == 6) {
        if (p >= end) return false;
        const std::size_t count = *p++;
        if (count == 0) return false;
        std::size_t written = 0;
        std::vector<std::uint8_t> part;
        for (std::size_t i = 0; i < count; ++i) {
            if (!DecodeEntropyStream(p, end, part, decodedLen - written, depth + 1)) return false;
            if (!part.empty()) {
                std::memcpy(out.data() + written, part.data(), part.size());
                written += part.size();
            }
        }
        return written == decodedLen;
    }

    return false;
}

bool ProcessKrakenLzRuns(unsigned litMode, const std::vector<std::uint8_t>& litBuf,
                         const std::vector<std::uint8_t>& cmdBuf, const std::vector<std::uint8_t>& offsBuf,
                         const std::uint8_t* extraCur, const std::uint8_t* extraEnd,
                         std::uint8_t* dst, std::size_t dstPos, std::size_t quantumOutLen,
                         std::size_t historyFloor) {
    std::array<std::int64_t, 3> recent{-8, -8, -8};
    std::size_t out = dstPos;
    const std::size_t quantumEnd = dstPos + quantumOutLen;
    const std::int64_t floorPos = static_cast<std::int64_t>(historyFloor);
    std::size_t litPos = 0;
    std::size_t offsPos = 0;

    auto emitLiterals = [&](std::size_t count) -> bool {
        if (count > litBuf.size() - litPos || count > quantumEnd - out) return false;
        if (litMode == 0) {
            if (count != 0) std::memcpy(dst + out, litBuf.data() + litPos, count);
        } else {
            const std::int64_t delta = recent[0];
            for (std::size_t i = 0; i < count; ++i) {
                const std::int64_t ref = static_cast<std::int64_t>(out + i) + delta;
                if (ref < floorPos) return false;
                dst[out + i] = static_cast<std::uint8_t>(litBuf[litPos + i] + dst[static_cast<std::size_t>(ref)]);
            }
        }
        out += count;
        litPos += count;
        return true;
    };

    for (std::size_t cmdIdx = 0; cmdIdx < cmdBuf.size(); ++cmdIdx) {
        if (out == quantumEnd) return false;
        const std::uint8_t cmd = cmdBuf[cmdIdx];
        std::uint32_t litLen = cmd & 3u;
        if (litLen == 3u) {
            std::uint32_t extra = 0;
            if (!ReadVarint(extraCur, extraEnd, extra)) return false;
            if (extra > quantumEnd - out - litLen) return false;
            litLen += extra;
        }
        if (!emitLiterals(litLen)) return false;
        if (out == quantumEnd) {
            if (cmdIdx + 1 != cmdBuf.size()) return false;
            break;
        }

        std::uint32_t matchLen = ((cmd >> 2) & 0x0fu) + 2u;
        if (((cmd >> 2) & 0x0fu) == 0x0fu) {
            std::uint32_t extra = 0;
            if (!ReadVarint(extraCur, extraEnd, extra)) return false;
            if (extra > quantumEnd - out - matchLen) return false;
            matchLen += extra;
        }

        const unsigned offsIdx = cmd >> 6;
        std::int64_t matchOffs = 0;
        if (offsIdx < 3u) {
            matchOffs = recent[offsIdx];
            if (offsIdx == 1u) {
                recent[1] = recent[0];
                recent[0] = matchOffs;
            } else if (offsIdx == 2u) {
                recent[2] = recent[1];
                recent[1] = recent[0];
                recent[0] = matchOffs;
            }
        } else {
            if (offsPos >= offsBuf.size()) return false;
            const std::uint8_t hi = offsBuf[offsPos++];
            std::uint32_t dist = 0;
            if (hi < 0xf0u) {
                if (extraCur >= extraEnd) return false;
                dist = (static_cast<std::uint32_t>(hi) << 8) | static_cast<std::uint32_t>(*extraCur++);
                ++dist;
            } else {
                const unsigned extraBytes = (hi & 0x0fu) + 1u;
                if (extraBytes > 4u || static_cast<std::size_t>(extraEnd - extraCur) < extraBytes) return false;
                for (unsigned i = 0; i < extraBytes; ++i) {
                    dist = (dist << 8) | static_cast<std::uint32_t>(*extraCur++);
                }
                if (dist == 0) return false;
            }
            matchOffs = -static_cast<std::int64_t>(dist);
            recent[2] = recent[1];
            recent[1] = recent[0];
            recent[0] = matchOffs;
        }

        if (matchLen > quantumEnd - out) return false;
        const std::int64_t matchStart = static_cast<std::int64_t>(out) + matchOffs;
        if (matchStart < floorPos) return false;
        for (std::size_t i = 0; i < matchLen; ++i) {
            dst[out + i] = dst[static_cast<std::size_t>(matchStart) + i];
        }
        out += matchLen;
    }

    if (out < quantumEnd) {
        if (!emitLiterals(quantumEnd - out)) return false;
    }
    return out == quantumEnd && litPos == litBuf.size() && offsPos == offsBuf.size() && extraCur == extraEnd;
}

bool DecodeKrakenEntropyOnly(const std::uint8_t* src, std::size_t srcLen,
                             std::uint8_t* dst, std::size_t dstPos, std::size_t outLen) {
    if (outLen == 0) return srcLen == 0;
    if (!src || !dst || srcLen == 0) return false;
    const std::uint8_t* p = src;
    const std::uint8_t* end = src + srcLen;
    std::vector<std::uint8_t> decoded;
    if (!DecodeEntropyStream(p, end, decoded, outLen)) return false;
    if (decoded.size() != outLen || p != end) return false;
    std::memcpy(dst + dstPos, decoded.data(), outLen);
    return true;
}

bool DecodeKrakenNewLz(unsigned litMode, const std::uint8_t* src, std::size_t srcLen,
                       std::uint8_t* dst, std::size_t dstPos, std::size_t outLen,
                       std::size_t historyFloor) {
    if (outLen == 0) return srcLen == 0;
    if (!src || !dst || srcLen == 0 || litMode > 1u || historyFloor > dstPos) return false;
    const std::uint8_t* p = src;
    const std::uint8_t* end = src + srcLen;
    std::vector<std::uint8_t> litBuf;
    std::vector<std::uint8_t> cmdBuf;
    std::vector<std::uint8_t> offsBuf;
    if (!DecodeEntropyStream(p, end, litBuf, outLen)) return false;
    if (!DecodeEntropyStream(p, end, cmdBuf, outLen)) return false;
    if (!DecodeEntropyStream(p, end, offsBuf, outLen)) return false;
    return ProcessKrakenLzRuns(litMode, litBuf, cmdBuf, offsBuf, p, end, dst, dstPos, outLen, historyFloor);
}

bool DecodeKrakenSubChunk(const std::uint8_t*& qCur, const std::uint8_t* qEnd,
                          std::uint8_t* dst, std::size_t dstPos, std::size_t subOutLen,
                          std::size_t historyFloor) {
    if (qEnd - qCur < 3) return false;
    const std::uint32_t subHdr = ReadBe24(qCur);
    qCur += 3;
    const std::uint32_t subSizeField = subHdr & 0x3ffffu;

    if (subSizeField == 0x3ffffu) {
        const std::uint32_t special = subHdr >> 18;
        if (special == 1u) {
            if (qCur >= qEnd) return false;
            std::memset(dst + dstPos, *qCur++, subOutLen);
            return true;
        }
        if (special == 0u) {
            std::uint32_t dist = 0;
            if (!ReadVarint(qCur, qEnd, dist) || dist == 0 || dist > dstPos - historyFloor) {
                return false;
            }
            for (std::size_t i = 0; i < subOutLen; ++i) {
                dst[dstPos + i] = dst[dstPos - dist + i];
            }
            return true;
        }
        return false;
    }

    const std::uint32_t subFlags = subHdr >> 18;
    if ((subFlags >> 4) != 0) return false;
    const std::size_t subCompSize = static_cast<std::size_t>(subSizeField) + 1u;
    if (static_cast<std::size_t>(qEnd - qCur) < subCompSize) return false;
    const std::uint8_t* subSrc = qCur;
    qCur += subCompSize;

    const bool subStored = (subFlags & 0x8u) != 0 || (subFlags == 0u && subCompSize == subOutLen);
    if (subStored) {
        if (subCompSize != subOutLen) return false;
        std::memcpy(dst + dstPos, subSrc, subOutLen);
        return true;
    }
    if (subFlags == 0u && subCompSize == 1u) {
        std::memset(dst + dstPos, subSrc[0], subOutLen);
        return true;
    }

    const unsigned subMode = subFlags & 0x3u;
    const bool subRestart = (subFlags & 0x4u) != 0;
    const std::size_t subHistoryFloor = subRestart ? dstPos : historyFloor;
    if (subMode == 2u) {
        return DecodeKrakenEntropyOnly(subSrc, subCompSize, dst, dstPos, subOutLen);
    }
    if (subMode <= 1u) {
        return DecodeKrakenNewLz(subMode, subSrc, subCompSize, dst, dstPos, subOutLen, subHistoryFloor);
    }
    return false;
}

KrakenStatus KrakenDecompress(const std::uint8_t* src, std::size_t srcLen,
                              std::uint8_t* dst, std::size_t dstPos, std::size_t dstLen,
                              std::size_t historyFloor) {
    if (dstLen == 0) return srcLen == 0 ? KrakenStatus::Ok : KrakenStatus::InvalidStream;
    if (!src || !dst || srcLen < 2 || dstLen > KrakenBlockSize || historyFloor > dstPos) {
        return KrakenStatus::InvalidStream;
    }

    const std::uint8_t* p = src;
    const std::uint8_t* end = src + srcLen;
    const std::size_t dstEnd = dstPos + dstLen;

    while (dstPos < dstEnd) {
        if (end - p < 2) return KrakenStatus::InvalidStream;
        const std::uint8_t b0 = *p++;
        const std::uint8_t b1 = *p++;
        if ((b0 & 0x0fu) != 0x0cu || (b0 & 0x80u) == 0 || (b0 & 0x10u) != 0) {
            return KrakenStatus::InvalidStream;
        }
        const bool uncompressedBlock = (b0 & 0x20u) != 0;
        if ((b0 & 0x40u) != 0) historyFloor = dstPos;
        const std::uint8_t decoderType = b1 & 0x7fu;
        const bool useChecksums = (b1 & 0x80u) != 0;
        const std::size_t blockOutLen = std::min(KrakenBlockSize, dstEnd - dstPos);

        if (uncompressedBlock) {
            if (static_cast<std::size_t>(end - p) < blockOutLen) return KrakenStatus::InvalidStream;
            std::memcpy(dst + dstPos, p, blockOutLen);
            p += blockOutLen;
            dstPos += blockOutLen;
            continue;
        }

        if (decoderType != 6u) return KrakenStatus::UnsupportedCodec;

        const std::size_t quantumOutLen = blockOutLen;
        if (end - p < 3) return KrakenStatus::InvalidStream;
        const std::uint32_t v = ReadBe24(p);
        p += 3;
        const std::uint32_t sizeField = v & 0x3ffffu;

        if (sizeField == 0x3ffffu) {
            const std::uint32_t special = v >> 18;
            if (special == 1u) {
                if (p >= end) return KrakenStatus::InvalidStream;
                std::memset(dst + dstPos, *p++, quantumOutLen);
                dstPos += quantumOutLen;
                continue;
            }
            if (special == 0u) {
                std::uint32_t dist = 0;
                if (!ReadVarint(p, end, dist) || dist == 0 || dist > dstPos - historyFloor) {
                    return KrakenStatus::InvalidStream;
                }
                for (std::size_t i = 0; i < quantumOutLen; ++i) {
                    dst[dstPos + i] = dst[dstPos - dist + i];
                }
                dstPos += quantumOutLen;
                continue;
            }
            return KrakenStatus::InvalidStream;
        }

        if ((v >> 20) != 0) return KrakenStatus::InvalidStream;
        const std::size_t compSize = static_cast<std::size_t>(sizeField) + 1u;
        std::uint32_t expectedCrc = 0;
        if (useChecksums) {
            if (end - p < 3) return KrakenStatus::InvalidStream;
            expectedCrc = ReadBe24(p);
            p += 3;
        }
        if (static_cast<std::size_t>(end - p) < compSize) return KrakenStatus::InvalidStream;
        if (useChecksums && KrakenCrc24(p, compSize) != expectedCrc) {
            return KrakenStatus::InvalidStream;
        }

        if (compSize == quantumOutLen) {
            std::memcpy(dst + dstPos, p, quantumOutLen);
            p += compSize;
            dstPos += quantumOutLen;
            continue;
        }
        if (compSize == 1u) {
            std::memset(dst + dstPos, p[0], quantumOutLen);
            p += compSize;
            dstPos += quantumOutLen;
            continue;
        }

        const std::uint8_t* qCur = p;
        const std::uint8_t* qEnd = p + compSize;
        p += compSize;
        const std::size_t quantumEnd = dstPos + quantumOutLen;
        while (dstPos < quantumEnd) {
            const std::size_t subOutLen = std::min(KrakenSubChunkSize, quantumEnd - dstPos);
            if (!DecodeKrakenSubChunk(qCur, qEnd, dst, dstPos, subOutLen, historyFloor)) {
                return KrakenStatus::InvalidStream;
            }
            dstPos += subOutLen;
        }
        if (qCur != qEnd) return KrakenStatus::InvalidStream;
    }

    return p == end ? KrakenStatus::Ok : KrakenStatus::InvalidStream;
}

}
