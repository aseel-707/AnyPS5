#ifndef ANYPS5_CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_PLANEBASELINE_HPP
#define ANYPS5_CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_PLANEBASELINE_HPP

#include "prx/libSceAgcDriver/Execution/include/HeapOwners.hpp"
#include "prx/libSceAgcDriver/Execution/include/PageDigest.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace AgcDriver::Graphics {

template <HeapOwner Owner>
class OwnedBaseline {
public:
    OwnedBaseline() = default;
    OwnedBaseline(std::size_t size, bool digested) : size(size), digested(digested) {
        if (!digested) {
            bytes.resize(size);
            return;
        }
        if (size % GuestMemory::DigestPageBytes != 0) throw std::runtime_error("a digested plane baseline does not end on a page boundary");
        digests.resize(size / GuestMemory::DigestPageBytes);
    }

    std::size_t Size() const { return size; }
    bool Empty() const { return size == 0; }
    bool Digested() const { return digested; }
    std::size_t HeldBytes() const { return bytes.capacity() + digests.capacity() * sizeof(std::uint64_t); }

    std::span<std::byte> Bytes() {
        if (digested) throw std::runtime_error("a digested plane baseline holds no bytes");
        return bytes;
    }

    std::span<const std::byte> Bytes() const {
        if (digested) throw std::runtime_error("a digested plane baseline holds no bytes");
        return bytes;
    }

    std::span<const std::uint64_t> Digests(std::size_t offset, std::size_t length) const {
        if (!digested) throw std::runtime_error("a plane baseline of bytes holds no digests");
        require(offset, length);
        return std::span(digests).subspan(offset / GuestMemory::DigestPageBytes, length / GuestMemory::DigestPageBytes);
    }

    void Store(std::size_t offset, std::span<const std::byte> data) {
        require(offset, data.size());
        if (!digested) {
            if (!data.empty()) std::memcpy(bytes.data() + offset, data.data(), data.size());
            return;
        }
        for (std::size_t at = 0; at < data.size(); at += GuestMemory::DigestPageBytes) {
            digests[(offset + at) / GuestMemory::DigestPageBytes] = GuestMemory::PageDigest(data.data() + at, GuestMemory::DigestPageBytes);
        }
    }

    bool Equals(std::size_t offset, std::span<const std::byte> data) const {
        require(offset, data.size());
        if (!digested) return data.empty() || std::memcmp(bytes.data() + offset, data.data(), data.size()) == 0;
        for (std::size_t at = 0; at < data.size(); at += GuestMemory::DigestPageBytes) {
            if (digests[(offset + at) / GuestMemory::DigestPageBytes] != GuestMemory::PageDigest(data.data() + at, GuestMemory::DigestPageBytes)) return false;
        }
        return true;
    }

    void Take(const OwnedBaseline& source, std::size_t offset, std::size_t length) {
        if (source.size != size || source.digested != digested) throw std::runtime_error("plane baselines of different shapes cannot be combined");
        require(offset, length);
        if (length == 0) return;
        if (!digested) {
            std::memcpy(bytes.data() + offset, source.bytes.data() + offset, length);
            return;
        }
        std::memcpy(digests.data() + offset / GuestMemory::DigestPageBytes, source.digests.data() + offset / GuestMemory::DigestPageBytes, length / GuestMemory::DigestPageBytes * sizeof(std::uint64_t));
    }

private:
    void require(std::size_t offset, std::size_t length) const {
        if (offset > size || length > size - offset) throw std::runtime_error("a plane baseline range lies outside its plane");
        if (digested && (offset % GuestMemory::DigestPageBytes != 0 || length % GuestMemory::DigestPageBytes != 0)) throw std::runtime_error("a digested plane baseline range does not cover whole pages");
    }

    std::size_t size = 0;
    bool digested = false;
    OwnedBytes<Owner> bytes;
    std::vector<std::uint64_t> digests;
};

using PlaneBaseline = OwnedBaseline<HeapOwner::DepthPlaneCopies>;

}

#endif
