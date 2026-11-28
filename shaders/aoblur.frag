#version 450
// 4x4 blur of the occlusion that does not cross depth edges
#include "scene.glsl"
layout(set = 0, binding = 0) uniform sampler2D depthMap;
layout(set = 0, binding = 1) uniform sampler2D occlusion;
layout(location = 0) out vec4 oColor;
void main() {
    const vec2 uv = gl_FragCoord.xy / scene.info.xy, texel = 1.0 / scene.info.xy;
    const float here = viewAt(uv, textureLod(depthMap, uv, 0.0).r).z;
    float sum = 0.0, weights = 0.0;
    for (int y = -2; y < 2; ++y)
        for (int x = -2; x < 2; ++x) {
            const vec2 there = uv + vec2(x, y) * texel;
            const float z = viewAt(there, textureLod(depthMap, there, 0.0).r).z;
            const float w = max(0.0, 1.0 - abs(z - here) / max(scene.sizes.y * 0.5, 1e-5)) + 1e-4;
            sum += textureLod(occlusion, there, 0.0).r * w;
            weights += w;
        }
    oColor = vec4(sum / weights);
}
