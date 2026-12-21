#version 440

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) flat in vec2 vTexSize;
layout(location = 3) flat in vec2 vTgtSize;
layout(location = 4) flat in vec4 vPadding; // left, top, right, bottom (pixels)
layout(location = 5) flat in vec2 vMode;    // 0 = tiled, 1 = scaled (per axis)
layout(location = 6) flat in float vGray;   // 1 = the layer is Grayed

layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D tex;

// A Grayed layer ("обесцвечивание"): the colour drained to its luminance.
vec3 tone(vec3 rgb) {
    return mix(rgb, vec3(dot(rgb, vec3(0.299, 0.587, 0.114))), vGray);
}

// Nine-slice axis mapping: corners stay 1:1, the middle is tiled or scaled.
// `coord` is in target pixels; returns a texture coordinate in [0, 1].
float processAxis(float coord, float targetSize, float texSize, float lo, float hi, float m) {
    if (coord < lo)
        return coord / texSize;                              // low corner, 1:1
    if (coord > targetSize - hi)
        return (texSize - (targetSize - coord)) / texSize;   // high corner, 1:1
    float texMid = texSize - lo - hi;
    float winMid = targetSize - lo - hi;
    float t = coord - lo;
    float scaled = lo + t / winMid * texMid;
    float tiled = lo + mod(t, texMid);
    return (m * scaled + (1.0 - m) * tiled) / texSize;
}

void main() {
    vec2 coord = vec2(
        processAxis(vUv.x * vTgtSize.x, vTgtSize.x, vTexSize.x, vPadding.x, vPadding.z, vMode.x),
        processAxis(vUv.y * vTgtSize.y, vTgtSize.y, vTexSize.y, vPadding.y, vPadding.w, vMode.y));
    vec4 t = texture(tex, coord) * vColor;
    fragColor = vec4(tone(t.rgb) * t.a, t.a); // premultiplied alpha
}
