#version 450
// Motion blur on the viewport's picture along each pixel's movement during the shutter (velocity pass), after McGuire's reconstruction filter:
// a pixel is blurred by what moves over it, and sharp surfaces in front do not smear over those behind.
// inputs: 0 the picture (alpha as in fx_dof.frag), 2 the depth, 4 the velocity, 5 the widest one nearby (half the shutter's movement, in picture units).
// p0: size, mode (0: copy the picture, 1: blur, 2 and 3: widest velocity nearby, sideways and up-down); p1: how many times the velocity makes the shutter (2: it holds half), longest streak in pixels, samples.
#include "fx.glsl"
float distanceAt(vec2 uv) {
    const float d = textureLod(inputs[2], uv, 0.0).r;
    return d >= 0.999999 ? scene.sizes.x * 1000.0 : max(-viewAt(uv, d).z, 1e-4);
}
vec2 velocityOf(vec2 raw, vec2 size) {
    vec2 v = raw * size * fx.p[1].x;   // pixels
    const float len = length(v), most = fx.p[1].y;
    return len > most ? v * (most / len) : v;
}
// the widest velocity near a pixel, by length, of those whose streak covers it (mode 2 looks sideways, 3 up and down; input 4). A surface at q
// covers p = q + w*V for w from k to k+1 over the shutter (V: its movement over the whole shutter, k = p1.w: -1 a trail behind, 0 ahead).
vec4 widest(vec2 uv, vec2 size, vec2 axis) {
    const float k = fx.p[1].w;
    const float reach = fx.p[1].y * max(abs(k), abs(k + 1.0));
    vec2 best = vec2(0.0);
    float bestLen = 0.0;
    for (int i = -24; i <= 24; ++i) {
        const float d = float(i) * reach / 24.0;
        const vec2 raw = textureLod(inputs[4], uv + axis * d / size, 0.0).xy;
        const vec2 v = raw * size * fx.p[1].x;
        const float along = dot(v, axis), len = length(v);
        if (len <= bestLen) continue;
        if (i == 0) { bestLen = len; best = raw; continue; }   // its own
        if (abs(along) > 0.5) {
            const float w = -d / along;   // where on its path the pixel lies
            if (w >= k - 0.05 && w <= k + 1.05) { bestLen = len; best = raw; }
        }
    }
    return vec4(best, 0.0, 1.0);
}
float cone(float d, float len) { return clamp(1.0 - d / max(len, 1e-3), 0.0, 1.0); }
void main() {
    const vec2 size = fx.p[0].xy, uv = gl_FragCoord.xy / size;
    const vec4 own = textureLod(inputs[0], uv, 0.0);
    if (fx.p[0].z < 0.5) { oColor = own; return; }
    if (fx.p[0].z > 1.5 && fx.p[0].z < 2.5) { oColor = widest(uv, size, vec2(1.0, 0.0)); return; }
    if (fx.p[0].z > 2.5) { oColor = widest(uv, size, vec2(0.0, 1.0)); return; }
    const bool plain = own.a > 1.5;
    const float ownCover = plain ? own.a - 2.0 : own.a;
    const vec2 vc = velocityOf(textureLod(inputs[5], uv, 0.0).xy, size);
    const float lc = length(vc);
    if (lc < 0.75) { oColor = own; return; }
    const float zc = distanceAt(uv);
    const int taps = int(fx.p[1].z);
    const float jitter = stillNoise(gl_FragCoord.xy) - 0.5;
    vec4 sum = vec4(own.rgb * ownCover, ownCover) * (1.0 / max(lc, 1.0));
    float weights = 1.0 / max(lc, 1.0);
    for (int i = 0; i < taps; ++i) {
        const float t = fx.p[1].w + (float(i) + 0.5 + jitter) / float(taps);   // k .. k+1: when in the shutter
        const vec2 offset = -vc * t;   // the surface that covers this pixel then was there
        const vec2 there = uv + offset / size;
        const float d = length(offset);
        const vec4 c = textureLod(inputs[0], there, 0.0);
        const float k = c.a > 1.5 ? c.a - 2.0 : c.a;
        const vec2 vs = velocityOf(textureLod(inputs[4], there, 0.0).xy, size);
        const float zs = distanceAt(there);
        const float front = clamp(0.5 + (zc - zs) / (0.1 * zc + 1e-3), 0.0, 1.0);   // 1: the sample is in front of this pixel
        const float ls = length(vs);
        const float w = front * cone(d, ls) / max(ls, 1.0) + (1.0 - front) * cone(d, lc) / max(lc, 1.0);
        sum += vec4(c.rgb * k, k) * w;
        weights += w;
    }
    sum /= weights;
    oColor = vec4(sum.rgb / max(sum.a, 1e-5), plain ? sum.a + 2.0 : sum.a);
}
