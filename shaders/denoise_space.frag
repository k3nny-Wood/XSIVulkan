#version 450
// The bounce light's denoiser, across the picture (half resolution): one pass of an a-trous wavelet filter, the 5 x 5
// B-spline with its taps a step apart, run with steps of 1, 2, 4 and 8 pixels. Neighbours count when they lie on the
// surface's plane and face the same way, and when their brightness differs from this pixel's by little compared with how
// grainy it still is (its variance, which every pass lowers): light averaged over many frames keeps its detail.
// inputs: 0 the light, 1 its variance (a), 2 the surfaces (world normal, depth; a normal of 0: none), 3 depth (full size),
// 4 the traced light. p[0]: x the step in pixels, y the share of the traced light mixed into the light (the first pass,
// while a still view's average takes over), z how much the filter does (0: the light goes through), w 1 when the share
// of the sky's bright parts in sight is smoothed too (the first pass only: wider passes would wash its shadows out).
#include "fx.glsl"
#include "denoise.glsl"
layout(location = 1) out vec4 oVariance;

vec4 lightAt(ivec2 q) {
    const vec4 light = texelFetch(inputs[0], q, 0);
    return fx.p[0].y > 0.0 ? mix(light, texelFetch(inputs[4], q, 0), fx.p[0].y) : light;
}

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy), size = textureSize(inputs[0], 0);
    const vec4 own = lightAt(pixel), surface = texelFetch(inputs[2], pixel, 0);
    const float ownVariance = texelFetch(inputs[1], pixel, 0).a, amount = fx.p[0].z;
    if (dot(surface.xyz, surface.xyz) < 0.5 || amount <= 0.0) { oColor = own; oVariance = vec4(0.0, 0.0, 0.0, ownVariance); return; }
    // the variance a little smoothed: one pixel's guess is too rough to judge the neighbours by
    float spread = 0.0, spreads = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            const ivec2 q = clamp(pixel + ivec2(x, y), ivec2(0), size - 1);
            const float w = (x == 0 ? 0.5 : 0.25) * (y == 0 ? 0.5 : 0.25);
            spread += texelFetch(inputs[1], q, 0).a * w;
            spreads += w;
        }
    const float sigma = 4.0 * sqrt(max(spread / spreads, 0.0)) + 1e-4;
    const vec2 full = vec2(textureSize(inputs[3], 0)), uv = tracedAt(gl_FragCoord.xy, full);
    const float depth = textureLod(inputs[3], uv, 0.0).r;
    const vec3 p = viewAt(uv, depth), world = (scene.inverseView * vec4(p, 1.0)).xyz, n = surface.xyz;
    const int stride = int(fx.p[0].x);
    const float wide = length(viewAt(uv + vec2(2.0 / full.x, 0.0), depth) - p) * float(stride);   // a step's width here
    const float bright = brightness(own.rgb);
    const float kernel[3] = float[3](0.375, 0.25, 0.0625);
    float weights = kernel[0] * kernel[0], variance = weights * weights * ownVariance, shares = weights;
    vec3 sum = own.rgb * weights;
    float share = own.a * weights;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x) {
            if (x == 0 && y == 0) continue;
            const ivec2 q = pixel + ivec2(x, y) * stride;
            if (q.x < 0 || q.y < 0 || q.x >= size.x || q.y >= size.y) continue;
            const vec4 there = texelFetch(inputs[2], q, 0);
            if (dot(there.xyz, there.xyz) < 0.5) continue;
            const vec2 qv = tracedAt(vec2(q) + 0.5, full);
            const vec3 qw = (scene.inverseView * vec4(viewAt(qv, textureLod(inputs[3], qv, 0.0).r), 1.0)).xyz;
            const float off = abs(dot(qw - world, n)) / max(wide, 1e-9);   // out of the surface's plane
            const float facing = pow(max(dot(n, there.xyz), 0.0), 32.0);
            const vec4 value = lightAt(q);
            const float h = kernel[abs(x)] * kernel[abs(y)], placed = h * exp(-off) * facing;
            const float w = placed * exp(-abs(brightness(value.rgb) - bright) / sigma);
            sum += value.rgb * w;
            weights += w;
            variance += w * w * texelFetch(inputs[1], q, 0).a;
            share += value.a * placed;
            shares += placed;
        }
    const vec3 light = sum / weights;
    oColor = vec4(mix(own.rgb, light, amount), fx.p[0].w > 0.5 ? mix(own.a, share / shares, amount) : own.a);
    oVariance = vec4(0.0, 0.0, 0.0, mix(ownVariance, variance / (weights * weights), amount));
}
