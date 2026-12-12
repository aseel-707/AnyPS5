#include "prx/libSceVrHand/include/Api.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int ErrorNotInitialized = static_cast<int>(0x8a870001);
constexpr int ErrorAlreadyInitialized = static_cast<int>(0x8a870002);
constexpr int ErrorInvalidArgument = static_cast<int>(0x8a870006);

constexpr std::uint32_t MeshJointCount = 26;
constexpr std::uint32_t MeshVertexCount = 2405;
constexpr std::uint32_t MeshIndexCount = 12816;
constexpr std::uint32_t HandCount = 2;

std::mutex g_vrHandMutex;
int g_vrHandState = 0;
std::uint32_t g_vrHandStartMode = 0;
std::uint64_t g_vrHandResultSequence = 0;

struct VrHandInitializeParam {
    std::uint32_t size;
    std::uint32_t unk04;
    std::uint32_t unk08;
    std::uint32_t pad0c;
    std::uint64_t unk10;
    std::uint32_t unk18;
    std::uint32_t unk1c;
    void* workMemory;
    std::uint32_t memorySize;
    std::uint32_t memoryAlignment;
    std::uint32_t unk30;
    std::uint32_t unk34;
    std::uint32_t unk38;
    std::uint8_t unk3c;
    std::uint8_t unk3d;
    std::uint8_t pad3e[2];
};
static_assert(sizeof(VrHandInitializeParam) == 0x40);

struct VrHandStartParam {
    std::uint32_t size;
    std::uint32_t mode;
    std::uint8_t reserved[8];
};
static_assert(sizeof(VrHandStartParam) == 0x10);

struct VrHandGetMeshParam {
    std::uint32_t size;
    std::uint32_t hand;
    std::uint8_t reserved[8];
};
static_assert(sizeof(VrHandGetMeshParam) == 0x10);

struct VrHandMesh {
    std::uint32_t size;
    std::uint32_t hand;
    std::uint32_t jointCount;
    std::uint32_t vertexCount;
    std::uint32_t indexCount;
    std::uint32_t flags;
    void* vertices;
    void* normals;
    void* indices;
    void* blendWeights;
    void* blendIndices;
};
static_assert(sizeof(VrHandMesh) == 0x40);

struct VrHandGetResultParam {
    std::uint32_t size;
    std::uint32_t flags;
    std::uint64_t timestamp;
    std::uint8_t reserved[8];
};
static_assert(sizeof(VrHandGetResultParam) == 0x18);

struct VrHandJointPose {
    float position[3];
    float radius;
    float orientation[4];
    std::uint32_t validFlags;
    std::uint32_t reserved;
};
static_assert(sizeof(VrHandJointPose) == 0x28);

struct VrHandData {
    std::uint32_t isTracked;
    float confidence;
    std::uint32_t jointCount;
    std::uint32_t reserved;
    VrHandJointPose joints[MeshJointCount];
};
static_assert(sizeof(VrHandData) == 0x420);

struct VrHandResult {
    std::uint32_t size;
    std::uint32_t trackingState;
    std::uint64_t timestamp;
    std::uint64_t sequenceNumber;
    std::uint32_t mode;
    std::uint32_t reserved;
    VrHandData hands[HandCount];
};
static_assert(sizeof(VrHandResult) == 0x860);

bool CopyInPreservingErrno(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
}

bool CopyOutPreservingErrno(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
}

bool WritablePreservingErrno(void* destination, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestWritable_nid_no_patch(destination, bytes);
    errno = savedErrno;
    return ok;
}

bool AllZero(const std::uint8_t* data, std::size_t count) {
    for (std::size_t index = 0; index < count; ++index) {
        if (data[index] != 0) return false;
    }
    return true;
}

bool WriteMeshBuffers(const VrHandMesh& mesh, std::uint32_t hand) {
    constexpr std::size_t VertexFloats = static_cast<std::size_t>(MeshVertexCount) * 3;
    constexpr std::size_t WeightFloats = static_cast<std::size_t>(MeshVertexCount) * 4;
    constexpr std::size_t BlendIndexBytes = static_cast<std::size_t>(MeshVertexCount) * 4;
    constexpr std::size_t VertexBytes = VertexFloats * sizeof(float);
    constexpr std::size_t IndexBytes = static_cast<std::size_t>(MeshIndexCount) * sizeof(std::uint16_t);
    constexpr std::size_t WeightBytes = WeightFloats * sizeof(float);

    if (mesh.vertices != nullptr && !WritablePreservingErrno(mesh.vertices, VertexBytes)) return false;
    if (mesh.normals != nullptr && !WritablePreservingErrno(mesh.normals, VertexBytes)) return false;
    if (mesh.indices != nullptr && !WritablePreservingErrno(mesh.indices, IndexBytes)) return false;
    if (mesh.blendWeights != nullptr && !WritablePreservingErrno(mesh.blendWeights, WeightBytes)) return false;
    if (mesh.blendIndices != nullptr && !WritablePreservingErrno(mesh.blendIndices, BlendIndexBytes)) return false;

    if (mesh.vertices != nullptr) {
        const float mirror = hand == 0 ? -1.0f : 1.0f;
        std::vector<float> vertices(VertexFloats);
        for (std::uint32_t vertex = 0; vertex < MeshVertexCount; ++vertex) {
            const std::uint32_t joint = vertex % MeshJointCount;
            const std::uint32_t ring = vertex / MeshJointCount;
            const std::size_t base = static_cast<std::size_t>(vertex) * 3;
            vertices[base] = mirror * (0.01f + 0.002f * static_cast<float>(joint % 5));
            vertices[base + 1] = 0.001f * static_cast<float>(ring);
            vertices[base + 2] = -0.01f * static_cast<float>(joint / 5);
        }
        if (!CopyOutPreservingErrno(mesh.vertices, vertices.data(), VertexBytes)) return false;
    }

    if (mesh.normals != nullptr) {
        std::vector<float> normals(VertexFloats, 0.0f);
        for (std::uint32_t vertex = 0; vertex < MeshVertexCount; ++vertex) {
            normals[static_cast<std::size_t>(vertex) * 3 + 1] = 1.0f;
        }
        if (!CopyOutPreservingErrno(mesh.normals, normals.data(), VertexBytes)) return false;
    }

    if (mesh.indices != nullptr) {
        std::vector<std::uint16_t> indices(MeshIndexCount);
        const std::uint32_t triangleCount = MeshIndexCount / 3;
        for (std::uint32_t triangle = 0; triangle < triangleCount; ++triangle) {
            const std::uint32_t baseVertex = triangle % (MeshVertexCount - 2);
            const std::size_t base = static_cast<std::size_t>(triangle) * 3;
            indices[base] = static_cast<std::uint16_t>(baseVertex);
            indices[base + 1] = static_cast<std::uint16_t>(baseVertex + 1);
            indices[base + 2] = static_cast<std::uint16_t>(baseVertex + 2);
        }
        if (!CopyOutPreservingErrno(mesh.indices, indices.data(), IndexBytes)) return false;
    }

    if (mesh.blendWeights != nullptr) {
        std::vector<float> weights(WeightFloats, 0.0f);
        for (std::uint32_t vertex = 0; vertex < MeshVertexCount; ++vertex) {
            weights[static_cast<std::size_t>(vertex) * 4] = 1.0f;
        }
        if (!CopyOutPreservingErrno(mesh.blendWeights, weights.data(), WeightBytes)) return false;
    }

    if (mesh.blendIndices != nullptr) {
        std::vector<std::uint8_t> blendIndices(BlendIndexBytes, 0);
        for (std::uint32_t vertex = 0; vertex < MeshVertexCount; ++vertex) {
            blendIndices[static_cast<std::size_t>(vertex) * 4] = static_cast<std::uint8_t>(vertex % MeshJointCount);
        }
        if (!CopyOutPreservingErrno(mesh.blendIndices, blendIndices.data(), BlendIndexBytes)) return false;
    }

    return true;
}

}

extern "C" {

int APS5_VABI sceVrHandFinalize(void) {
    std::lock_guard lock(g_vrHandMutex);
    if (g_vrHandState == 0) {
        return 0;
    }
    g_vrHandState = 0;
    g_vrHandStartMode = 0;
    g_vrHandResultSequence = 0;
    return 0;
}

int APS5_VABI sceVrHandGetMesh(const void* param, void* mesh) {
    std::lock_guard lock(g_vrHandMutex);
    if (g_vrHandState == 0) {
        return ErrorNotInitialized;
    }
    if (param == nullptr || mesh == nullptr) {
        return ErrorInvalidArgument;
    }
    VrHandGetMeshParam localParam{};
    if (!CopyInPreservingErrno(&localParam, param, sizeof(localParam))) {
        return ErrorInvalidArgument;
    }
    if (localParam.size != sizeof(VrHandGetMeshParam) ||
        localParam.hand >= HandCount ||
        !AllZero(localParam.reserved, sizeof(localParam.reserved))) {
        return ErrorInvalidArgument;
    }
    VrHandMesh localMesh{};
    if (!CopyInPreservingErrno(&localMesh, mesh, sizeof(localMesh))) {
        return ErrorInvalidArgument;
    }
    if (localMesh.size != sizeof(VrHandMesh)) {
        return ErrorInvalidArgument;
    }
    if (!WritablePreservingErrno(mesh, sizeof(localMesh))) {
        return ErrorInvalidArgument;
    }
    if (!WriteMeshBuffers(localMesh, localParam.hand)) {
        return ErrorInvalidArgument;
    }
    localMesh.hand = localParam.hand;
    localMesh.jointCount = MeshJointCount;
    localMesh.vertexCount = MeshVertexCount;
    localMesh.indexCount = MeshIndexCount;
    localMesh.flags = 1;
    return CopyOutPreservingErrno(mesh, &localMesh, sizeof(localMesh)) ? 0 : ErrorInvalidArgument;
}

int APS5_VABI sceVrHandGetMeshSize(void* size) {
    std::lock_guard lock(g_vrHandMutex);
    if (g_vrHandState == 0) return ErrorNotInitialized;
    if (size == nullptr) return ErrorInvalidArgument;
    constexpr std::uint32_t counts[] = {MeshJointCount, MeshVertexCount, MeshIndexCount};
    std::array<std::byte, 0x1a> record{};
    std::memcpy(record.data(), counts, sizeof(counts));
    return CopyOutPreservingErrno(size, record.data(), record.size()) ? 0 : ErrorInvalidArgument;
}

int APS5_VABI sceVrHandGetResult(const void* param, void* result) {
    std::lock_guard lock(g_vrHandMutex);
    if (g_vrHandState == 0) {
        return ErrorNotInitialized;
    }
    if (param == nullptr || result == nullptr) {
        return ErrorInvalidArgument;
    }
    VrHandGetResultParam localParam{};
    if (!CopyInPreservingErrno(&localParam, param, sizeof(localParam))) {
        return ErrorInvalidArgument;
    }
    if (localParam.size != sizeof(VrHandGetResultParam) ||
        localParam.flags != 0 ||
        !AllZero(localParam.reserved, sizeof(localParam.reserved))) {
        return ErrorInvalidArgument;
    }
    const bool active = g_vrHandState == 2;
    const std::uint64_t nextSequence = active ? g_vrHandResultSequence + 1 : 0;
    VrHandResult localResult{};
    localResult.size = sizeof(VrHandResult);
    localResult.trackingState = active ? 1u : 0u;
    localResult.timestamp = localParam.timestamp;
    localResult.sequenceNumber = nextSequence;
    localResult.mode = active ? g_vrHandStartMode : 0u;
    for (std::uint32_t hand = 0; hand < HandCount; ++hand) {
        localResult.hands[hand].isTracked = 0;
        localResult.hands[hand].confidence = 0.0f;
        localResult.hands[hand].jointCount = MeshJointCount;
        for (std::uint32_t joint = 0; joint < MeshJointCount; ++joint) {
            localResult.hands[hand].joints[joint].orientation[3] = 1.0f;
        }
    }
    if (!WritablePreservingErrno(result, sizeof(localResult))) {
        return ErrorInvalidArgument;
    }
    if (!CopyOutPreservingErrno(result, &localResult, sizeof(localResult))) {
        return ErrorInvalidArgument;
    }
    if (active) {
        g_vrHandResultSequence = nextSequence;
    }
    return 0;
}

int APS5_VABI sceVrHandInitialize(const void* param) {
    std::lock_guard lock(g_vrHandMutex);
    if (g_vrHandState != 0) {
        return ErrorAlreadyInitialized;
    }
    if (param == nullptr) {
        return ErrorInvalidArgument;
    }
    VrHandInitializeParam localParam{};
    if (!CopyInPreservingErrno(&localParam, param, sizeof(localParam))) {
        return ErrorInvalidArgument;
    }
    if (localParam.size != sizeof(VrHandInitializeParam) ||
        localParam.unk04 != 0 ||
        localParam.unk08 < 0x100 || localParam.unk08 > 0x2ff ||
        localParam.unk10 > 0x1fff ||
        localParam.unk18 > 6 ||
        localParam.unk1c > 7 ||
        localParam.workMemory == nullptr ||
        localParam.memorySize < 0x3c00000 ||
        localParam.memoryAlignment < 0x10000 ||
        localParam.unk30 > 1 ||
        (localParam.unk34 != 0 && localParam.unk34 != 1 && localParam.unk34 != 32) ||
        localParam.unk38 != 0 ||
        localParam.unk3c != 0 || localParam.unk3d != 0) {
        return ErrorInvalidArgument;
    }
    g_vrHandState = 1;
    g_vrHandStartMode = 0;
    g_vrHandResultSequence = 0;
    return 0;
}

int APS5_VABI sceVrHandQueryMemory(const void* param, void* result) {
    constexpr int errInvalidArg = static_cast<int>(0x8a870006);
    if (param == nullptr || result == nullptr) return errInvalidArg;
    std::uint32_t size = 0;
    if (!CopyInPreservingErrno(&size, param, sizeof(size)) || size != 0x20) return errInvalidArg;
    std::array<std::uint8_t, 0x20> input{};
    if (!CopyInPreservingErrno(input.data(), param, sizeof(input))) return errInvalidArg;
    for (std::size_t index = 4; index < 0x20; ++index) if (input[index] != 0) return errInvalidArg;
    struct MemoryInfo {
        std::uint32_t memorySize{0x3c00000};
        std::uint32_t alignment{0x10000};
        std::uint8_t reserved[0x14]{};
    };
    static_assert(sizeof(MemoryInfo) == 28);
    const MemoryInfo info{};
    if (!CopyOutPreservingErrno(result, &info, sizeof(info))) return errInvalidArg;
    return 0;
}

int APS5_VABI sceVrHandStart(const void* param) {
    std::lock_guard lock(g_vrHandMutex);
    if (g_vrHandState == 0) {
        return ErrorNotInitialized;
    }
    if (param == nullptr) {
        return ErrorInvalidArgument;
    }
    VrHandStartParam localParam{};
    if (!CopyInPreservingErrno(&localParam, param, sizeof(localParam))) {
        return ErrorInvalidArgument;
    }
    if (localParam.size != sizeof(VrHandStartParam) || localParam.mode > 2) {
        return ErrorInvalidArgument;
    }
    g_vrHandState = 2;
    g_vrHandStartMode = localParam.mode;
    return 0;
}

int APS5_VABI sceVrHandStop(void) {
    std::lock_guard lock(g_vrHandMutex);
    if (g_vrHandState == 0) {
        return ErrorNotInitialized;
    }
    if (g_vrHandState == 2) {
        g_vrHandState = 1;
        g_vrHandStartMode = 0;
    }
    return 0;
}

}
