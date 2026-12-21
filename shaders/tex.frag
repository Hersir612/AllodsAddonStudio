#version 440

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) flat in float vGray;
layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D tex;

// A Grayed layer ("обесцвечивание"): the colour drained to its luminance.
vec3 tone(vec3 rgb) {
    return mix(rgb, vec3(dot(rgb, vec3(0.299, 0.587, 0.114))), vGray);
}

void main() {
    vec4 t = texture(tex, vUv) * vColor;
    fragColor = vec4(tone(t.rgb) * t.a, t.a); // premultiplied alpha
}
