#version 460
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier : require
// Bounce light, at half resolution: the light arriving over the hemisphere above each point, traced.
#include "scene.glsl"
#include "rt.glsl"
layout(set = 0, binding = 0) uniform sampler2D depthMap;
layout(location = 0) out vec4 oColor;
vec3 at(vec2 uv) { return viewAt(uv, textureLod(depthMap, uv, 0.0).r); }
void main() {
    const vec2 size = vec2(textureSize(depthMap, 0)), uv = gl_FragCoord.xy / floor(size * 0.5), texel = 1.0 / size;
    const float depth = textureLod(depthMap, uv, 0.0).r;
    if (depth >= 0.999999) { oColor = vec4(skyAlong(vec3(0.0, 1.0, 0.0), 1.0), 1.0); return; }
    const vec3 p = viewAt(uv, depth);
    const vec3 right = at(uv + vec2(texel.x, 0.0)) - p, left = p - at(uv - vec2(texel.x, 0.0));
    const vec3 up = at(uv + vec2(0.0, texel.y)) - p, down = p - at(uv - vec2(0.0, texel.y));
    vec3 n = normalize(cross(abs(right.z) < abs(left.z) ? right : left, abs(up.z) < abs(down.z) ? up : down));
    const vec3 toEye = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
    if (dot(n, toEye) < 0.0) n = -n;
    const vec3 wn = toWorld(n), from = (scene.inverseView * vec4(p, 1.0)).xyz + wn * scene.sizes.x * 0.003;
    const int rays = max(int(scene.trace.z), 1);
    const float turn = noise(gl_FragCoord.xy);
    vec3 sum = vec3(0.0);
    for (int i = 0; i < rays; ++i) sum += min(radianceAlong(from, spread(wn, i, rays, turn), 0.75), vec3(8.0));   // clamped: one bright spot must not speckle
    oColor = vec4(sum / float(rays) * scene.trace2.x, 1.0);
}
