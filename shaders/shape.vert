#version 440

layout(location = 0) in vec2 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 color;
layout(location = 3) in float gray; // 1 = the layer is Grayed, 0 = as drawn

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) flat out float vGray;

layout(std140, binding = 0) uniform Ubuf {
    mat4 mvp;
};

void main() {
    vUv = uv;
    vColor = color;
    vGray = gray;
    gl_Position = mvp * vec4(position, 0.0, 1.0);
}
