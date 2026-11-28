#version 450
// Screen space ambient occlusion (after ISX's): how much of the hemisphere above each point is covered by what is on screen.
#include "scene.glsl"
layout(set = 0, binding = 0) uniform sampler2D depthMap;
layout(location = 0) out vec4 oColor;

vec3 at(vec2 uv) { return viewAt(uv, textureLod(depthMap, uv, 0.0).r); }

void main() {
    const vec2 uv = gl_FragCoord.xy / scene.info.xy, texel = 1.0 / scene.info.xy;
    const float depth = textureLod(depthMap, uv, 0.0).r;
    if (depth >= 0.999999) { oColor = vec4(1.0); return; }
    const vec3 p = viewAt(uv, depth);
    // the surface's normal from the neighbouring pixels, on the side where the depth does not jump
    const vec3 right = at(uv + vec2(texel.x, 0.0)) - p, left = p - at(uv - vec2(texel.x, 0.0));
    const vec3 up = at(uv + vec2(0.0, texel.y)) - p, down = p - at(uv - vec2(0.0, texel.y));
    vec3 n = normalize(cross(abs(right.z) < abs(left.z) ? right : left, abs(up.z) < abs(down.z) ? up : down));
    const vec3 toEye = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
    if (dot(n, toEye) < 0.0) n = -n;
    // a 4x4 tile of rotations: the 4x4 blur that follows removes the pattern
    const vec2 cell = mod(floor(gl_FragCoord.xy), 4.0);
    const float angle = 6.2831853 * noise(cell);
    const vec3 seed = vec3(cos(angle), sin(angle), 0.0);
    vec3 t = seed - n * dot(seed, n);
    t = length(t) < 1e-4 ? normalize(cross(n, vec3(0.0, 1.0, 0.0)) + vec3(1e-3)) : normalize(t);
    const vec3 b = cross(n, t);
    const float radius = scene.sizes.y;
    float covered = 0.0;
    const int samples = 24;
    for (int i = 0; i < samples; ++i) {
        const float f = float(i) + 0.5, a = f * 2.399963 + angle, r = sqrt(f / float(samples)), z = sqrt(max(0.0, 1.0 - r * r));
        const vec3 s = p + (t * (cos(a) * r) + b * (sin(a) * r) + n * z) * (radius * mix(0.15, 1.0, f / float(samples)));   // more samples close to the point
        const vec2 there = screenOf(s);
        if (there.x < 0.0 || there.x > 1.0 || there.y < 0.0 || there.y > 1.0) continue;
        const float surface = at(there).z;
        if (surface >= s.z + radius * 0.03) covered += smoothstep(0.0, 1.0, radius / max(1e-5, abs(p.z - surface)));
    }
    oColor = vec4(clamp(1.0 - covered / float(samples) * scene.sizes.z, 0.0, 1.0));
}
