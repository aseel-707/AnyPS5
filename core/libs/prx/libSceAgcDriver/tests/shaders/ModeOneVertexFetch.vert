#version 450

layout(location = 0) in uvec4 fetched;
layout(set = 0, binding = 0, std430) buffer Output { uvec4 observed[]; };

void main() {
    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
    for (int component = 0; component < 4; ++component)
        atomicExchange(observed[gl_VertexIndex][component], fetched[component]);
}
