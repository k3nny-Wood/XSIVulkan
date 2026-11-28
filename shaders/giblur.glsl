// Smooths the traced bounce light without crossing depth edges (the same filter of two passes, STEP pixels apart).
#include "scene.glsl"
layout(set = 0, binding = 0) uniform sampler2D depthMap;
layout(set = 0, binding = 1) uniform sampler2D noisy;
layout(location = 0) out vec4 oColor;
void main() {
    const vec2 half_ = floor(vec2(textureSize(depthMap, 0)) * 0.5), uv = gl_FragCoord.xy / half_, texel = 1.0 / half_;
    const float here = viewAt(uv, textureLod(depthMap, uv, 0.0).r).z;
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x) {
            const vec2 there = uv + vec2(x, y) * float(STEP) * texel;
            const float z = viewAt(there, textureLod(depthMap, there, 0.0).r).z;
            const float w = exp(-float(x * x + y * y) * 0.18) * max(0.0, 1.0 - abs(z - here) / max(scene.sizes.x * 0.05, 1e-5)) + 1e-5;
            sum += textureLod(noisy, there, 0.0).rgb * w;
            weights += w;
        }
    oColor = vec4(sum / weights, 1.0);
}
