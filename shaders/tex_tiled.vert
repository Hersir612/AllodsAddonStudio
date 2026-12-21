#version 440

layout(location = 0) in vec2 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 texSize;
layout(location = 4) in vec2 tgtSize;
layout(location = 5) in vec4 padding;
layout(location = 6) in vec2 mode;
layout(location = 7) in float gray; // 1 = the layer is Grayed, 0 = as drawn

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) flat out vec2 vTexSize;
layout(location = 3) flat out vec2 vTgtSize;
layout(location = 4) flat out vec4 vPadding;
layout(location = 5) flat out vec2 vMode;
layout(location = 6) flat out float vGray;

layout(std140, binding = 0) uniform Ubuf {
    mat4 mvp;
};

// Nine-slice params travel as per-vertex attributes (constant across the quad)
// instead of a fragment-stage uniform buffer, which the QRhi GL backend does
// not deliver correctly.
void main() {
    vUv = uv;
    vColor = color;
    vTexSize = texSize;
    vTgtSize = tgtSize;
    vPadding = padding;
    vMode = mode;
    vGray = gray;
    gl_Position = mvp * vec4(position, 0.0, 1.0);
}
