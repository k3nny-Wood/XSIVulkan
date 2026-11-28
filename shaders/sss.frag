#version 450
// Subsurface scattering (after ISX's): the diffuse light on scattering surfaces is spread across the screen with
// Burley's diffusion profile, each colour its own distance, and then takes the surface colour where it comes out.
#include "scene.glsl"
layout(set = 0, binding = 0) uniform sampler2D depthMap;
layout(set = 0, binding = 1) uniform sampler2D lightMap;    // diffuse light; a: 1 on scattering surfaces
layout(set = 0, binding = 2) uniform sampler2D litMap;      // everything else
layout(set = 0, binding = 3) uniform sampler2D radiusMap;
layout(set = 0, binding = 4) uniform sampler2D colourMap;
layout(location = 0) out vec4 oColor;

float profile(float r, float d) { return 0.25 / d * (exp(-r / d) + exp(-r / (3.0 * d))); }   // the radial density of one channel

void main() {
    const vec2 size = scene.info.xy, uv = gl_FragCoord.xy / size;
    const vec4 base = textureLod(litMap, uv, 0.0), own = textureLod(lightMap, uv, 0.0);
    if (own.a < 0.5) { oColor = base; return; }
    const vec3 colour = textureLod(colourMap, uv, 0.0).rgb;
    const vec3 p = viewAt(uv, textureLod(depthMap, uv, 0.0).r);
    const bool ortho = scene.info.w > 0.5;
    const float z = ortho ? 1.0 : max(-p.z, 1e-3);
    const float perUnit = 0.5 * size.y * abs(scene.projection[1][1]) / z;   // pixels per world unit here
    const vec3 a = clamp(colour, 0.0, 0.99), shape = 1.9 - a + 3.5 * (a - 0.8) * (a - 0.8);   // Burley's shape factor
    const vec3 d = max(textureLod(radiusMap, uv, 0.0).rgb, vec3(1e-6)) / shape;
    const float widest = max(d.r, max(d.g, d.b));
    if (widest * perUnit < 0.3) { oColor = vec4(base.rgb + colour * own.rgb, base.a); return; }   // less than a pixel: nothing to spread
    const int taps = 48;
    const float turn = noise(gl_FragCoord.xy);
    vec3 sum = vec3(0.0), weights = vec3(0.0);
    for (int i = 0; i < taps; ++i) {
        const float u = (float(i) + 0.5) / float(taps);
        const float part = fract(float(i) * 0.61803398 + turn) < 0.25 ? 1.0 : 3.0;   // a quarter of one exponential, three quarters of one three times as wide
        const float r = -part * widest * log(1.0 - u * 0.995), pixels = min(r * perUnit, 96.0), angle = float(i) * 2.399963 + turn;
        const vec2 there = uv + vec2(cos(angle), sin(angle)) * pixels / size;
        if (there.x < 0.0 || there.x > 1.0 || there.y < 0.0 || there.y > 1.0) continue;
        const vec4 light = textureLod(lightMap, there, 0.0);
        if (light.a < 0.5) continue;
        const float zThere = ortho ? 1.0 : max(-viewAt(there, textureLod(depthMap, there, 0.0).r).z, 1e-3);
        if (!ortho && abs(zThere - z) > 3.0 * pixels / perUnit + 0.02 * z) continue;   // another surface
        const float widestShare = max(profile(r, widest), 1e-8);
        const vec3 w = vec3(profile(r, d.r), profile(r, d.g), profile(r, d.b)) / widestShare;
        sum += w * light.rgb;
        weights += w;
    }
    // a channel that hardly spreads finds few samples that count for it: it keeps this pixel's own light
    const vec3 spread = mix(own.rgb, sum / max(weights, vec3(1e-6)), smoothstep(vec3(0.05), vec3(0.6), weights));
    oColor = vec4(base.rgb + colour * spread, base.a);
}
