#include "prx/libSceAgcDriver/Graphics/include/VertexOobTrace.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const bool enabled = std::string_view(argv[1]) == "on";
    const auto first = std::make_shared<int>(1);
    const auto second = std::make_shared<int>(2);
    std::array<ShaderRecompiler::VertexAttribute, 1> attributes{};
    auto& attribute = attributes.front();
    attribute.location = 2;
    attribute.components = 4;
    attribute.resource.fields = {0x1000u, 24u << 16u, 4u, (1u << 28u) | (77u << 12u)};
    int inspected = 0;
    std::string lines;
    const auto draw = [&](const auto& pipeline, std::uint32_t maximum, bool resolved = true, std::uint32_t firstInstance = 0u, std::uint32_t instances = 1u) {
        AgcDriver::Graphics::VertexOobTrace::Draw(pipeline, resolved, maximum, firstInstance, instances,
            [&]() -> const auto& { ++inspected; return attributes; }, [&](const char* line) { lines += line; });
    };
    draw(first, 3);
    if (!lines.empty()) return 3;
    attribute.resource.fields[2] = 3;
    draw(first, 3, false);
    if (!lines.empty()) return 4;
    draw(first, 3);
    const std::string hit = "[vertex-oob] draw=3 pipeline=1 location=2 rate=vertex stride=24 records=3 max_index=3 format=77\n";
    if (!enabled) {
        if (inspected != 0 || !lines.empty()) return 5;
        std::puts("disabled: no descriptor inspection or output");
        return 0;
    }
    if (lines != hit) { std::fprintf(stderr, "boundary: expected %sactual: %s\n", hit.c_str(), lines.c_str()); return 6; }
    draw(first, 8);
    if (lines != hit) return 7;
    draw(second, 3);
    const std::string two = hit + "[vertex-oob] draw=5 pipeline=2 location=2 rate=vertex stride=24 records=3 max_index=3 format=77\n";
    if (lines != two) return 8;
    attribute.resource.fields[0] = 0x2000u;
    attribute.fetchIndex = 1;
    draw(first, 8, true, 1, 2);
    if (lines != two) return 9;
    draw(first, 0, true, 2, 2);
    const std::string full = two + "[vertex-oob] draw=7 pipeline=1 location=2 rate=instance stride=24 records=3 max_index=3 format=77\n";
    if (lines != full) return 10;
    attribute.fetchIndex = 0;
    attribute.resource.fields[3] = 77u << 12u;
    draw(first, 3);
    attribute.resource.fields[3] |= 1u << 28u;
    attribute.resource.fields[1] = 0;
    draw(first, 3);
    attribute.resource.fields[0] = 0x3000u;
    attribute.resource.fields[1] = 24u << 16u;
    draw(first, 3, true, 0, 0);
    if (lines != full || inspected != 8) return 11;
    std::fputs(lines.c_str(), stdout);
    return 0;
}
