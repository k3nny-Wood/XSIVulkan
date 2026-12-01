// Smooths the traced reflections of rough surfaces (the same filter in three passes, STEP pixels apart): neighbours
// count when they lie on the same surface, face the same way and are about as rough. Mirrors stay as traced, and the
// rougher a surface, the wider the filter. a: the roughness (0: no PBR surface).
#include "scene.glsl"
layout(set = 0, binding = 0) uniform sampler2D depthMap;
layout(set = 0, binding = 1) uniform sampler2D noisy;
layout(set = 0, binding = 4) uniform sampler2D normalsMap;
layout(location = 0) out vec4 oColor;

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy), size = textureSize(noisy, 0);
    const vec4 own = texelFetch(noisy, pixel, 0);
    // fades out while a still view is refined: the average of many frames needs no blur, which would soften it
    const float amount = smoothstep(0.08, 0.2, own.a) * clamp(1.0 - scene.skyInfo.w / 8.0, 0.0, 1.0);
    if (amount <= 0.0) { oColor = own; return; }
    const vec2 uv = gl_FragCoord.xy / vec2(size);
    const float depth = texelFetch(depthMap, pixel, 0).r;
    const vec3 p = viewAt(uv, depth), n = normalize(texelFetch(normalsMap, pixel, 0).xyz);
    const float wide = length(viewAt(uv + vec2(1.0 / float(size.x), 0.0), depth) - p);   // a pixel's size here
    const int stride = int(max(1.0, round(float(STEP) * mix(0.4, 1.0, smoothstep(0.12, 0.45, own.a)))));
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x) {
            const ivec2 q = pixel + ivec2(x, y) * stride;
            if (q.x < 0 || q.y < 0 || q.x >= size.x || q.y >= size.y) continue;
            const vec4 value = texelFetch(noisy, q, 0);
            if (value.a <= 0.0) continue;
            const vec3 there = viewAt((vec2(q) + 0.5) / vec2(size), texelFetch(depthMap, q, 0).r);
            const float off = abs(dot(there - p, n)) / max(wide * float(stride), 1e-9);   // out of the surface's plane
            const float facing = max(dot(n, normalize(texelFetch(normalsMap, q, 0).xyz)), 0.0);
            // a single very bright sample would show as a blotch: it counts for less
            const float calm = 1.0 / (1.0 + 0.25 * dot(value.rgb, vec3(0.2126, 0.7152, 0.0722)));
            const float w = exp(-float(x * x + y * y) * 0.18 - off - abs(value.a - own.a) * 12.0) * pow(facing, 24.0) * calm + 1e-6;
            sum += value.rgb * w;
            weights += w;
        }
    oColor = vec4(mix(own.rgb, sum / weights, amount), own.a);
}
