#pragma once

#include <algorithm>
#include <array>
#include <bit>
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
constexpr unsigned KrakenMaxEntropyDepth = 8;

inline std::uint16_t ReadLe16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[0]) |
                                      (static_cast<std::uint16_t>(p[1]) << 8));
}

inline std::uint32_t ReadLe24(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16);
}

inline std::uint16_t ReadBe16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

inline std::uint32_t ReadBe24(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 16) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           static_cast<std::uint32_t>(p[2]);
}

inline std::uint32_t ReadBe32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

inline unsigned BitScanReverse32(std::uint32_t x) {
    return 31u - static_cast<unsigned>(std::countl_zero(x));
}

inline unsigned BitScanForward32(std::uint32_t x) {
    return static_cast<unsigned>(std::countr_zero(x));
}

inline unsigned CountLeadingZeros32(std::uint32_t x) {
    return static_cast<unsigned>(std::countl_zero(x));
}

struct KrakenBitReader {
    const std::uint8_t* p = nullptr;
    const std::uint8_t* pEnd = nullptr;
    std::uint32_t bits = 0;
    int bitpos = 24;

    void InitForward(const std::uint8_t* start, const std::uint8_t* end) {
        p = start;
        pEnd = end;
        bits = 0;
        bitpos = 24;
        Refill();
    }

    void InitBackward(const std::uint8_t* start, const std::uint8_t* end) {
        p = end;
        pEnd = start;
        bits = 0;
        bitpos = 24;
        RefillBackward();
    }

    void Refill() {
        while (bitpos > 0) {
            const std::uint32_t byte = (p < pEnd) ? static_cast<std::uint32_t>(*p) : 0u;
            bits |= byte << bitpos;
            bitpos -= 8;
            ++p;
        }
    }

    void RefillBackward() {
        while (bitpos > 0) {
            --p;
            const std::uint32_t byte = (p >= pEnd) ? static_cast<std::uint32_t>(*p) : 0u;
            bits |= byte << bitpos;
            bitpos -= 8;
        }
    }

    std::uint32_t ReadBit() {
        Refill();
        const std::uint32_t r = bits >> 31;
        bits <<= 1;
        ++bitpos;
        return r;
    }

    std::uint32_t ReadBitNoRefill() {
        const std::uint32_t r = bits >> 31;
        bits <<= 1;
        ++bitpos;
        return r;
    }

    std::uint32_t ReadBitsNoRefill(int n) {
        const std::uint32_t r = bits >> (32 - n);
        bits <<= n;
        bitpos += n;
        return r;
    }

    std::uint32_t ReadBitsNoRefillZero(int n) {
        if (n == 0) return 0;
        const std::uint32_t r = bits >> (32 - n);
        bits <<= n;
        bitpos += n;
        return r;
    }

    std::uint32_t ReadMoreThan24Bits(int n) {
        std::uint32_t rv = 0;
        if (n <= 24) {
            rv = ReadBitsNoRefillZero(n);
        } else {
            rv = ReadBitsNoRefill(24) << (n - 24);
            Refill();
            rv += ReadBitsNoRefill(n - 24);
        }
        Refill();
        return rv;
    }

    std::uint32_t ReadMoreThan24BitsBackward(int n) {
        std::uint32_t rv = 0;
        if (n <= 24) {
            rv = ReadBitsNoRefillZero(n);
        } else {
            rv = ReadBitsNoRefill(24) << (n - 24);
            RefillBackward();
            rv += ReadBitsNoRefill(n - 24);
        }
        RefillBackward();
        return rv;
    }

    std::uint32_t ReadDistance(std::uint32_t v) {
        std::uint32_t rv = 0;
        if (v < 0xf0u) {
            const unsigned n = (v >> 4) + 4u;
            const std::uint32_t w = std::rotl(bits | 1u, static_cast<int>(n));
            bitpos += static_cast<int>(n);
            const std::uint32_t m = (2u << n) - 1u;
            bits = w & ~m;
            rv = ((w & m) << 4) + (v & 0x0fu) - 248u;
        } else {
            const unsigned n = v - 0xf0u + 4u;
            const std::uint32_t w = std::rotl(bits | 1u, static_cast<int>(n));
            bitpos += static_cast<int>(n);
            const std::uint32_t m = (2u << n) - 1u;
            bits = w & ~m;
            rv = 8322816u + ((w & m) << 12);
            Refill();
            rv += bits >> 20;
            bitpos += 12;
            bits <<= 12;
        }
        Refill();
        return rv;
    }

    std::uint32_t ReadDistanceBackward(std::uint32_t v) {
        std::uint32_t rv = 0;
        if (v < 0xf0u) {
            const unsigned n = (v >> 4) + 4u;
            const std::uint32_t w = std::rotl(bits | 1u, static_cast<int>(n));
            bitpos += static_cast<int>(n);
            const std::uint32_t m = (2u << n) - 1u;
            bits = w & ~m;
            rv = ((w & m) << 4) + (v & 0x0fu) - 248u;
        } else {
            const unsigned n = v - 0xf0u + 4u;
            const std::uint32_t w = std::rotl(bits | 1u, static_cast<int>(n));
            bitpos += static_cast<int>(n);
            const std::uint32_t m = (2u << n) - 1u;
            bits = w & ~m;
            rv = 8322816u + ((w & m) << 12);
            RefillBackward();
            rv += bits >> 20;
            bitpos += 12;
            bits <<= 12;
        }
        RefillBackward();
        return rv;
    }

    bool ReadLength(std::uint32_t& out) {
        if (bits == 0) return false;
        int n = static_cast<int>(CountLeadingZeros32(bits));
        if (n > 12) return false;
        bitpos += n;
        bits <<= n;
        Refill();
        n += 7;
        bitpos += n;
        out = (bits >> (32 - n)) - 64u;
        bits <<= n;
        Refill();
        return true;
    }

    bool ReadLengthBackward(std::uint32_t& out) {
        if (bits == 0) return false;
        int n = static_cast<int>(CountLeadingZeros32(bits));
        if (n > 12) return false;
        bitpos += n;
        bits <<= n;
        RefillBackward();
        n += 7;
        bitpos += n;
        out = (bits >> (32 - n)) - 64u;
        bits <<= n;
        RefillBackward();
        return true;
    }

    int ReadFluff(int numSymbols) {
        if (numSymbols == 256) return 0;
        int x = 257 - numSymbols;
        if (x > numSymbols) x = numSymbols;
        x *= 2;
        const int y = static_cast<int>(BitScanReverse32(static_cast<std::uint32_t>(x - 1))) + 1;
        const std::uint32_t v = bits >> (32 - y);
        const std::uint32_t z = (1u << y) - static_cast<std::uint32_t>(x);
        if ((v >> 1) >= z) {
            bits <<= y;
            bitpos += y;
            return static_cast<int>(v - z);
        }
        bits <<= (y - 1);
        bitpos += (y - 1);
        return static_cast<int>(v >> 1);
    }

    const std::uint8_t* ByteAlignedEndForward() const {
        return p - ((24 - bitpos) / 8);
    }

    std::ptrdiff_t SeamForward() const {
        return -((24 - bitpos) >> 3);
    }

    std::ptrdiff_t SeamBackward() const {
        return (24 - bitpos) >> 3;
    }
};

struct KrakenRiceReader {
    const std::uint8_t* p = nullptr;
    const std::uint8_t* pEnd = nullptr;
    unsigned bitpos = 0;

    bool DecodeUnaryLengths(std::uint8_t* dst, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            std::uint32_t run = 0;
            for (;;) {
                if (p >= pEnd) return false;
                const std::uint8_t bit = static_cast<std::uint8_t>((*p >> (7u - bitpos)) & 1u);
                ++bitpos;
                if (bitpos == 8u) {
                    bitpos = 0;
                    ++p;
                }
                if (bit != 0) break;
                ++run;
                if (run > 255u) return false;
            }
            dst[i] = static_cast<std::uint8_t>(run);
        }
        return true;
    }

    bool DecodeExtraBits(std::uint8_t* dst, std::size_t count, unsigned bitCount) {
        if (bitCount == 0) return true;
        if (bitCount > 3u) return false;
        const std::size_t bitsNeeded = bitpos + static_cast<std::size_t>(bitCount) * count;
        const std::size_t bytesNeeded = (bitsNeeded + 7u) >> 3;
        if (p > pEnd || bytesNeeded > static_cast<std::size_t>(pEnd - p)) return false;
        for (std::size_t i = 0; i < count; ++i) {
            std::uint32_t extra = 0;
            for (unsigned b = 0; b < bitCount; ++b) {
                const std::uint32_t bit = (*p >> (7u - bitpos)) & 1u;
                extra = (extra << 1) | bit;
                ++bitpos;
                if (bitpos == 8u) {
                    bitpos = 0;
                    ++p;
                }
            }
            const std::uint32_t combined = (static_cast<std::uint32_t>(dst[i]) << bitCount) | extra;
            if (combined > 255u) return false;
            dst[i] = static_cast<std::uint8_t>(combined);
        }
        return true;
    }
};

struct KrakenHuffRange {
    std::uint16_t symbol = 0;
    std::uint16_t num = 0;
};

int HuffConvertToRanges(KrakenHuffRange* range, int numSymbols, int pCount,
                        const std::uint8_t* symlen, KrakenBitReader& bits) {
    const int numRanges = pCount >> 1;
    if (numRanges < 0 || numRanges >= 128) return -1;
    int symIdx = 0;
    if ((pCount & 1) != 0) {
        bits.Refill();
        const int v = *symlen++;
        if (v >= 8) return -1;
        symIdx = static_cast<int>(bits.ReadBitsNoRefill(v + 1)) + (1 << (v + 1)) - 1;
    }
    int symsUsed = 0;
    for (int i = 0; i < numRanges; ++i) {
        bits.Refill();
        const int v0 = symlen[0];
        if (v0 >= 9) return -1;
        const int num = static_cast<int>(bits.ReadBitsNoRefillZero(v0)) + (1 << v0);
        const int v1 = symlen[1];
        if (v1 >= 8) return -1;
        const int space = static_cast<int>(bits.ReadBitsNoRefill(v1 + 1)) + (1 << (v1 + 1)) - 1;
        range[i].symbol = static_cast<std::uint16_t>(symIdx);
        range[i].num = static_cast<std::uint16_t>(num);
        symsUsed += num;
        symIdx += num + space;
        symlen += 2;
    }
    if (symIdx >= 256 || symsUsed >= numSymbols || symIdx + numSymbols - symsUsed > 256) return -1;
    range[numRanges].symbol = static_cast<std::uint16_t>(symIdx);
    range[numRanges].num = static_cast<std::uint16_t>(numSymbols - symsUsed);
    return numRanges + 1;
}

int HuffReadCodeLengthsOld(KrakenBitReader& bits, std::uint8_t* syms, std::uint32_t* codePrefix) {
    if (bits.ReadBitNoRefill() != 0) {
        int sym = 0;
        int numSymbols = 0;
        int avgBitsX4 = 32;
        const int forcedBits = static_cast<int>(bits.ReadBitsNoRefill(2));
        const std::uint32_t thres = 1u << (31u - (20u >> forcedBits));
        bool skipInitialZeros = bits.ReadBit() != 0;
        do {
            if (!skipInitialZeros) {
                if ((bits.bits & 0xff000000u) == 0) return -1;
                const int lz = static_cast<int>(CountLeadingZeros32(bits.bits));
                sym += static_cast<int>(bits.ReadBitsNoRefill(2 * (lz + 1))) - 2 + 1;
                if (sym >= 256) break;
            }
            skipInitialZeros = false;
            bits.Refill();
            if ((bits.bits & 0xff000000u) == 0) return -1;
            const int lzCount = static_cast<int>(CountLeadingZeros32(bits.bits));
            int n = static_cast<int>(bits.ReadBitsNoRefill(2 * (lzCount + 1))) - 2 + 1;
            if (n <= 0 || sym + n > 256) return -1;
            bits.Refill();
            numSymbols += n;
            do {
                if (bits.bits < thres) return -1;
                const int lz = static_cast<int>(CountLeadingZeros32(bits.bits));
                const int v = static_cast<int>(bits.ReadBitsNoRefill(lz + forcedBits + 1)) +
                              ((lz - 1) << forcedBits);
                const int codelen = (-(v & 1) ^ (v >> 1)) + ((avgBitsX4 + 2) >> 2);
                if (codelen < 1 || codelen > 11) return -1;
                avgBitsX4 = codelen + ((3 * avgBitsX4 + 2) >> 2);
                bits.Refill();
                if (codePrefix[codelen] >= 1280u) return -1;
                syms[codePrefix[codelen]++] = static_cast<std::uint8_t>(sym++);
            } while (--n != 0);
        } while (sym != 256);
        return (sym == 256 && numSymbols >= 2) ? numSymbols : -1;
    }

    const int numSymbols = static_cast<int>(bits.ReadBitsNoRefill(8));
    if (numSymbols == 0) return -1;
    if (numSymbols == 1) {
        syms[0] = static_cast<std::uint8_t>(bits.ReadBitsNoRefill(8));
        return 1;
    }
    const int codelenBits = static_cast<int>(bits.ReadBitsNoRefill(3));
    if (codelenBits > 4) return -1;
    for (int i = 0; i < numSymbols; ++i) {
        bits.Refill();
        const std::uint8_t sym = static_cast<std::uint8_t>(bits.ReadBitsNoRefill(8));
        const int codelen = static_cast<int>(bits.ReadBitsNoRefillZero(codelenBits)) + 1;
        if (codelen > 11 || codePrefix[codelen] >= 1280u) return -1;
        syms[codePrefix[codelen]++] = sym;
    }
    return numSymbols;
}

int HuffReadCodeLengthsNew(KrakenBitReader& bits, std::uint8_t* syms, std::uint32_t* codePrefix) {
    const unsigned forcedBits = bits.ReadBitsNoRefill(2);
    const int numSymbols = static_cast<int>(bits.ReadBitsNoRefill(8)) + 1;
    const int fluff = bits.ReadFluff(numSymbols);
    if (fluff < 0 || numSymbols + fluff > 512) return -1;

    std::array<std::uint8_t, 528> codeLen{};
    KrakenRiceReader rr{};
    rr.bitpos = static_cast<unsigned>((bits.bitpos - 24) & 7);
    rr.pEnd = bits.pEnd;
    rr.p = bits.p - static_cast<std::ptrdiff_t>((static_cast<unsigned>(24 - bits.bitpos) + 7u) >> 3);

    if (!rr.DecodeUnaryLengths(codeLen.data(), static_cast<std::size_t>(numSymbols + fluff))) return -1;
    if (!rr.DecodeExtraBits(codeLen.data(), static_cast<std::size_t>(numSymbols), forcedBits)) return -1;

    bits.bitpos = 24;
    bits.p = rr.p;
    bits.bits = 0;
    bits.Refill();
    bits.bits <<= rr.bitpos;
    bits.bitpos += static_cast<int>(rr.bitpos);

    std::uint32_t runningSum = 0x1eu;
    for (int i = 0; i < numSymbols; ++i) {
        int v = codeLen[static_cast<std::size_t>(i)];
        v = -(v & 1) ^ (v >> 1);
        const int len = v + static_cast<int>(runningSum >> 2) + 1;
        if (len < 1 || len > 11) return -1;
        codeLen[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(len);
        runningSum = static_cast<std::uint32_t>(static_cast<int>(runningSum) + v);
    }

    std::array<KrakenHuffRange, 128> range{};
    const int ranges = HuffConvertToRanges(range.data(), numSymbols, fluff,
                                           codeLen.data() + numSymbols, bits);
    if (ranges <= 0) return -1;

    const std::uint8_t* cp = codeLen.data();
    for (int i = 0; i < ranges; ++i) {
        int sym = range[static_cast<std::size_t>(i)].symbol;
        int n = range[static_cast<std::size_t>(i)].num;
        do {
            const std::uint8_t len = *cp++;
            if (codePrefix[len] >= 1280u) return -1;
            syms[codePrefix[len]++] = static_cast<std::uint8_t>(sym++);
        } while (--n != 0);
    }
    return numSymbols;
}

struct KrakenHuffLut {
    std::array<std::uint8_t, KrakenHuffTableSize> bits2len{};
    std::array<std::uint8_t, KrakenHuffTableSize> bits2sym{};
};

inline std::uint32_t ReverseBits11(std::uint32_t v) {
    std::uint32_t r = 0;
    for (unsigned i = 0; i < 11u; ++i) {
        r = (r << 1) | (v & 1u);
        v >>= 1;
    }
    return r;
}

bool HuffMakeRevLut(const std::uint32_t* prefixOrg, const std::uint32_t* prefixCur,
                    const std::uint8_t* syms, KrakenHuffLut& revLut) {
    KrakenHuffLut fwd{};
    std::uint32_t currSlot = 0;
    for (std::uint32_t len = 1; len <= 11; ++len) {
        const std::uint32_t start = prefixOrg[len];
        const std::uint32_t count = prefixCur[len] - start;
        if (count == 0) continue;
        const std::uint32_t step = 1u << (11u - len);
        const std::uint32_t span = count << (11u - len);
        if (currSlot + span > KrakenHuffTableSize) return false;
        std::fill_n(fwd.bits2len.data() + currSlot, span, static_cast<std::uint8_t>(len));
        std::uint8_t* dst = fwd.bits2sym.data() + currSlot;
        for (std::uint32_t j = 0; j < count; ++j, dst += step) {
            std::fill_n(dst, step, syms[start + j]);
        }
        currSlot += span;
    }
    if (currSlot != KrakenHuffTableSize) return false;
    for (std::uint32_t i = 0; i < KrakenHuffTableSize; ++i) {
        const std::uint32_t ri = ReverseBits11(i);
        revLut.bits2len[ri] = fwd.bits2len[i];
        revLut.bits2sym[ri] = fwd.bits2sym[i];
    }
    return true;
}

bool KrakenDecodeHuff3Stream(const std::uint8_t* src, const std::uint8_t* srcMidOrg,
                             const std::uint8_t* srcEnd, std::uint8_t* dst,
                             std::uint8_t* dstEnd, const KrakenHuffLut& lut) {
    if (src > srcMidOrg || srcMidOrg > srcEnd) return false;
    const std::uint8_t* s0 = src;
    const std::uint8_t* s1 = srcEnd;
    const std::uint8_t* s2 = srcMidOrg;
    std::uint64_t b0 = 0;
    std::uint64_t b1 = 0;
    std::uint64_t b2 = 0;
    int bp0 = 0;
    int bp1 = 0;
    int bp2 = 0;

    auto decodeFwd = [&](const std::uint8_t*& cur, const std::uint8_t* limit,
                         std::uint64_t& bits, int& bp, std::uint8_t& out) -> bool {
        while (bp < 11 && cur < limit) {
            bits |= static_cast<std::uint64_t>(*cur++) << bp;
            bp += 8;
        }
        const std::size_t k = static_cast<std::size_t>(bits & 0x7ffu);
        const int n = lut.bits2len[k];
        if (n == 0 || n > bp) return false;
        out = lut.bits2sym[k];
        bits >>= n;
        bp -= n;
        return true;
    };

    auto decodeBwd = [&](const std::uint8_t*& cur, const std::uint8_t* limit,
                         std::uint64_t& bits, int& bp, std::uint8_t& out) -> bool {
        while (bp < 11 && cur > limit) {
            bits |= static_cast<std::uint64_t>(*--cur) << bp;
            bp += 8;
        }
        const std::size_t k = static_cast<std::size_t>(bits & 0x7ffu);
        const int n = lut.bits2len[k];
        if (n == 0 || n > bp) return false;
        out = lut.bits2sym[k];
        bits >>= n;
        bp -= n;
        return true;
    };

    while (dst < dstEnd) {
        if (!decodeFwd(s0, srcMidOrg, b0, bp0, *dst++)) return false;
        if (dst < dstEnd) {
            if (!decodeBwd(s1, srcMidOrg, b1, bp1, *dst++)) return false;
            if (dst < dstEnd) {
                if (!decodeFwd(s2, srcEnd, b2, bp2, *dst++)) return false;
            }
        }
    }

    s0 -= bp0 >> 3;
    s1 += bp1 >> 3;
    s2 -= bp2 >> 3;
    return s0 == srcMidOrg && s2 == s1;
}

bool KrakenDecodeHuffman(const std::uint8_t* src, std::size_t srcSize,
                         std::uint8_t* output, std::size_t outputSize, bool sixStream) {
    if (srcSize == 0) return false;
    const std::uint8_t* const srcEnd = src + srcSize;
    KrakenBitReader bits{};
    bits.InitForward(src, srcEnd);

    static constexpr std::uint32_t kCodePrefixOrg[12] = {
        0x0, 0x0, 0x2, 0x6, 0xe, 0x1e, 0x3e, 0x7e, 0xfe, 0x1fe, 0x2fe, 0x3fe
    };
    std::uint32_t codePrefix[12];
    std::memcpy(codePrefix, kCodePrefixOrg, sizeof(codePrefix));
    std::array<std::uint8_t, 1280> syms{};

    int numSyms = -1;
    if (bits.ReadBitNoRefill() == 0) {
        numSyms = HuffReadCodeLengthsOld(bits, syms.data(), codePrefix);
    } else if (bits.ReadBitNoRefill() == 0) {
        numSyms = HuffReadCodeLengthsNew(bits, syms.data(), codePrefix);
    } else {
        return false;
    }
    if (numSyms < 1) return false;

    const std::uint8_t* cur = bits.ByteAlignedEndForward();
    if (cur > srcEnd) return false;

    if (numSyms == 1) {
        if (cur != srcEnd) return false;
        std::memset(output, syms[0], outputSize);
        return true;
    }

    KrakenHuffLut revLut{};
    if (!HuffMakeRevLut(kCodePrefixOrg, codePrefix, syms.data(), revLut)) return false;

    if (!sixStream) {
        if (srcEnd - cur < 2) return false;
        const std::size_t splitMid = ReadLe16(cur);
        cur += 2;
        if (splitMid > static_cast<std::size_t>(srcEnd - cur)) return false;
        return KrakenDecodeHuff3Stream(cur, cur + splitMid, srcEnd, output, output + outputSize, revLut);
    }

    if (srcEnd - cur < 6) return false;
    const std::size_t halfOut = (outputSize + 1u) >> 1;
    const std::size_t splitMid = ReadLe24(cur);
    cur += 3;
    if (splitMid > static_cast<std::size_t>(srcEnd - cur)) return false;
    const std::uint8_t* const mid = cur + splitMid;
    if (mid - cur < 2 || srcEnd - mid < 2) return false;
    const std::size_t splitLeft = ReadLe16(cur);
    cur += 2;
    if (splitLeft > static_cast<std::size_t>(mid - cur)) return false;
    const std::size_t splitRight = ReadLe16(mid);
    const std::uint8_t* const rightStart = mid + 2;
    if (splitRight > static_cast<std::size_t>(srcEnd - rightStart)) return false;

    if (!KrakenDecodeHuff3Stream(cur, cur + splitLeft, mid, output, output + halfOut, revLut)) return false;
    return KrakenDecodeHuff3Stream(rightStart, rightStart + splitRight, srcEnd,
                                   output + halfOut, output + outputSize, revLut);
}

struct KrakenTansData {
    std::uint32_t aUsed = 0;
    std::uint32_t bUsed = 0;
    std::array<std::uint8_t, 256> a{};
    std::array<std::uint32_t, 256> b{};
};

struct KrakenTansLutEnt {
    std::uint32_t x = 0;
    std::uint8_t bitsX = 0;
    std::uint8_t symbol = 0;
    std::uint16_t w = 0;
};

bool KrakenTansDecodeTable(KrakenBitReader& bits, int lBits, KrakenTansData& data) {
    bits.Refill();
    const std::uint32_t l = 1u << lBits;
    if (bits.ReadBitNoRefill() != 0) {
        const int q = static_cast<int>(bits.ReadBitsNoRefill(3));
        const int numSymbols = static_cast<int>(bits.ReadBitsNoRefill(8)) + 1;
        if (numSymbols < 2) return false;
        const int fluff = bits.ReadFluff(numSymbols);
        if (fluff < 0 || numSymbols + fluff > 512) return false;

        std::array<std::uint8_t, 528> rice{};
        KrakenRiceReader rr{};
        rr.p = bits.p - static_cast<std::ptrdiff_t>((static_cast<unsigned>(24 - bits.bitpos) + 7u) >> 3);
        rr.pEnd = bits.pEnd;
        rr.bitpos = static_cast<unsigned>((bits.bitpos - 24) & 7);

        if (!rr.DecodeUnaryLengths(rice.data(), static_cast<std::size_t>(numSymbols + fluff))) return false;

        bits.bitpos = 24;
        bits.p = rr.p;
        bits.bits = 0;
        bits.Refill();
        bits.bits <<= rr.bitpos;
        bits.bitpos += static_cast<int>(rr.bitpos);

        std::array<KrakenHuffRange, 133> range{};
        const int ranges = HuffConvertToRanges(range.data(), numSymbols, fluff,
                                               rice.data() + numSymbols, bits);
        if (ranges <= 0) return false;

        bits.Refill();
        const std::uint8_t* curRice = rice.data();
        int average = 6;
        std::uint32_t weightSum = 0;
        std::uint32_t aIdx = 0;
        std::uint32_t bIdx = 0;

        for (int ri = 0; ri < ranges; ++ri) {
            int symbol = range[static_cast<std::size_t>(ri)].symbol;
            int num = range[static_cast<std::size_t>(ri)].num;
            do {
                bits.Refill();
                const int nextra = q + static_cast<int>(*curRice++);
                if (nextra > 15) return false;
                int v = static_cast<int>(bits.ReadBitsNoRefillZero(nextra)) + (1 << nextra) - (1 << q);
                const int avgDiv4 = average >> 2;
                int limit = 2 * avgDiv4;
                if (v <= limit) {
                    v = avgDiv4 + (-(v & 1) ^ static_cast<int>(static_cast<std::uint32_t>(v) >> 1));
                }
                if (limit > v) limit = v;
                v += 1;
                if (v <= 0) return false;
                average += limit - avgDiv4;
                if (v == 1) {
                    if (aIdx >= 256u) return false;
                    data.a[aIdx++] = static_cast<std::uint8_t>(symbol);
                } else {
                    if (bIdx >= 256u) return false;
                    data.b[bIdx++] = (static_cast<std::uint32_t>(symbol) << 16) + static_cast<std::uint32_t>(v);
                }
                weightSum += static_cast<std::uint32_t>(v);
                ++symbol;
            } while (--num != 0);
        }
        data.aUsed = aIdx;
        data.bUsed = bIdx;
        return weightSum == l;
    }

    std::array<bool, 256> seen{};
    int count = static_cast<int>(bits.ReadBitsNoRefill(3)) + 1;
    const int bitsPerSym = static_cast<int>(BitScanReverse32(static_cast<std::uint32_t>(lBits))) + 1;
    const int maxDeltaBits = static_cast<int>(bits.ReadBitsNoRefill(bitsPerSym));
    if (maxDeltaBits == 0 || maxDeltaBits > lBits) return false;

    std::uint32_t aIdx = 0;
    std::uint32_t bIdx = 0;
    std::uint32_t weight = 0;
    std::uint32_t totalWeights = 0;

    do {
        bits.Refill();
        const std::uint8_t sym = static_cast<std::uint8_t>(bits.ReadBitsNoRefill(8));
        if (seen[sym]) return false;
        const std::uint32_t delta = bits.ReadBitsNoRefill(maxDeltaBits);
        weight += delta;
        if (weight == 0) return false;
        seen[sym] = true;
        if (weight == 1u) {
            data.a[aIdx++] = sym;
        } else {
            data.b[bIdx++] = (static_cast<std::uint32_t>(sym) << 16) + weight;
        }
        totalWeights += weight;
        if (totalWeights >= l) return false;
    } while (--count != 0);

    bits.Refill();
    const std::uint8_t sym = static_cast<std::uint8_t>(bits.ReadBitsNoRefill(8));
    if (seen[sym]) return false;
    const std::uint32_t lastWeight = l - totalWeights;
    if (lastWeight < weight || lastWeight <= 1u) return false;
    data.b[bIdx++] = (static_cast<std::uint32_t>(sym) << 16) + lastWeight;
    data.aUsed = aIdx;
    data.bUsed = bIdx;
    std::sort(data.a.begin(), data.a.begin() + aIdx);
    std::sort(data.b.begin(), data.b.begin() + bIdx);
    return true;
}

void KrakenTansInitLut(const KrakenTansData& data, int lBits, KrakenTansLutEnt* lut) {
    const std::uint32_t l = 1u << lBits;
    const std::uint32_t aUsed = data.aUsed;
    const std::uint32_t slotsLeft = l - aUsed;

    std::array<KrakenTansLutEnt*, 4> pointers{};
    const std::uint32_t sa = slotsLeft >> 2;
    pointers[0] = lut;
    std::uint32_t sb = sa + ((slotsLeft & 3u) > 0u ? 1u : 0u);
    pointers[1] = lut + sb;
    sb += sa + ((slotsLeft & 3u) > 1u ? 1u : 0u);
    pointers[2] = lut + sb;
    sb += sa + ((slotsLeft & 3u) > 2u ? 1u : 0u);
    pointers[3] = lut + sb;

    KrakenTansLutEnt singleEnt{};
    singleEnt.w = 0;
    singleEnt.bitsX = static_cast<std::uint8_t>(lBits);
    singleEnt.x = l - 1u;
    for (std::uint32_t i = 0; i < aUsed; ++i) {
        lut[slotsLeft + i] = singleEnt;
        lut[slotsLeft + i].symbol = data.a[i];
    }

    int weightsSum = 0;
    for (std::uint32_t i = 0; i < data.bUsed; ++i) {
        const int weight = static_cast<int>(data.b[i] & 0xffffu);
        const std::uint8_t symbol = static_cast<std::uint8_t>(data.b[i] >> 16);
        if (weight > 4) {
            const unsigned symBits = BitScanReverse32(static_cast<std::uint32_t>(weight));
            int z = lBits - static_cast<int>(symBits);
            KrakenTansLutEnt le{};
            le.symbol = symbol;
            le.bitsX = static_cast<std::uint8_t>(z);
            le.x = (1u << z) - 1u;
            le.w = static_cast<std::uint16_t>((l - 1u) & (static_cast<std::uint32_t>(weight) << z));
            std::uint32_t step = 1u << z;
            int xCount = (1 << (symBits + 1u)) - weight;

            for (int j = 0; j < 4; ++j) {
                KrakenTansLutEnt* dst = pointers[static_cast<std::size_t>(j)];
                const int y = (weight + ((weightsSum - j - 1) & 3)) >> 2;
                if (xCount >= y) {
                    for (int n = y; n > 0; --n) {
                        *dst++ = le;
                        le.w = static_cast<std::uint16_t>(le.w + step);
                    }
                    xCount -= y;
                } else {
                    for (int n = xCount; n > 0; --n) {
                        *dst++ = le;
                        le.w = static_cast<std::uint16_t>(le.w + step);
                    }
                    --z;
                    step >>= 1;
                    le.bitsX = static_cast<std::uint8_t>(z);
                    le.w = 0;
                    le.x >>= 1;
                    for (int n = y - xCount; n > 0; --n) {
                        *dst++ = le;
                        le.w = static_cast<std::uint16_t>(le.w + step);
                    }
                    xCount = weight;
                }
                pointers[static_cast<std::size_t>(j)] = dst;
            }
        } else {
            std::uint32_t mask = ((1u << weight) - 1u) << (weightsSum & 3);
            mask |= mask >> 4;
            int n = weight;
            int ww = weight;
            do {
                const unsigned idx = BitScanForward32(mask);
                mask &= mask - 1u;
                KrakenTansLutEnt* dst = pointers[idx]++;
                dst->symbol = symbol;
                const unsigned wBits = BitScanReverse32(static_cast<std::uint32_t>(ww));
                const unsigned shift = static_cast<unsigned>(lBits) - wBits;
                dst->bitsX = static_cast<std::uint8_t>(shift);
                dst->x = (1u << shift) - 1u;
                dst->w = static_cast<std::uint16_t>((l - 1u) & (static_cast<std::uint32_t>(ww) << shift));
                ++ww;
            } while (--n != 0);
        }
        weightsSum += weight;
    }
}

bool KrakenDecodeTans(const std::uint8_t* src, std::size_t srcSize,
                      std::uint8_t* dst, std::size_t dstSize) {
    if (srcSize < 8u || dstSize < 5u) return false;
    const std::uint8_t* const srcEnd = src + srcSize;

    KrakenBitReader br{};
    br.InitForward(src, srcEnd);
    if (br.ReadBitNoRefill() != 0) return false;
    const int lBits = static_cast<int>(br.ReadBitsNoRefill(2)) + 8;

    KrakenTansData tansData{};
    if (!KrakenTansDecodeTable(br, lBits, tansData)) return false;

    const std::uint8_t* const bodyStart = br.ByteAlignedEndForward();
    if (bodyStart >= srcEnd) return false;

    std::array<KrakenTansLutEnt, 2048> lut{};
    KrakenTansInitLut(tansData, lBits, lut.data());

    const std::uint32_t lMask = (1u << lBits) - 1u;
    const std::uint8_t* ptrF = bodyStart;
    const std::uint8_t* ptrB = srcEnd;
    std::uint64_t bitsF = 0;
    std::uint64_t bitsB = 0;
    int bpF = 0;
    int bpB = 0;

    auto readLowF = [&](int n, std::uint32_t& out) -> bool {
        while (bpF < n && ptrF < srcEnd) {
            bitsF |= static_cast<std::uint64_t>(*ptrF++) << bpF;
            bpF += 8;
        }
        if (bpF < n) return false;
        out = static_cast<std::uint32_t>(bitsF & ((std::uint64_t{1} << n) - 1u));
        bitsF >>= n;
        bpF -= n;
        return true;
    };

    auto readLowB = [&](int n, std::uint32_t& out) -> bool {
        while (bpB < n && ptrB > bodyStart) {
            bitsB |= static_cast<std::uint64_t>(*--ptrB) << bpB;
            bpB += 8;
        }
        if (bpB < n) return false;
        out = static_cast<std::uint32_t>(bitsB & ((std::uint64_t{1} << n) - 1u));
        bitsB >>= n;
        bpB -= n;
        return true;
    };

    std::array<std::uint32_t, 5> state{};
    if (!readLowF(lBits, state[0])) return false;
    if (!readLowB(lBits, state[1])) return false;
    if (!readLowF(lBits, state[2])) return false;
    if (!readLowB(lBits, state[3])) return false;
    if (!readLowF(lBits, state[4])) return false;
    for (std::uint32_t& s : state) s &= lMask;

    std::uint8_t* curDst = dst;
    std::uint8_t* const dstEnd = dst + dstSize - 5u;

    auto stepF = [&](std::uint32_t& st) -> bool {
        const KrakenTansLutEnt& e = lut[st];
        while (bpF < static_cast<int>(e.bitsX) && ptrF < srcEnd) {
            bitsF |= static_cast<std::uint64_t>(*ptrF++) << bpF;
            bpF += 8;
        }
        if (bpF < static_cast<int>(e.bitsX)) return false;
        *curDst++ = e.symbol;
        st = static_cast<std::uint32_t>(bitsF & e.x) + e.w;
        bitsF >>= e.bitsX;
        bpF -= static_cast<int>(e.bitsX);
        return true;
    };

    auto stepB = [&](std::uint32_t& st) -> bool {
        const KrakenTansLutEnt& e = lut[st];
        while (bpB < static_cast<int>(e.bitsX) && ptrB > bodyStart) {
            bitsB |= static_cast<std::uint64_t>(*--ptrB) << bpB;
            bpB += 8;
        }
        if (bpB < static_cast<int>(e.bitsX)) return false;
        *curDst++ = e.symbol;
        st = static_cast<std::uint32_t>(bitsB & e.x) + e.w;
        bitsB >>= e.bitsX;
        bpB -= static_cast<int>(e.bitsX);
        return true;
    };

    while (curDst < dstEnd) {
        for (std::size_t i = 0; i < 5u && curDst < dstEnd; ++i) {
            if (!stepF(state[i])) return false;
        }
        for (std::size_t i = 0; i < 5u && curDst < dstEnd; ++i) {
            if (!stepB(state[i])) return false;
        }
    }

    ptrF -= bpF >> 3;
    ptrB += bpB >> 3;
    if (ptrF != ptrB) return false;

    const std::uint32_t statesOr = state[0] | state[1] | state[2] | state[3] | state[4];
    if ((statesOr & ~0xffu) != 0) return false;
    for (std::size_t i = 0; i < 5u; ++i) {
        dstEnd[i] = static_cast<std::uint8_t>(state[i]);
    }
    return true;
}

bool DecodeEntropyStream(const std::uint8_t*& p, const std::uint8_t* end,
                         std::vector<std::uint8_t>& out, std::size_t maxOutLen,
                         unsigned depth = 0);

bool KrakenPeekEntropyDecodedSize(const std::uint8_t* src, const std::uint8_t* srcEnd,
                                  std::size_t maxOutLen, std::size_t& outSize) {
    if (srcEnd - src < 2) return false;
    const unsigned chunkType = (src[0] >> 4) & 7u;
    if (chunkType == 0u) {
        std::size_t len = 0;
        if (src[0] >= 0x80u) {
            len = (static_cast<std::size_t>(src[0] & 0x0fu) << 8) | src[1];
            src += 2;
        } else {
            if (srcEnd - src < 3) return false;
            const std::uint32_t v = ReadBe24(src);
            if ((v & ~0x3ffffu) != 0) return false;
            len = v;
            src += 3;
        }
        if (len > maxOutLen || static_cast<std::size_t>(srcEnd - src) < len) return false;
        outSize = len;
        return true;
    }
    if (chunkType >= 6u) return false;
    std::size_t compLen = 0;
    std::size_t decLen = 0;
    if (src[0] >= 0x80u) {
        if (srcEnd - src < 3) return false;
        const std::uint32_t v = ReadBe24(src);
        compLen = v & 0x3ffu;
        decLen = compLen + ((v >> 10) & 0x3ffu) + 1u;
        src += 3;
    } else {
        if (srcEnd - src < 5) return false;
        const std::uint32_t w = ReadBe32(src + 1);
        compLen = w & 0x3ffffu;
        decLen = (((w >> 18) | (static_cast<std::uint32_t>(src[0] & 0x0fu) << 14)) & 0x3ffffu) + 1u;
        if (compLen >= decLen) return false;
        src += 5;
    }
    if (static_cast<std::size_t>(srcEnd - src) < compLen || decLen > maxOutLen) return false;
    outSize = decLen;
    return true;
}

bool KrakenDecodeMultiArray(const std::uint8_t* src, const std::uint8_t* srcEnd,
                            std::uint8_t* dst, std::size_t dstSize, unsigned depth) {
    if (srcEnd - src < 4) return false;
    const std::uint8_t headerByte = *src++;
    if ((headerByte & 0x80u) == 0) return false;
    const std::size_t numArrays = headerByte & 0x3fu;
    if (numArrays == 0u || numArrays > 32u) return false;

    std::vector<std::vector<std::uint8_t>> arrays(numArrays);
    std::vector<std::size_t> arrayPos(numArrays, 0);
    std::size_t totalSize = 0;
    for (std::size_t i = 0; i < numArrays; ++i) {
        if (!DecodeEntropyStream(src, srcEnd, arrays[i], dstSize - totalSize, depth + 1u)) return false;
        totalSize += arrays[i].size();
    }
    if (totalSize != dstSize) return false;
    if (srcEnd - src < 3) return false;

    const std::uint16_t q = ReadLe16(src);
    src += 2;

    std::size_t numIndexes = 0;
    if (!KrakenPeekEntropyDecodedSize(src, srcEnd, totalSize, numIndexes)) return false;
    if (numIndexes < 2u) return false;

    std::vector<std::uint8_t> intervalIndexes;
    std::vector<std::uint8_t> intervalLenLog2;
    std::size_t numLens = numIndexes - 1u;

    if ((q & 0x8000u) != 0) {
        if (!DecodeEntropyStream(src, srcEnd, intervalIndexes, numIndexes, depth + 1u)) return false;
        if (intervalIndexes.size() != numIndexes) return false;
        intervalLenLog2.resize(numIndexes);
        for (std::size_t i = 0; i < numIndexes; ++i) {
            const std::uint8_t t = intervalIndexes[i];
            intervalLenLog2[i] = static_cast<std::uint8_t>(t >> 4);
            intervalIndexes[i] = static_cast<std::uint8_t>(t & 0x0fu);
        }
        numLens = numIndexes;
    } else {
        if (!DecodeEntropyStream(src, srcEnd, intervalIndexes, numIndexes, depth + 1u)) return false;
        if (intervalIndexes.size() != numIndexes) return false;
        if (!DecodeEntropyStream(src, srcEnd, intervalLenLog2, numLens, depth + 1u)) return false;
        if (intervalLenLog2.size() != numLens) return false;
        for (std::size_t i = 0; i < numLens; ++i) {
            if (intervalLenLog2[i] > 16u) return false;
        }
    }

    const std::size_t varbitsCompLen = q & 0x3fffu;
    if (static_cast<std::size_t>(srcEnd - src) != varbitsCompLen) return false;

    const std::uint8_t* f = src;
    const std::uint8_t* const fEnd = src + varbitsCompLen;
    const std::uint8_t* b = fEnd;
    std::uint32_t bitsF = 0;
    std::uint32_t bitsB = 0;
    int bpF = 24;
    int bpB = 24;

    auto refillF = [&]() {
        while (bpF > 0) {
            const std::uint32_t byte = (f < fEnd) ? static_cast<std::uint32_t>(*f) : 0u;
            bitsF |= byte << bpF;
            bpF -= 8;
            ++f;
        }
    };
    auto refillB = [&]() {
        while (bpB > 0) {
            --b;
            const std::uint32_t byte = (b >= src) ? static_cast<std::uint32_t>(*b) : 0u;
            bitsB |= byte << bpB;
            bpB -= 8;
        }
    };

    std::vector<std::uint32_t> decodedIntervals(numLens, 0);
    std::size_t i = 0;
    for (; i + 2u <= numLens; i += 2u) {
        refillF();
        refillB();
        const unsigned nbF = intervalLenLog2[i];
        const unsigned nbB = intervalLenLog2[i + 1u];
        const std::uint32_t maskF = (nbF == 0u) ? 1u : ((std::uint32_t{2} << nbF) - 1u);
        const std::uint32_t maskB = (nbB == 0u) ? 1u : ((std::uint32_t{2} << nbB) - 1u);
        bitsF = std::rotl(bitsF | 1u, static_cast<int>(nbF));
        bpF += static_cast<int>(nbF);
        decodedIntervals[i] = bitsF & maskF;
        bitsF &= ~maskF;

        bitsB = std::rotl(bitsB | 1u, static_cast<int>(nbB));
        bpB += static_cast<int>(nbB);
        decodedIntervals[i + 1u] = bitsB & maskB;
        bitsB &= ~maskB;
    }
    if (i < numLens) {
        refillF();
        const unsigned nbF = intervalLenLog2[i];
        const std::uint32_t maskF = (nbF == 0u) ? 1u : ((std::uint32_t{2} << nbF) - 1u);
        bitsF = std::rotl(bitsF | 1u, static_cast<int>(nbF));
        decodedIntervals[i] = bitsF & maskF;
    }

    if (intervalIndexes[numIndexes - 1u] != 0u) return false;

    std::size_t indi = 0;
    std::size_t leni = 0;
    std::size_t written = 0;
    const std::size_t incLeni = (q & 0x8000u) != 0 ? 1u : 0u;
    while (indi < numIndexes) {
        const std::uint8_t source = intervalIndexes[indi++];
        if (source == 0u) break;
        if (source > numArrays || leni >= numLens) return false;
        const std::size_t curLen = decodedIntervals[leni++];
        const std::size_t arrIdx = static_cast<std::size_t>(source - 1u);
        const std::size_t bytesLeft = arrays[arrIdx].size() - arrayPos[arrIdx];
        if (curLen > bytesLeft || curLen > dstSize - written) return false;
        if (curLen != 0u) {
            std::memcpy(dst + written, arrays[arrIdx].data() + arrayPos[arrIdx], curLen);
            arrayPos[arrIdx] += curLen;
            written += curLen;
        }
    }
    leni += incLeni;
    if (indi != numIndexes || leni != numLens || written != dstSize) return false;
    for (std::size_t a = 0; a < numArrays; ++a) {
        if (arrayPos[a] != arrays[a].size()) return false;
    }
    return true;
}

bool KrakenDecodeRecursive(const std::uint8_t* src, std::size_t srcSize,
                           std::uint8_t* dst, std::size_t dstSize, unsigned depth) {
    if (srcSize < 6u) return false;
    const std::uint8_t* const srcEnd = src + srcSize;
    if ((src[0] & 0x80u) != 0) {
        return KrakenDecodeMultiArray(src, srcEnd, dst, dstSize, depth);
    }
    const std::size_t n = src[0] & 0x7fu;
    if (n < 2u) return false;
    const std::uint8_t* cur = src + 1;
    std::size_t written = 0;
    std::vector<std::uint8_t> part;
    for (std::size_t i = 0; i < n; ++i) {
        if (!DecodeEntropyStream(cur, srcEnd, part, dstSize - written, depth + 1u)) return false;
        if (!part.empty()) {
            std::memcpy(dst + written, part.data(), part.size());
            written += part.size();
        }
    }
    return written == dstSize && cur == srcEnd;
}

bool KrakenDecodeRle(const std::uint8_t* src, std::size_t srcSize,
                     std::uint8_t* dst, std::size_t dstSize, unsigned depth) {
    if (srcSize == 0u) return false;
    if (srcSize == 1u) {
        if (dstSize != 0u) std::memset(dst, src[0], dstSize);
        return true;
    }

    std::vector<std::uint8_t> unpackedCmds;
    const std::uint8_t* cmdPtr = src + 1;
    const std::uint8_t* cmdEnd = src + srcSize;

    if (src[0] != 0u) {
        const std::uint8_t* p = src;
        std::vector<std::uint8_t> prefix;
        if (!DecodeEntropyStream(p, src + srcSize, prefix, KrakenBlockSize, depth + 1u)) return false;
        const std::size_t tailLen = static_cast<std::size_t>((src + srcSize) - p);
        unpackedCmds.resize(prefix.size() + tailLen);
        if (!prefix.empty()) std::memcpy(unpackedCmds.data(), prefix.data(), prefix.size());
        if (tailLen != 0u) std::memcpy(unpackedCmds.data() + prefix.size(), p, tailLen);
        cmdPtr = unpackedCmds.data();
        cmdEnd = unpackedCmds.data() + unpackedCmds.size();
    }

    std::uint8_t rleByte = 0;
    std::uint8_t* curDst = dst;
    std::uint8_t* const dstEnd = dst + dstSize;

    while (cmdPtr < cmdEnd) {
        const std::uint32_t cmd = cmdEnd[-1];
        if (cmd == 0u || cmd >= 0x30u) {
            --cmdEnd;
            const std::size_t bytesToCopy = static_cast<std::size_t>((-1 - static_cast<int>(cmd)) & 0x0f);
            const std::size_t bytesToRle = static_cast<std::size_t>(cmd >> 4);
            if (static_cast<std::size_t>(dstEnd - curDst) < bytesToCopy + bytesToRle ||
                static_cast<std::size_t>(cmdEnd - cmdPtr) < bytesToCopy) {
                return false;
            }
            if (bytesToCopy != 0u) {
                std::memcpy(curDst, cmdPtr, bytesToCopy);
                cmdPtr += bytesToCopy;
                curDst += bytesToCopy;
            }
            if (bytesToRle != 0u) {
                std::memset(curDst, rleByte, bytesToRle);
                curDst += bytesToRle;
            }
        } else if (cmd >= 0x10u) {
            if (cmdEnd - cmdPtr < 2) return false;
            const std::uint32_t raw = ReadLe16(cmdEnd - 2);
            if (raw < 4096u) return false;
            const std::uint32_t data = raw - 4096u;
            cmdEnd -= 2;
            const std::size_t bytesToCopy = data & 0x3fu;
            const std::size_t bytesToRle = data >> 6;
            if (static_cast<std::size_t>(dstEnd - curDst) < bytesToCopy + bytesToRle ||
                static_cast<std::size_t>(cmdEnd - cmdPtr) < bytesToCopy) {
                return false;
            }
            if (bytesToCopy != 0u) {
                std::memcpy(curDst, cmdPtr, bytesToCopy);
                cmdPtr += bytesToCopy;
                curDst += bytesToCopy;
            }
            if (bytesToRle != 0u) {
                std::memset(curDst, rleByte, bytesToRle);
                curDst += bytesToRle;
            }
        } else if (cmd == 1u) {
            --cmdEnd;
            if (cmdPtr >= cmdEnd) return false;
            rleByte = *cmdPtr++;
        } else if (cmd >= 9u) {
            if (cmdEnd - cmdPtr < 2) return false;
            const std::uint32_t raw = ReadLe16(cmdEnd - 2);
            if (raw < 0x8ffu) return false;
            const std::size_t bytesToRle = static_cast<std::size_t>(raw - 0x8ffu) * 128u;
            cmdEnd -= 2;
            if (static_cast<std::size_t>(dstEnd - curDst) < bytesToRle) return false;
            if (bytesToRle != 0u) {
                std::memset(curDst, rleByte, bytesToRle);
                curDst += bytesToRle;
            }
        } else {
            if (cmdEnd - cmdPtr < 2) return false;
            const std::uint32_t raw = ReadLe16(cmdEnd - 2);
            if (raw < 511u) return false;
            const std::size_t bytesToCopy = static_cast<std::size_t>(raw - 511u) * 64u;
            cmdEnd -= 2;
            if (static_cast<std::size_t>(cmdEnd - cmdPtr) < bytesToCopy ||
                static_cast<std::size_t>(dstEnd - curDst) < bytesToCopy) {
                return false;
            }
            if (bytesToCopy != 0u) {
                std::memcpy(curDst, cmdPtr, bytesToCopy);
                curDst += bytesToCopy;
                cmdPtr += bytesToCopy;
            }
        }
    }

    return cmdPtr == cmdEnd && curDst == dstEnd;
}

bool DecodeEntropyStream(const std::uint8_t*& p, const std::uint8_t* end,
                         std::vector<std::uint8_t>& out, std::size_t maxOutLen,
                         unsigned depth) {
    if (end - p < 2 || depth > KrakenMaxEntropyDepth) return false;
    const std::uint8_t b0 = p[0];
    const unsigned chunkType = (b0 >> 4) & 7u;

    if (chunkType == 0u) {
        std::size_t decodedLen = 0;
        if (b0 >= 0x80u) {
            decodedLen = (static_cast<std::size_t>(b0 & 0x0fu) << 8) | p[1];
            p += 2;
        } else {
            if (end - p < 3) return false;
            const std::uint32_t v = ReadBe24(p);
            if ((v & ~0x3ffffu) != 0) return false;
            decodedLen = v;
            p += 3;
        }
        if (decodedLen > maxOutLen || static_cast<std::size_t>(end - p) < decodedLen) return false;
        out.resize(decodedLen);
        if (decodedLen != 0u) std::memcpy(out.data(), p, decodedLen);
        p += decodedLen;
        return true;
    }

    if (chunkType >= 6u) return false;

    std::size_t compLen = 0;
    std::size_t decodedLen = 0;
    if (b0 >= 0x80u) {
        if (end - p < 3) return false;
        const std::uint32_t v = ReadBe24(p);
        compLen = v & 0x3ffu;
        decodedLen = compLen + ((v >> 10) & 0x3ffu) + 1u;
        p += 3;
    } else {
        if (end - p < 5) return false;
        const std::uint32_t w = ReadBe32(p + 1);
        compLen = w & 0x3ffffu;
        decodedLen = (((w >> 18) | (static_cast<std::uint32_t>(b0 & 0x0fu) << 14)) & 0x3ffffu) + 1u;
        if (compLen >= decodedLen) return false;
        p += 5;
    }

    if (decodedLen > maxOutLen || static_cast<std::size_t>(end - p) < compLen) return false;
    const std::uint8_t* const body = p;
    p += compLen;
    out.resize(decodedLen);

    switch (chunkType) {
    case 1u:
        return KrakenDecodeTans(body, compLen, out.data(), decodedLen);
    case 2u:
        return KrakenDecodeHuffman(body, compLen, out.data(), decodedLen, false);
    case 3u:
        return KrakenDecodeRle(body, compLen, out.data(), decodedLen, depth);
    case 4u:
        return KrakenDecodeHuffman(body, compLen, out.data(), decodedLen, true);
    case 5u:
        return KrakenDecodeRecursive(body, compLen, out.data(), decodedLen, depth);
    default:
        return false;
    }
}

bool KrakenUnpackOffsetsAndLengths(const std::uint8_t* bsStart, const std::uint8_t* bsEnd,
                                   bool excessFlag, const std::uint8_t* excessStart,
                                   const std::uint8_t* excessEnd,
                                   const std::vector<std::uint8_t>& packedOffs,
                                   int offsScaling,
                                   const std::vector<std::uint8_t>& packedOffsExtra,
                                   const std::vector<std::uint8_t>& packedLen,
                                   std::size_t maxOffset,
                                   std::vector<std::int32_t>& offsStream,
                                   std::vector<std::uint32_t>& lenStream) {
    KrakenBitReader bitsA{};
    KrakenBitReader bitsB{};
    bitsA.InitForward(bsStart, bsEnd);
    bitsB.InitBackward(bsStart, bsEnd);

    std::size_t u32LenCount = 0;
    if (!excessFlag) {
        if (bitsB.bits < 0x2000u) return false;
        int n = static_cast<int>(CountLeadingZeros32(bitsB.bits));
        bitsB.bitpos += n;
        bitsB.bits <<= n;
        bitsB.RefillBackward();
        ++n;
        const std::uint32_t rawCount = bitsB.bits >> (32 - n);
        if (rawCount == 0u) return false;
        u32LenCount = static_cast<std::size_t>(rawCount - 1u);
        bitsB.bitpos += n;
        bitsB.bits <<= n;
        bitsB.RefillBackward();
    } else {
        for (std::uint8_t v : packedLen) {
            if (v == 255u) ++u32LenCount;
        }
    }

    const std::size_t clampedMaxOffset = std::min<std::size_t>(maxOffset, 0x7fffffffULL);
    const std::int64_t minValidOffset = -static_cast<std::int64_t>(clampedMaxOffset);
    offsStream.resize(packedOffs.size());
    if (offsScaling == 0) {
        std::size_t i = 0;
        while (i < packedOffs.size()) {
            const std::uint32_t distA = bitsA.ReadDistance(packedOffs[i]);
            if (distA == 0u || distA > clampedMaxOffset) return false;
            offsStream[i] = -static_cast<std::int32_t>(distA);
            ++i;
            if (i >= packedOffs.size()) break;
            const std::uint32_t distB = bitsB.ReadDistanceBackward(packedOffs[i]);
            if (distB == 0u || distB > clampedMaxOffset) return false;
            offsStream[i] = -static_cast<std::int32_t>(distB);
            ++i;
        }
    } else {
        std::size_t i = 0;
        while (i < packedOffs.size()) {
            std::uint32_t cmd = packedOffs[i];
            if ((cmd >> 3) > 26u) return false;
            std::uint32_t off = ((8u + (cmd & 7u)) << (cmd >> 3)) |
                                bitsA.ReadMoreThan24Bits(static_cast<int>(cmd >> 3));
            offsStream[i] = 8 - static_cast<std::int32_t>(off);
            ++i;
            if (i >= packedOffs.size()) break;
            cmd = packedOffs[i];
            if ((cmd >> 3) > 26u) return false;
            off = ((8u + (cmd & 7u)) << (cmd >> 3)) |
                  bitsB.ReadMoreThan24BitsBackward(static_cast<int>(cmd >> 3));
            offsStream[i] = 8 - static_cast<std::int32_t>(off);
            ++i;
        }
        if (offsScaling != 1) {
            if (packedOffsExtra.size() != offsStream.size()) return false;
            for (std::size_t j = 0; j < offsStream.size(); ++j) {
                const std::int64_t scaled =
                    static_cast<std::int64_t>(offsScaling) * static_cast<std::int64_t>(offsStream[j]) -
                    static_cast<std::int64_t>(packedOffsExtra[j]);
                if (scaled >= 0 || scaled < minValidOffset) return false;
                offsStream[j] = static_cast<std::int32_t>(scaled);
            }
        }
    }

    if (u32LenCount > 512u) return false;
    std::array<std::uint32_t, 512> u32Lens{};
    if (excessFlag) {
        KrakenBitReader exA{};
        KrakenBitReader exB{};
        exA.InitForward(excessStart, excessEnd);
        exB.InitBackward(excessStart, excessEnd);
        std::size_t i = 0;
        for (; i + 1u < u32LenCount; i += 2u) {
            if (!exA.ReadLength(u32Lens[i])) return false;
            if (!exB.ReadLengthBackward(u32Lens[i + 1u])) return false;
        }
        if (i < u32LenCount) {
            if (!exA.ReadLength(u32Lens[i])) return false;
        }
    } else {
        std::size_t i = 0;
        for (; i + 1u < u32LenCount; i += 2u) {
            if (!bitsA.ReadLength(u32Lens[i])) return false;
            if (!bitsB.ReadLengthBackward(u32Lens[i + 1u])) return false;
        }
        if (i < u32LenCount) {
            if (!bitsA.ReadLength(u32Lens[i])) return false;
        }
    }

    const std::uint8_t* const seamA = bitsA.p + bitsA.SeamForward();
    const std::uint8_t* const seamB = bitsB.p + bitsB.SeamBackward();
    if (!excessFlag && seamA != seamB) return false;

    lenStream.resize(packedLen.size());
    std::size_t uIdx = 0;
    for (std::size_t i = 0; i < packedLen.size(); ++i) {
        std::uint32_t v = packedLen[i];
        if (v == 255u) {
            if (uIdx >= u32LenCount) return false;
            v = u32Lens[uIdx++] + 255u;
        }
        lenStream[i] = v + 3u;
    }
    return uIdx == u32LenCount;
}

bool ProcessKrakenLzRuns(unsigned litMode,
                         const std::vector<std::uint8_t>& litBuf,
                         const std::vector<std::uint8_t>& cmdBuf,
                         const std::vector<std::int32_t>& offsStream,
                         const std::vector<std::uint32_t>& lenStream,
                         std::uint8_t* dst, std::size_t dstPos, std::size_t dstEnd,
                         std::size_t historyFloor) {
    std::array<std::int64_t, 3> recent{-8, -8, -8};
    std::int64_t lastOffset = -8;
    const std::int64_t floorPos = static_cast<std::int64_t>(historyFloor);
    std::size_t out = dstPos;
    std::size_t litPos = 0;
    std::size_t offsPos = 0;
    std::size_t lenPos = 0;

    auto emitLiterals = [&](std::size_t count) -> bool {
        if (count > litBuf.size() - litPos || count > dstEnd - out) return false;
        if (litMode == 1u) {
            if (count != 0u) std::memcpy(dst + out, litBuf.data() + litPos, count);
        } else {
            for (std::size_t i = 0; i < count; ++i) {
                const std::int64_t ref = static_cast<std::int64_t>(out + i) + lastOffset;
                if (ref < floorPos || ref >= static_cast<std::int64_t>(out + i)) return false;
                dst[out + i] = static_cast<std::uint8_t>(litBuf[litPos + i] + dst[static_cast<std::size_t>(ref)]);
            }
        }
        out += count;
        litPos += count;
        return true;
    };

    for (std::size_t cmdIdx = 0; cmdIdx < cmdBuf.size(); ++cmdIdx) {
        const std::uint8_t cmd = cmdBuf[cmdIdx];
        std::size_t litLen = cmd & 3u;
        if (litLen == 3u) {
            if (lenPos >= lenStream.size()) return false;
            litLen = lenStream[lenPos++];
        }
        if (!emitLiterals(litLen)) return false;

        const unsigned offsIdx = cmd >> 6;
        std::int64_t offset = 0;
        if (offsIdx < 3u) {
            offset = recent[offsIdx];
            if (offsIdx == 1u) {
                recent[1] = recent[0];
                recent[0] = offset;
            } else if (offsIdx == 2u) {
                recent[2] = recent[1];
                recent[1] = recent[0];
                recent[0] = offset;
            }
        } else {
            if (offsPos >= offsStream.size()) return false;
            offset = offsStream[offsPos++];
            recent[2] = recent[1];
            recent[1] = recent[0];
            recent[0] = offset;
        }
        lastOffset = offset;

        std::size_t matchLen = (cmd >> 2) & 0x0fu;
        if (matchLen != 15u) {
            matchLen += 2u;
        } else {
            if (lenPos >= lenStream.size()) return false;
            matchLen = 14u + lenStream[lenPos++];
        }

        if (offset >= 0 || matchLen > dstEnd - out) return false;
        const std::int64_t matchStart = static_cast<std::int64_t>(out) + offset;
        if (matchStart < floorPos) return false;
        for (std::size_t i = 0; i < matchLen; ++i) {
            dst[out + i] = dst[static_cast<std::size_t>(matchStart) + i];
        }
        out += matchLen;
    }

    if (offsPos != offsStream.size() || lenPos != lenStream.size()) return false;
    const std::size_t finalLen = dstEnd - out;
    if (finalLen != litBuf.size() - litPos) return false;
    return emitLiterals(finalLen);
}

bool DecodeKrakenEntropyOnly(const std::uint8_t* src, std::size_t srcLen,
                             std::uint8_t* dst, std::size_t dstPos, std::size_t outLen) {
    if (outLen == 0u) return srcLen == 0u;
    if (!src || !dst || srcLen == 0u) return false;
    const std::uint8_t* p = src;
    const std::uint8_t* const end = src + srcLen;
    std::vector<std::uint8_t> decoded;
    if (!DecodeEntropyStream(p, end, decoded, outLen)) return false;
    if (decoded.size() != outLen || p != end) return false;
    std::memcpy(dst + dstPos, decoded.data(), outLen);
    return true;
}

bool DecodeKrakenNewLz(unsigned litMode, const std::uint8_t* src, std::size_t srcLen,
                       std::uint8_t* dst, std::size_t dstPos, std::size_t outLen,
                       bool withSeed, std::size_t historyFloor) {
    if (outLen == 0u) return srcLen == 0u;
    if (!src || !dst || srcLen < 13u || litMode > 1u || historyFloor > dstPos) return false;

    const std::uint8_t* p = src;
    const std::uint8_t* end = src + srcLen;
    std::size_t lzDstPos = dstPos;

    if (withSeed) {
        if (outLen < 8u || static_cast<std::size_t>(end - p) < 8u) return false;
        std::memcpy(dst + dstPos, p, 8u);
        p += 8u;
        lzDstPos += 8u;
    }

    bool excessFlag = false;
    const std::uint8_t* excessStart = end;
    const std::uint8_t* const excessEnd = end;
    if (p < end && (*p & 0x80u) != 0) {
        const std::uint8_t flag = *p++;
        if ((flag & 0xc0u) != 0x80u) return false;
        excessFlag = true;
        std::size_t excessCount = flag & 0x3fu;
        if (excessCount > 0x1fu) {
            if (p >= end) return false;
            excessCount += static_cast<std::size_t>(*p++) * 0x20u;
        }
        if (excessCount > static_cast<std::size_t>(end - p)) return false;
        excessStart = end - excessCount;
        end = excessStart;
    }

    std::vector<std::uint8_t> litBuf;
    std::vector<std::uint8_t> cmdBuf;
    std::vector<std::uint8_t> packedOffs;
    std::vector<std::uint8_t> packedOffsExtra;
    std::vector<std::uint8_t> packedLen;

    if (!DecodeEntropyStream(p, end, litBuf, outLen)) return false;
    if (!DecodeEntropyStream(p, end, cmdBuf, outLen)) return false;
    if (end - p < 3) return false;

    int offsScaling = 0;
    if ((*p & 0x80u) != 0) {
        offsScaling = static_cast<int>(*p++) - 127;
        if (!DecodeEntropyStream(p, end, packedOffs, cmdBuf.size())) return false;
        if (offsScaling != 1) {
            if (!DecodeEntropyStream(p, end, packedOffsExtra, packedOffs.size())) return false;
            if (packedOffsExtra.size() != packedOffs.size()) return false;
        }
    } else {
        if (!DecodeEntropyStream(p, end, packedOffs, cmdBuf.size())) return false;
    }

    if (!DecodeEntropyStream(p, end, packedLen, outLen >> 2)) return false;

    std::vector<std::int32_t> offsStream;
    std::vector<std::uint32_t> lenStream;
    if (!KrakenUnpackOffsetsAndLengths(p, end, excessFlag, excessStart, excessEnd,
                                       packedOffs, offsScaling, packedOffsExtra,
                                       packedLen, dstPos + outLen - historyFloor,
                                       offsStream, lenStream)) {
        return false;
    }

    return ProcessKrakenLzRuns(litMode, litBuf, cmdBuf, offsStream, lenStream,
                               dst, lzDstPos, dstPos + outLen, historyFloor);
}

bool ParseKrakenWholeMatchDistance(const std::uint8_t*& p, const std::uint8_t* end,
                                   std::uint32_t& distOut) {
    if (end - p < 2) return false;
    const std::uint32_t v = ReadBe16(p);
    p += 2;
    if (v < 0x8000u) {
        distOut = v + 1u;
        return true;
    }
    std::uint32_t x = 0;
    unsigned pos = 0;
    for (;;) {
        if (p >= end || pos > 16u) return false;
        const std::uint32_t b = *p++;
        if ((b & 0x80u) != 0) {
            x += (b - 0x80u) << pos;
            break;
        }
        x += (b + 0x80u) << pos;
        pos += 7u;
    }
    const std::uint64_t dist = std::uint64_t{0x8000u} + (v & 0x7fffu) +
                               (static_cast<std::uint64_t>(x) << 15) + 1u;
    if (dist > 0xffffffffULL) return false;
    distOut = static_cast<std::uint32_t>(dist);
    return true;
}

bool DecodeKrakenQuantum(const std::uint8_t* qCur, const std::uint8_t* qEnd,
                         std::uint8_t* dst, std::size_t dstPos, std::size_t quantumOutLen,
                         std::size_t historyFloor) {
    std::size_t done = 0;
    while (done < quantumOutLen) {
        const std::size_t subOutLen = std::min(KrakenSubChunkSize, quantumOutLen - done);
        const std::size_t curPos = dstPos + done;
        if (qEnd - qCur < 2) return false;
        if ((qCur[0] & 0x80u) == 0) {
            std::vector<std::uint8_t> decoded;
            if (!DecodeEntropyStream(qCur, qEnd, decoded, subOutLen)) return false;
            if (decoded.size() != subOutLen) return false;
            std::memcpy(dst + curPos, decoded.data(), subOutLen);
        } else {
            if (qEnd - qCur < 3) return false;
            const std::uint32_t chunkHdr = ReadBe24(qCur);
            qCur += 3;
            const std::size_t subCompSize = chunkHdr & 0x7ffffu;
            const unsigned mode = (chunkHdr >> 19) & 0x0fu;
            if (static_cast<std::size_t>(qEnd - qCur) < subCompSize) return false;
            const std::uint8_t* const subSrc = qCur;
            qCur += subCompSize;
            if (subCompSize < subOutLen) {
                if (mode > 1u) return false;
                if (!DecodeKrakenNewLz(mode, subSrc, subCompSize, dst, curPos, subOutLen,
                                       curPos == historyFloor, historyFloor)) {
                    return false;
                }
            } else if (subCompSize == subOutLen && mode == 0u) {
                std::memcpy(dst + curPos, subSrc, subOutLen);
            } else {
                return false;
            }
        }
        done += subOutLen;
    }
    return qCur == qEnd;
}

KrakenStatus KrakenDecompress(const std::uint8_t* src, std::size_t srcLen,
                              std::uint8_t* dst, std::size_t dstPos, std::size_t dstLen,
                              std::size_t historyFloor) {
    if (dstLen == 0u) return srcLen == 0u ? KrakenStatus::Ok : KrakenStatus::InvalidStream;
    if (!src || !dst || srcLen < 2u || dstLen > KrakenBlockSize || historyFloor > dstPos) {
        return KrakenStatus::InvalidStream;
    }

    const std::uint8_t* p = src;
    const std::uint8_t* const end = src + srcLen;
    const std::size_t dstEnd = dstPos + dstLen;

    while (dstPos < dstEnd) {
        if (end - p < 2) return KrakenStatus::InvalidStream;
        const std::uint8_t b0 = *p++;
        const std::uint8_t b1 = *p++;
        if ((b0 & 0x0fu) != 0x0cu || (b0 & 0x30u) != 0) return KrakenStatus::InvalidStream;

        const bool restart = (b0 & 0x80u) != 0;
        const bool uncompressedBlock = (b0 & 0x40u) != 0;
        const std::uint8_t decoderType = b1 & 0x7fu;
        const bool useChecksums = (b1 & 0x80u) != 0;

        if (decoderType != 5u && decoderType != 6u && decoderType != 10u &&
            decoderType != 11u && decoderType != 12u) {
            return KrakenStatus::InvalidStream;
        }
        if (decoderType != 6u) return KrakenStatus::UnsupportedCodec;
        if (restart) historyFloor = dstPos;

        const std::size_t quantumOutLen = std::min(KrakenBlockSize, dstEnd - dstPos);
        if (uncompressedBlock) {
            if (static_cast<std::size_t>(end - p) < quantumOutLen) return KrakenStatus::InvalidStream;
            std::memcpy(dst + dstPos, p, quantumOutLen);
            p += quantumOutLen;
            dstPos += quantumOutLen;
            continue;
        }

        if (useChecksums) return KrakenStatus::UnsupportedCodec;

        if (end - p < 3) return KrakenStatus::InvalidStream;
        const std::uint32_t qHdr = ReadBe24(p);
        p += 3;
        const std::uint32_t sizeField = qHdr & 0x3ffffu;

        if (sizeField == 0x3ffffu) {
            const std::uint32_t special = qHdr >> 18;
            if (special == 1u) {
                if (p >= end) return KrakenStatus::InvalidStream;
                std::memset(dst + dstPos, *p++, quantumOutLen);
            } else if (special == 0u) {
                std::uint32_t dist = 0;
                if (!ParseKrakenWholeMatchDistance(p, end, dist) ||
                    dist == 0u || dist > dstPos - historyFloor) {
                    return KrakenStatus::InvalidStream;
                }
                for (std::size_t i = 0; i < quantumOutLen; ++i) {
                    dst[dstPos + i] = dst[dstPos - dist + i];
                }
            } else {
                return KrakenStatus::InvalidStream;
            }
            dstPos += quantumOutLen;
            continue;
        }

        const std::size_t qCompSize = static_cast<std::size_t>(sizeField) + 1u;
        if (qCompSize > quantumOutLen || static_cast<std::size_t>(end - p) < qCompSize) {
            return KrakenStatus::InvalidStream;
        }
        const std::uint8_t* const qSrc = p;
        p += qCompSize;

        if (qCompSize == quantumOutLen) {
            std::memcpy(dst + dstPos, qSrc, quantumOutLen);
        } else {
            if (!DecodeKrakenQuantum(qSrc, qSrc + qCompSize, dst, dstPos, quantumOutLen, historyFloor)) {
                return KrakenStatus::InvalidStream;
            }
        }
        dstPos += quantumOutLen;
    }

    return p == end ? KrakenStatus::Ok : KrakenStatus::InvalidStream;
}

}
