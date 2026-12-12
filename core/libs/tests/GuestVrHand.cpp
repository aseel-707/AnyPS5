#include "prx/libSceVrHand/include/Api.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void ClobberErrno(std::uintptr_t, std::size_t) {
    errno = 99;
}

void Require(bool value) { if (!value) std::abort(); }

constexpr int kErrNotInit = static_cast<int>(0x8a870001);
constexpr int kErrAlreadyInit = static_cast<int>(0x8a870002);
constexpr int kErrInvalidArg = static_cast<int>(0x8a870006);
constexpr std::uint8_t kFill = 0xaa;
constexpr std::uint32_t kJointCount = 26;
constexpr std::uint32_t kVertexCount = 2405;
constexpr std::uint32_t kIndexCount = 12816;

struct TestInitParam {
    std::uint32_t size{0x40};
    std::uint32_t unk04{0};
    std::uint32_t unk08{0x100};
    std::uint32_t pad0c{0};
    std::uint64_t unk10{0};
    std::uint32_t unk18{0};
    std::uint32_t unk1c{0};
    void* workMemory{nullptr};
    std::uint32_t memorySize{0x3c00000};
    std::uint32_t memoryAlignment{0x10000};
    std::uint32_t unk30{0};
    std::uint32_t unk34{0};
    std::uint32_t unk38{0};
    std::uint8_t unk3c{0};
    std::uint8_t unk3d{0};
    std::uint8_t pad3e[2]{};
};

struct TestStartParam {
    std::uint32_t size{0x10};
    std::uint32_t mode{0};
    std::uint8_t reserved[8]{};
};

struct TestGetMeshParam {
    std::uint32_t size{0x10};
    std::uint32_t hand{0};
    std::uint8_t reserved[8]{};
};

struct TestMesh {
    std::uint32_t size{0x40};
    std::uint32_t hand{0};
    std::uint32_t jointCount{0};
    std::uint32_t vertexCount{0};
    std::uint32_t indexCount{0};
    std::uint32_t flags{0};
    void* vertices{nullptr};
    void* normals{nullptr};
    void* indices{nullptr};
    void* blendWeights{nullptr};
    void* blendIndices{nullptr};
};

struct TestGetResultParam {
    std::uint32_t size{0x18};
    std::uint32_t flags{0};
    std::uint64_t timestamp{0};
    std::uint8_t reserved[8]{};
};

struct TestJointPose {
    float position[3]{};
    float radius{0.0f};
    float orientation[4]{};
    std::uint32_t validFlags{0};
    std::uint32_t reserved{0};
};

struct TestHandData {
    std::uint32_t isTracked{0};
    float confidence{0.0f};
    std::uint32_t jointCount{0};
    std::uint32_t reserved{0};
    TestJointPose joints[kJointCount]{};
};

struct TestResult {
    std::uint32_t size{0};
    std::uint32_t trackingState{0};
    std::uint64_t timestamp{0};
    std::uint64_t sequenceNumber{0};
    std::uint32_t mode{0};
    std::uint32_t reserved{0};
    TestHandData hands[2]{};
};

struct GuardedRegion {
    std::size_t pageSize{0};
    unsigned char* memory{nullptr};

    GuardedRegion() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = static_cast<std::size_t>(info.dwPageSize);
        memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(memory != nullptr);
        DWORD previous;
        Require(VirtualProtect(memory + pageSize, pageSize, PAGE_NOACCESS, &previous) != 0);
#else
        const long nativePageSize = sysconf(_SC_PAGESIZE);
        Require(nativePageSize > 0);
        pageSize = static_cast<std::size_t>(nativePageSize);
        void* allocation = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(allocation != MAP_FAILED);
        memory = static_cast<unsigned char*>(allocation);
        Require(mprotect(memory + pageSize, pageSize, PROT_NONE) == 0);
#endif
    }

    ~GuardedRegion() {
#ifdef _WIN32
        VirtualFree(memory, 0, MEM_RELEASE);
#else
        munmap(memory, pageSize * 2);
#endif
    }
};

std::array<std::uint8_t, 0x40> ValidParam() {
    std::array<std::uint8_t, 0x40> param{};
    param[0] = 0x20;
    return param;
}

bool Untouched(const std::array<std::uint8_t, 0x28>& out) {
    for (const auto value : out) if (value != kFill) return false;
    return true;
}

void CheckMeshSize() {
    constexpr std::array<std::uint8_t, 0x1a> expected{
        0x1a, 0, 0, 0, 0x65, 0x09, 0, 0, 0x10, 0x32, 0, 0,
    };
    std::array<std::uint8_t, 32> buffer;
    buffer.fill(kFill);
    errno = 71;
    Require(sceVrHandGetMeshSize(buffer.data() + 1) == 0);
    Require(errno == 71);
    Require(std::memcmp(buffer.data() + 1, expected.data(), expected.size()) == 0);
    Require(buffer[0] == kFill);
    for (std::size_t i = 1 + expected.size(); i < buffer.size(); ++i) Require(buffer[i] == kFill);
}

int Query(const std::array<std::uint8_t, 0x40>& param, std::array<std::uint8_t, 0x28>& out) {
    out.fill(kFill);
    return sceVrHandQueryMemory(param.data(), out.data());
}

void CheckMesh(GuardedRegion& region) {
    auto* const badPtr = reinterpret_cast<void*>(std::uintptr_t{0x10});
    TestGetMeshParam meshParam{};
    TestMesh mesh{};

    Require(sceVrHandGetMesh(nullptr, &mesh) == kErrInvalidArg);
    Require(sceVrHandGetMesh(&meshParam, nullptr) == kErrInvalidArg);
    Require(sceVrHandGetMesh(nullptr, nullptr) == kErrInvalidArg);

    errno = 71;
    Require(sceVrHandGetMesh(badPtr, &mesh) == kErrInvalidArg);
    Require(errno == 71);
    errno = 71;
    Require(sceVrHandGetMesh(&meshParam, badPtr) == kErrInvalidArg);
    Require(errno == 71);

    auto* const spanningParam = region.memory + region.pageSize - 8;
    std::memset(spanningParam, 0, 8);
    spanningParam[0] = 0x10;
    errno = 71;
    Require(sceVrHandGetMesh(spanningParam, &mesh) == kErrInvalidArg);
    Require(errno == 71);

    auto* const spanningMesh = region.memory + region.pageSize - 0x20;
    std::memset(spanningMesh, 0, 0x20);
    spanningMesh[0] = 0x40;
    errno = 71;
    Require(sceVrHandGetMesh(&meshParam, spanningMesh) == kErrInvalidArg);
    Require(errno == 71);

    TestGetMeshParam badParam{};
    badParam.size = 0x20;
    Require(sceVrHandGetMesh(&badParam, &mesh) == kErrInvalidArg);
    badParam = TestGetMeshParam{};
    badParam.hand = 2;
    Require(sceVrHandGetMesh(&badParam, &mesh) == kErrInvalidArg);
    badParam.hand = 0xffffffffu;
    Require(sceVrHandGetMesh(&badParam, &mesh) == kErrInvalidArg);
    for (std::size_t index = 0; index < sizeof(badParam.reserved); ++index) {
        badParam = TestGetMeshParam{};
        badParam.reserved[index] = 1;
        Require(sceVrHandGetMesh(&badParam, &mesh) == kErrInvalidArg);
    }

    TestMesh badMesh{};
    badMesh.size = 0x20;
    Require(sceVrHandGetMesh(&meshParam, &badMesh) == kErrInvalidArg);

    auto* const boundaryParam = region.memory + region.pageSize - sizeof(TestGetMeshParam);
    std::memcpy(boundaryParam, &meshParam, sizeof(meshParam));
    errno = 71;
    Require(sceVrHandGetMesh(boundaryParam, &mesh) == 0);
    Require(errno == 71);
    Require(mesh.hand == 0);
    Require(mesh.jointCount == kJointCount);
    Require(mesh.vertexCount == kVertexCount);
    Require(mesh.indexCount == kIndexCount);
    Require(mesh.flags == 1);

    mesh = TestMesh{};
    auto* const boundaryMesh = region.memory + region.pageSize - sizeof(TestMesh);
    std::memcpy(boundaryMesh, &mesh, sizeof(mesh));
    errno = 71;
    Require(sceVrHandGetMesh(&meshParam, boundaryMesh) == 0);
    Require(errno == 71);
    TestMesh outBoundaryMesh{};
    std::memcpy(&outBoundaryMesh, boundaryMesh, sizeof(outBoundaryMesh));
    Require(outBoundaryMesh.hand == 0);
    Require(outBoundaryMesh.jointCount == kJointCount);
    Require(outBoundaryMesh.vertexCount == kVertexCount);
    Require(outBoundaryMesh.indexCount == kIndexCount);
    Require(outBoundaryMesh.flags == 1);

    std::vector<float> leftVertices(static_cast<std::size_t>(kVertexCount) * 3, 0.0f);
    std::vector<float> rightVertices(static_cast<std::size_t>(kVertexCount) * 3, 0.0f);
    std::vector<float> normals(static_cast<std::size_t>(kVertexCount) * 3, 0.0f);
    std::vector<std::uint16_t> indices(kIndexCount, 0xffffu);
    std::vector<float> weights(static_cast<std::size_t>(kVertexCount) * 4, 0.0f);
    std::vector<std::uint8_t> blendIndices(static_cast<std::size_t>(kVertexCount) * 4, 0xffu);

    TestMesh fullMesh{};
    fullMesh.vertices = leftVertices.data();
    fullMesh.normals = normals.data();
    fullMesh.indices = indices.data();
    fullMesh.blendWeights = weights.data();
    fullMesh.blendIndices = blendIndices.data();

    meshParam = TestGetMeshParam{};
    meshParam.hand = 0;
    errno = 71;
    Require(sceVrHandGetMesh(&meshParam, &fullMesh) == 0);
    Require(errno == 71);
    Require(fullMesh.hand == 0);
    Require(fullMesh.jointCount == kJointCount);
    Require(fullMesh.vertexCount == kVertexCount);
    Require(fullMesh.indexCount == kIndexCount);
    Require(fullMesh.flags == 1);

    for (std::uint32_t v = 0; v < kVertexCount; ++v) {
        const std::size_t base = static_cast<std::size_t>(v) * 3;
        Require(leftVertices[base] < 0.0f);
        Require(std::fabs(normals[base]) < 1e-6f);
        Require(std::fabs(normals[base + 1] - 1.0f) < 1e-6f);
        Require(std::fabs(normals[base + 2]) < 1e-6f);
        const std::size_t wBase = static_cast<std::size_t>(v) * 4;
        const float sum = weights[wBase] + weights[wBase + 1] + weights[wBase + 2] + weights[wBase + 3];
        Require(std::fabs(sum - 1.0f) < 1e-6f);
        Require(blendIndices[wBase] < kJointCount);
    }
    for (const auto index : indices) {
        Require(index < kVertexCount);
    }

    TestMesh rightMesh{};
    rightMesh.vertices = rightVertices.data();
    meshParam.hand = 1;
    Require(sceVrHandGetMesh(&meshParam, &rightMesh) == 0);
    Require(rightMesh.hand == 1);
    Require(rightMesh.jointCount == kJointCount);
    for (std::uint32_t v = 0; v < kVertexCount; ++v) {
        const std::size_t base = static_cast<std::size_t>(v) * 3;
        Require(std::fabs(leftVertices[base] + rightVertices[base]) < 1e-6f);
        Require(std::fabs(leftVertices[base + 1] - rightVertices[base + 1]) < 1e-6f);
        Require(std::fabs(leftVertices[base + 2] - rightVertices[base + 2]) < 1e-6f);
    }

    void* const guarded = region.memory + region.pageSize;
    for (int slot = 0; slot < 5; ++slot) {
        TestMesh faultMesh{};
        faultMesh.vertices = slot == 0 ? guarded : static_cast<void*>(leftVertices.data());
        faultMesh.normals = slot == 1 ? guarded : static_cast<void*>(normals.data());
        faultMesh.indices = slot == 2 ? guarded : static_cast<void*>(indices.data());
        faultMesh.blendWeights = slot == 3 ? guarded : static_cast<void*>(weights.data());
        faultMesh.blendIndices = slot == 4 ? guarded : static_cast<void*>(blendIndices.data());
        errno = 71;
        Require(sceVrHandGetMesh(&meshParam, &faultMesh) == kErrInvalidArg);
        Require(errno == 71);
        Require(faultMesh.flags == 0);
    }
}

void CheckResultValues(const TestResult& result, std::uint32_t expectedTrackingState, std::uint32_t expectedMode,
                       std::uint64_t expectedTimestamp, std::uint64_t expectedSequence) {
    Require(result.size == sizeof(TestResult));
    Require(result.trackingState == expectedTrackingState);
    Require(result.mode == expectedMode);
    Require(result.timestamp == expectedTimestamp);
    Require(result.sequenceNumber == expectedSequence);
    Require(result.reserved == 0);
    for (const auto& hand : result.hands) {
        Require(hand.isTracked == 0);
        Require(hand.confidence == 0.0f);
        Require(hand.jointCount == kJointCount);
        Require(hand.reserved == 0);
        for (const auto& joint : hand.joints) {
            Require(joint.position[0] == 0.0f && joint.position[1] == 0.0f && joint.position[2] == 0.0f);
            Require(joint.radius == 0.0f);
            Require(joint.orientation[0] == 0.0f && joint.orientation[1] == 0.0f &&
                    joint.orientation[2] == 0.0f && joint.orientation[3] == 1.0f);
            Require(joint.validFlags == 0);
            Require(joint.reserved == 0);
        }
    }
}

void CheckResultErrors(GuardedRegion& region) {
    auto* const badPtr = reinterpret_cast<void*>(std::uintptr_t{0x10});
    TestGetResultParam resultParam{};
    TestResult result{};
    std::memset(static_cast<void*>(&result), kFill, sizeof(result));

    Require(sceVrHandGetResult(nullptr, &result) == kErrInvalidArg);
    Require(sceVrHandGetResult(&resultParam, nullptr) == kErrInvalidArg);
    Require(sceVrHandGetResult(nullptr, nullptr) == kErrInvalidArg);

    errno = 71;
    Require(sceVrHandGetResult(badPtr, &result) == kErrInvalidArg);
    Require(errno == 71);
    errno = 71;
    Require(sceVrHandGetResult(&resultParam, badPtr) == kErrInvalidArg);
    Require(errno == 71);

    auto* const spanningParam = region.memory + region.pageSize - 8;
    std::memset(spanningParam, 0, 8);
    spanningParam[0] = 0x18;
    errno = 71;
    Require(sceVrHandGetResult(spanningParam, &result) == kErrInvalidArg);
    Require(errno == 71);

    auto* const spanningResult = region.memory + region.pageSize - 0x40;
    std::memset(spanningResult, kFill, 0x40);
    errno = 71;
    Require(sceVrHandGetResult(&resultParam, spanningResult) == kErrInvalidArg);
    Require(errno == 71);
    for (std::size_t index = 0; index < 0x40; ++index) {
        Require(spanningResult[index] == kFill);
    }

    TestGetResultParam badParam{};
    badParam.size = 0x10;
    Require(sceVrHandGetResult(&badParam, &result) == kErrInvalidArg);
    badParam = TestGetResultParam{};
    badParam.flags = 1;
    Require(sceVrHandGetResult(&badParam, &result) == kErrInvalidArg);
    for (std::size_t index = 0; index < sizeof(badParam.reserved); ++index) {
        badParam = TestGetResultParam{};
        badParam.reserved[index] = 1;
        Require(sceVrHandGetResult(&badParam, &result) == kErrInvalidArg);
    }

    auto* const resultBytes = reinterpret_cast<const std::uint8_t*>(&result);
    for (std::size_t index = 0; index < sizeof(result); ++index) {
        Require(resultBytes[index] == kFill);
    }
}

}

int main() {
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(ClobberErrno);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(ClobberErrno);
    std::array<std::uint8_t, 0x28> out{};
    auto param = ValidParam();

    out.fill(kFill);
    auto* const badPtr = reinterpret_cast<void*>(std::uintptr_t{0x10});
    errno = 71;
    Require(sceVrHandQueryMemory(badPtr, out.data()) == kErrInvalidArg && Untouched(out));
    Require(errno == 71);
    errno = 71;
    Require(sceVrHandQueryMemory(param.data(), badPtr) == kErrInvalidArg);
    Require(errno == 71);
    Require(sceVrHandQueryMemory(nullptr, out.data()) == kErrInvalidArg && Untouched(out));
    Require(sceVrHandQueryMemory(param.data(), nullptr) == kErrInvalidArg);

    GuardedRegion region;
    auto* const boundaryParam = region.memory + region.pageSize - 0x20;
    std::memset(boundaryParam, 0, 0x20);
    boundaryParam[0] = 0x20;
    out.fill(kFill);
    errno = 71;
    Require(sceVrHandQueryMemory(boundaryParam, out.data()) == 0);
    Require(errno == 71);

    auto* const spanningParam = region.memory + region.pageSize - 0x10;
    spanningParam[0] = 0x20;
    out.fill(kFill);
    errno = 71;
    Require(sceVrHandQueryMemory(spanningParam, out.data()) == kErrInvalidArg && Untouched(out));
    Require(errno == 71);

    auto* const boundaryOut = region.memory + region.pageSize - 28;
    std::memset(boundaryOut, kFill, 28);
    errno = 71;
    Require(sceVrHandQueryMemory(param.data(), boundaryOut) == 0);
    Require(errno == 71);

    auto* const spanningOut = region.memory + region.pageSize - 8;
    errno = 71;
    Require(sceVrHandQueryMemory(param.data(), spanningOut) == kErrInvalidArg);
    Require(errno == 71);

    for (const std::uint32_t size : {0u, 0x1fu, 0x21u, 0x40u, 0x120u, 0x10020u, 0x1000020u}) {
        param = ValidParam();
        std::memcpy(param.data(), &size, sizeof(size));
        Require(Query(param, out) == kErrInvalidArg && Untouched(out));
    }
    for (std::size_t index = 4; index < 0x20; ++index) {
        param = ValidParam();
        param[index] = 1;
        Require(Query(param, out) == kErrInvalidArg && Untouched(out));
    }

    param = ValidParam();
    std::memset(param.data() + 0x20, 0xcc, 0x20);
    Require(Query(param, out) == 0);
    std::uint32_t at0 = 0;
    std::uint32_t at4 = 0;
    std::memcpy(&at0, out.data(), sizeof(at0));
    std::memcpy(&at4, out.data() + 4, sizeof(at4));
    Require(at0 == 0x3c00000);
    Require(at4 == 0x10000);
    for (std::size_t index = 8; index < 0x1c; ++index) Require(out[index] == 0);
    for (std::size_t index = 0x1c; index < out.size(); ++index) Require(out[index] == kFill);
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(nullptr);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);

    Require(sceVrHandStop() == kErrNotInit);
    TestStartParam startParam{};
    Require(sceVrHandStart(&startParam) == kErrNotInit);
    TestGetMeshParam meshParam{};
    TestMesh mesh{};
    Require(sceVrHandGetMesh(nullptr, nullptr) == kErrNotInit);
    Require(sceVrHandGetMesh(&meshParam, &mesh) == kErrNotInit && mesh.flags == 0);
    out.fill(kFill);
    Require(sceVrHandGetMeshSize(nullptr) == kErrNotInit);
    Require(sceVrHandGetMeshSize(out.data()) == kErrNotInit && Untouched(out));
    TestGetResultParam resultParam{};
    TestResult result{};
    std::memset(static_cast<void*>(&result), kFill, sizeof(result));
    Require(sceVrHandGetResult(nullptr, nullptr) == kErrNotInit);
    Require(sceVrHandGetResult(&resultParam, &result) == kErrNotInit);
    for (std::size_t i = 0; i < sizeof(result); ++i) {
        Require(reinterpret_cast<const std::uint8_t*>(&result)[i] == kFill);
    }
    Require(sceVrHandFinalize() == 0);

    Require(sceVrHandInitialize(nullptr) == kErrInvalidArg);
    TestInitParam initParam{};
    Require(sceVrHandInitialize(&initParam) == kErrInvalidArg);
    std::uint8_t dummyMemory[16]{};
    initParam.workMemory = dummyMemory;
    Require(sceVrHandInitialize(&initParam) == 0);
    Require(sceVrHandInitialize(&initParam) == kErrAlreadyInit);
    Require(sceVrHandGetMeshSize(nullptr) == kErrInvalidArg);
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(ClobberErrno);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(ClobberErrno);
    CheckMeshSize();
    auto* const meshBoundary = region.memory + region.pageSize - 0x1a;
    std::memset(meshBoundary, kFill, 0x1a);
    Require(sceVrHandGetMeshSize(meshBoundary) == 0 && meshBoundary[0x19] == 0);
    errno = 71;
    Require(sceVrHandGetMeshSize(region.memory + region.pageSize) == kErrInvalidArg);
    Require(errno == 71);
    CheckMesh(region);
    CheckResultErrors(region);

    resultParam = TestGetResultParam{};
    resultParam.timestamp = 123456789ull;
    std::memset(static_cast<void*>(&result), kFill, sizeof(result));
    errno = 71;
    Require(sceVrHandGetResult(&resultParam, &result) == 0);
    Require(errno == 71);
    CheckResultValues(result, 0, 0, 123456789ull, 0);
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(nullptr);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);

    Require(sceVrHandStop() == 0);
    Require(sceVrHandStart(nullptr) == kErrInvalidArg);
    TestStartParam badStart{};
    badStart.size = 0x20;
    Require(sceVrHandStart(&badStart) == kErrInvalidArg);
    badStart.size = 0x10;
    badStart.mode = 5;
    Require(sceVrHandStart(&badStart) == kErrInvalidArg);

    Require(sceVrHandStart(&startParam) == 0);
    Require(sceVrHandStart(&startParam) == 0);
    CheckMeshSize();
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(ClobberErrno);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(ClobberErrno);
    CheckMesh(region);
    CheckResultErrors(region);

    resultParam.timestamp = 1000ull;
    errno = 71;
    Require(sceVrHandGetResult(&resultParam, &result) == 0);
    Require(errno == 71);
    CheckResultValues(result, 1, 0, 1000ull, 1);

    errno = 71;
    Require(sceVrHandGetResult(&resultParam, region.memory + region.pageSize) == kErrInvalidArg);
    Require(errno == 71);

    startParam.mode = 2;
    Require(sceVrHandStart(&startParam) == 0);
    resultParam.timestamp = 2000ull;
    errno = 71;
    Require(sceVrHandGetResult(&resultParam, &result) == 0);
    Require(errno == 71);
    CheckResultValues(result, 1, 2, 2000ull, 2);

    auto* const boundaryResultParam = region.memory + region.pageSize - sizeof(TestGetResultParam);
    std::memcpy(boundaryResultParam, &resultParam, sizeof(resultParam));
    errno = 71;
    Require(sceVrHandGetResult(boundaryResultParam, &result) == 0);
    Require(errno == 71);
    CheckResultValues(result, 1, 2, 2000ull, 3);

    auto* const boundaryResult = region.memory + region.pageSize - sizeof(TestResult);
    errno = 71;
    Require(sceVrHandGetResult(&resultParam, boundaryResult) == 0);
    Require(errno == 71);
    TestResult outBoundaryResult{};
    std::memcpy(&outBoundaryResult, boundaryResult, sizeof(outBoundaryResult));
    CheckResultValues(outBoundaryResult, 1, 2, 2000ull, 4);

    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(nullptr);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);

    Require(sceVrHandStop() == 0);
    CheckMeshSize();
    resultParam.timestamp = 3000ull;
    Require(sceVrHandGetResult(&resultParam, &result) == 0);
    CheckResultValues(result, 0, 0, 3000ull, 0);
    Require(sceVrHandStop() == 0);

    Require(sceVrHandFinalize() == 0);
    out.fill(kFill);
    Require(sceVrHandGetMeshSize(out.data()) == kErrNotInit && Untouched(out));
    mesh = TestMesh{};
    Require(sceVrHandGetMesh(&meshParam, &mesh) == kErrNotInit && mesh.flags == 0);
    std::memset(static_cast<void*>(&result), kFill, sizeof(result));
    Require(sceVrHandGetResult(&resultParam, &result) == kErrNotInit);
    for (std::size_t i = 0; i < sizeof(result); ++i) {
        Require(reinterpret_cast<const std::uint8_t*>(&result)[i] == kFill);
    }
    Require(sceVrHandStop() == kErrNotInit);

    return 0;
}
