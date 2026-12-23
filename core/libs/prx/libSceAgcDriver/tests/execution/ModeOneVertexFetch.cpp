#include "prx/libSceAgcDriver/Graphics/include/VertexInput.hpp"
#include "prx/libSceAgcDriver/Graphics/include/VertexFetchBounds.hpp"
#include "ModeOneVertexFetch_spv.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

namespace {

using namespace AgcDriver::Graphics;

constexpr std::uint32_t Stride = 24;
constexpr std::array<std::uint32_t, 3> Indices{2, 3, 0};
using Components = std::array<std::uint32_t, 4>;
using Records = std::array<std::array<std::uint32_t, Stride / sizeof(std::uint32_t)>, 4>;

struct Data {
    std::array<Components, 4> observed;
    std::array<std::uint32_t, 3> indices;
    Records records;
};

constexpr auto Guest = [] {
    Records data{};
    std::uint32_t word = 0;
    for (auto& row : data) for (auto& component : row) component = ++word;
    return data;
}();

std::size_t Prepare(const ShaderRecompiler::VertexAttribute& attribute, bool enabled, Records& staged) {
    const auto range = DrawIndexRange(std::as_bytes(std::span(Indices)), sizeof(Indices[0]), false);
    Require(range && range->lowest == 0 && range->highest == 3, "unexpected index range");
    const auto element = DecodeVertexFormat(attribute);
    const auto bytes = VertexBufferReadSize(attribute, range->highest, 1);
    const auto stride = (attribute.resource.fields[1] >> 16u) & 0x3fffu;
    const auto select = VertexBufferOutOfBoundsSelect(attribute);
    Require(stride == Stride && select == 1u && bytes == 3 * Stride + sizeof(Components), "not a four-component mode 1 fetch");
    const auto valid = VertexFetchValidBytes(select, attribute.resource.fields[2], stride, bytes, element.bytes, enabled);
    const auto begin = reinterpret_cast<std::uintptr_t>(Guest.data());
    const auto solo = SoloZeroPaddedFetchIndices({{begin, begin + bytes, stride, attribute.fetchIndex, element.alignment}}, {valid}, {begin + sizeof(staged)});
    const auto copied = solo.empty() ? bytes : valid;
    Require(copied <= sizeof(staged), "guest range exceeds backing");
    staged = {};
    std::memcpy(staged.data(), Guest.data(), copied);
    return copied;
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
    attribute.components = 4u;
    const auto address = reinterpret_cast<std::uintptr_t>(Guest.data());
    attribute.resource.fields = {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (Stride << 16u), 3u, (1u << 28u) | (75u << 12u) | 0xfacu};
    const std::array attributes{attribute};
    const auto inputs = BuildVertexInputLayout(graphics, attributes);
    Require(inputs.bindings.size() == 1u && inputs.bindings.front().inputRate == VK_VERTEX_INPUT_RATE_VERTEX && inputs.bindings.front().stride == Stride, "not a strided per-vertex binding");
    Require(inputs.attributes.size() == 1u && inputs.attributes.front().format == VK_FORMAT_R32G32B32A32_UINT, "not a four-word vertex attribute");
    const vk::VertexInputBindingDescription binding(inputs.bindings.front());
    const vk::VertexInputAttributeDescription element(inputs.attributes.front());
    const vk::PipelineVertexInputStateCreateInfo input({}, binding, element);

    const vk::DescriptorSetLayoutBinding observed(0, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eVertex);
    const vk::raii::DescriptorSetLayout setLayout(device, vk::DescriptorSetLayoutCreateInfo({}, observed));
    const vk::raii::PipelineLayout layout(device, vk::PipelineLayoutCreateInfo({}, *setLayout));
    const vk::DescriptorPoolSize poolSize(vk::DescriptorType::eStorageBuffer, 1);
    const vk::raii::DescriptorPool pool(device, vk::DescriptorPoolCreateInfo(vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 1, poolSize));
    const vk::raii::DescriptorSets sets(device, vk::DescriptorSetAllocateInfo(*pool, *setLayout));
    const vk::DescriptorBufferInfo output(*buffer, 0, sizeof(Data::observed));
    const vk::WriteDescriptorSet write(*sets.front(), 0, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &output);
    device.updateDescriptorSets(write, {});

    const vk::SubpassDescription subpass({}, vk::PipelineBindPoint::eGraphics);
    const vk::raii::RenderPass pass(device, vk::RenderPassCreateInfo({}, {}, subpass));
    const vk::raii::Framebuffer framebuffer(device, vk::FramebufferCreateInfo({}, *pass, {}, 1, 1, 1));
    const vk::raii::ShaderModule shader(device, vk::ShaderModuleCreateInfo({}, sizeof(MODE_ONE_VERTEX_FETCH_SPV), MODE_ONE_VERTEX_FETCH_SPV));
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
    cmd.bindVertexBuffers(0, *buffer, static_cast<vk::DeviceSize>(offsetof(Data, records)));
    cmd.bindIndexBuffer(*buffer, offsetof(Data, indices), vk::IndexType::eUint32);
    cmd.drawIndexed(Indices.size(), 1, 0, 0, 0);
    cmd.endRenderPass();
    const vk::MemoryBarrier readback(vk::AccessFlagBits::eShaderWrite, vk::AccessFlagBits::eHostRead);
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eVertexShader, vk::PipelineStageFlagBits::eHost, {}, readback, {}, {});
    cmd.end();

    for (const auto [records, enabled] : {std::pair{4u, true}, std::pair{3u, false}, std::pair{3u, true}}) {
        Data data{};
        data.indices = Indices;
        for (auto& row : data.observed) row.fill(0xdeadbeefu);
        attribute.resource.fields[2] = records;
        const auto copied = Prepare(attribute, enabled, data.records);
        auto* mapped = memory.mapMemory(0, sizeof(Data));
        std::memcpy(mapped, &data, sizeof(data));
        memory.unmapMemory();
        queue.submit(vk::SubmitInfo({}, {}, *cmd), nullptr);
        queue.waitIdle();
        mapped = memory.mapMemory(0, sizeof(Data));
        std::memcpy(&data, mapped, sizeof(data));
        memory.unmapMemory();
        std::printf("records=%u policy=%u copied=%zu firstOut=(%u,%u,%u,%u)\n", records, enabled, copied,
            data.observed[3][0], data.observed[3][1], data.observed[3][2], data.observed[3][3]);
        for (std::size_t row = 0; row < data.observed.size(); ++row) {
            for (std::size_t component = 0; component < data.observed[row].size(); ++component) {
                const auto expected = row == 1 ? 0xdeadbeefu : enabled && row >= records ? 0u : Guest[row][component];
                Require(data.observed[row][component] == expected, "indexed vertex fetch did not write the expected word");
            }
        }
    }
}

int Run() {
    std::optional<vk::raii::Context> context;
    try { context.emplace(); } catch (const std::runtime_error&) { return Unavailable("no Vulkan loader"); }
    const vk::ApplicationInfo app("mode one vertex fetch", 1, nullptr, 0, VK_API_VERSION_1_1);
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
