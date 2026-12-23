#version 450

layout(location = 0) in float instanceY;
layout(set = 0, binding = 0, std430) buffer Observed { uint words[]; };

void main() {
    uint slot = gl_VertexIndex == 2 ? 0u : gl_VertexIndex == 5 ? 1u : gl_VertexIndex == 65536 ? 2u : 3u;
    gl_Position = vec4(-0.75 + 0.5 * float(slot), instanceY, 0.0, 1.0);
    uint base = 4u * ((instanceY == 0.5 ? 4u : 0u) + slot);
    atomicOr(words[base], 1u);
    atomicOr(words[base + 1u], floatBitsToUint(gl_Position.x));
    atomicOr(words[base + 2u], floatBitsToUint(gl_Position.y));
    atomicOr(words[base + 3u], uint(gl_VertexIndex));
}
