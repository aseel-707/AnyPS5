#include "prx/libSceAgcDriver/Graphics/include/VertexInput.hpp"
#include "InstanceOnlyIndexedPositions_spv.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <optional>
#include <span>
#include <stdexcept>

namespace {

using namespace AgcDriver::Graphics;

constexpr std::array<std::uint32_t, 3> Input{2u, 5u, 65536u};
constexpr std::array<float, 2> Rows{-0.5f, 0.5f};
using Observed = std::array<std::array<std::uint32_t, 4>, 8>;
struct Data {
    Observed positions;
    std::array<std::uint32_t, 3> indices;
    std::array<float, 2> rows;
};

template<typename TAttributes>
auto ZeroFrom(const TAttributes& attributes, bool preserve) {
    if constexpr (requires { ZeroFetchVertex(attributes, preserve); }) {
        return ZeroFetchVertex(attributes, preserve);
    } else {
        return ZeroFetchVertex(attributes);
    }
}

std::array<std::uint32_t, 3> SubmitIndices(std::span<const ShaderRecompiler::VertexAttribute> attributes, bool preserve) {
    auto result = Input;
    const auto bytes = std::as_writable_bytes(std::span(result));
    const auto range = DrawIndexRange(bytes, sizeof(result[0]), false);
    Require(range && range->lowest == 2u && range->highest == 65536u, "missing outlier control");
    if (const auto limit = ZeroFrom(attributes, preserve); limit && range->highest >= *limit && range->highest - *limit >= 0x10000u) {
        ClampDrawIndices(bytes, sizeof(result[0]), false, *limit);
    }
    return result;
}

bool Matches(const Observed& actual, bool preserve) {
    Observed expected{};
    for (std::size_t row = 0; row < Rows.size(); ++row) {
        for (unsigned slot = 0; slot < 4u; ++slot) {
            if ((slot < 3u) != preserve) continue;
            expected[4u * row + slot] = {1u, std::bit_cast<std::uint32_t>(-0.75f + 0.5f * static_cast<float>(slot)), std::bit_cast<std::uint32_t>(Rows[row]), preserve ? Input[slot] : 0u};
        }
    }
    return actual == expected;
}

int Unavailable(const char* reason) {
    if (std::getenv("ANYPS5_REQUIRE_VULKAN") != nullptr) throw std::runtime_error(reason);
    std::printf("skipped: %s\n", reason);
    return 77;
}

void Draw(const vk::raii::PhysicalDevice& physical, std::uint32_t family) {
    constexpr float priority = 1;
    const vk::DeviceQueueCreateInfo queueInfo({}, family, 1, &priority);
    vk::PhysicalDeviceFeatures features{};
    features.vertexPipelineStoresAndAtomics = true;
    const vk::raii::Device device(physical, vk::DeviceCreateInfo({}, queueInfo, {}, {}, &features));
    const vk::raii::Queue queue(device, family, 0);

    const auto usage = vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eStorageBuffer;
    vk::raii::DeviceMemory memory(nullptr);
    const vk::raii::Buffer buffer(device, vk::BufferCreateInfo({}, sizeof(Data), usage));
    const auto requirements = buffer.getMemoryRequirements();
    const auto props = physical.getMemoryProperties();
    const auto required = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    std::uint32_t type = 0;
    while (type < props.memoryTypeCount
           && ((requirements.memoryTypeBits & (1u << type)) == 0 || (props.memoryTypes[type].propertyFlags & required) != required)) ++type;
    Require(type < props.memoryTypeCount, "CPU Vulkan device has no coherent host buffer");
    memory = vk::raii::DeviceMemory(device, vk::MemoryAllocateInfo(requirements.size, type));
    buffer.bindMemory(*memory, 0);

    Context graphics{};
    graphics.physical = *physical;
    graphics.limits = static_cast<VkPhysicalDeviceLimits>(physical.getProperties().limits);
    graphics.formatProperties = physical.getDispatcher()->vkGetPhysicalDeviceFormatProperties;
    ShaderRecompiler::VertexAttribute attribute{};
    attribute.components = 1u;
    attribute.fetchIndex = 1u;
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(Rows.data()));
    attribute.resource.fields = {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (4u << 16u), 2u, 22u << 12u};
    const std::array attributes{attribute};
    const auto inputs = BuildVertexInputLayout(graphics, attributes);
    Require(inputs.bindings.size() == 1u && inputs.bindings.front().inputRate == VK_VERTEX_INPUT_RATE_INSTANCE, "not an instance-rate binding");
    Require(inputs.attributes.size() == 1u && inputs.attributes.front().format == VK_FORMAT_R32_SFLOAT, "not a float attribute");
    const vk::VertexInputBindingDescription binding(inputs.bindings.front());
    const vk::VertexInputAttributeDescription element(inputs.attributes.front());
    const vk::PipelineVertexInputStateCreateInfo input({}, binding, element);

    const vk::DescriptorSetLayoutBinding observed(0, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eVertex);
    const vk::raii::DescriptorSetLayout setLayout(device, vk::DescriptorSetLayoutCreateInfo({}, observed));
    const vk::raii::PipelineLayout layout(device, vk::PipelineLayoutCreateInfo({}, *setLayout));
    const vk::DescriptorPoolSize poolSize(vk::DescriptorType::eStorageBuffer, 1);
    const vk::raii::DescriptorPool pool(device, vk::DescriptorPoolCreateInfo(vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 1, poolSize));
    const vk::raii::DescriptorSets sets(device, vk::DescriptorSetAllocateInfo(*pool, *setLayout));
    const vk::DescriptorBufferInfo output(*buffer, 0, sizeof(Observed));
    const vk::WriteDescriptorSet write(*sets.front(), 0, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &output);
    device.updateDescriptorSets(write, {});

    const vk::SubpassDescription subpass({}, vk::PipelineBindPoint::eGraphics);
    const vk::raii::RenderPass pass(device, vk::RenderPassCreateInfo({}, {}, subpass));
    const vk::raii::Framebuffer framebuffer(device, vk::FramebufferCreateInfo({}, *pass, {}, 1, 1, 1));
    const vk::raii::ShaderModule shader(device, vk::ShaderModuleCreateInfo({}, sizeof(INSTANCE_ONLY_INDEXED_POSITIONS_SPV), INSTANCE_ONLY_INDEXED_POSITIONS_SPV));
    const vk::PipelineShaderStageCreateInfo stage({}, vk::ShaderStageFlagBits::eVertex, *shader, "main");
    const vk::PipelineInputAssemblyStateCreateInfo assembly({}, vk::PrimitiveTopology::eTriangleList);
    vk::PipelineRasterizationStateCreateInfo raster{};
    raster.rasterizerDiscardEnable = true;
    raster.lineWidth = 1.0f;
    const vk::GraphicsPipelineCreateInfo pipelineInfo({}, stage, &input, &assembly, nullptr, nullptr, &raster, nullptr, nullptr, nullptr, nullptr, *layout, *pass);
    const vk::raii::Pipeline pipeline(device, nullptr, pipelineInfo);

    const vk::raii::CommandPool commands(device, vk::CommandPoolCreateInfo({}, family));
    const vk::raii::CommandBuffers list(device, vk::CommandBufferAllocateInfo(*commands, vk::CommandBufferLevel::ePrimary, 1));
    const auto& cmd = list.front();
    cmd.begin({});
    cmd.beginRenderPass(vk::RenderPassBeginInfo(*pass, *framebuffer, {{0, 0}, {1, 1}}), vk::SubpassContents::eInline);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout, 0, *sets.front(), {});
    cmd.bindVertexBuffers(0, *buffer, static_cast<vk::DeviceSize>(offsetof(Data, rows)));
    cmd.bindIndexBuffer(*buffer, offsetof(Data, indices), vk::IndexType::eUint32);
    cmd.drawIndexed(Input.size(), Rows.size(), 0, 0, 0);
    cmd.endRenderPass();
    const vk::MemoryBarrier readback(vk::AccessFlagBits::eShaderWrite, vk::AccessFlagBits::eHostRead);
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eVertexShader, vk::PipelineStageFlagBits::eHost, {}, readback, {}, {});
    cmd.end();

    for (const bool preserve : {false, true}) {
        Data data{{}, SubmitIndices(attributes, preserve), Rows};
        auto* mapped = memory.mapMemory(0, sizeof(Data));
        std::memcpy(mapped, &data, sizeof(data));
        memory.unmapMemory();
        queue.submit(vk::SubmitInfo({}, {}, *cmd), nullptr);
        queue.waitIdle();
        mapped = memory.mapMemory(0, sizeof(Data));
        std::memcpy(&data, mapped, sizeof(data));
        memory.unmapMemory();
        std::printf("preserve=%u", static_cast<unsigned>(preserve));
        for (unsigned row = 0; row < Rows.size(); ++row) {
            std::printf(" row%u=[", row);
            for (unsigned slot = 0; slot < 4u; ++slot) {
                const auto& pos = data.positions[4u * row + slot];
                if (pos[0]) std::printf(" %u:(%.2f,%.2f)", pos[3], std::bit_cast<float>(pos[1]), std::bit_cast<float>(pos[2]));
            }
            std::printf(" ]");
        }
        std::puts("");
        Require(Matches(data.positions, preserve), preserve ? "three distinct VertexIndex positions were not preserved on both instance rows" : "legacy outlier did not collapse positions on both instance rows");
    }
}

int Run() {
    std::optional<vk::raii::Context> context;
    try { context.emplace(); } catch (const std::runtime_error&) { return Unavailable("no Vulkan loader"); }
    const vk::ApplicationInfo app("instance-only indexed positions", 1, nullptr, 0, VK_API_VERSION_1_1);
    vk::raii::Instance instance(nullptr);
    try { instance = vk::raii::Instance(*context, vk::InstanceCreateInfo({}, &app)); }
    catch (const vk::IncompatibleDriverError&) { return Unavailable("no Vulkan 1.1 driver"); }
    for (const auto& physical : vk::raii::PhysicalDevices(instance)) {
        const auto props = physical.getProperties();
        if (props.deviceType != vk::PhysicalDeviceType::eCpu || props.apiVersion < VK_API_VERSION_1_1 || !physical.getFeatures().vertexPipelineStoresAndAtomics) continue;
        const auto families = physical.getQueueFamilyProperties();
        for (std::uint32_t i = 0; i < families.size(); ++i) {
            if (!families[i].queueCount || !(families[i].queueFlags & vk::QueueFlagBits::eGraphics)) continue;
            std::printf("CPU Vulkan: %s\n", props.deviceName.data());
            Draw(physical, i);
            return 0;
        }
    }
    return Unavailable("no CPU Vulkan graphics device with vertex stores");
}

}

int main() {
    try { return Run(); }
    catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
