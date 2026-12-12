#version 450
// The last step: anti-aliasing (FXAA), chromatic aberration and the vignette (after ISX's).
// p0: size, anti-aliasing on, chromatic aberration; p1: vignette strength, size. Dithered by the shared image's step (dither.glsl).
#include "fx.glsl"
#include "dither.glsl"
float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
vec3 tap(vec2 uv) {
    const float apart = fx.p[0].w;
    if (apart <= 0.0) return textureLod(inputs[0], uv, 0.0).rgb;
    const vec2 d = (uv - 0.5) * apart;
    return vec3(textureLod(inputs[0], uv + d, 0.0).r, textureLod(inputs[0], uv, 0.0).g, textureLod(inputs[0], uv - d, 0.0).b);
}
void main() {
    const vec2 uv = gl_FragCoord.xy / fx.p[0].xy, texel = 1.0 / fx.p[0].xy;
    const float cover = textureLod(inputs[0], uv, 0.0).a;
    vec3 colour = tap(uv);
    if (fx.p[0].z > 0.5) {
        const float m = luma(colour), nw = luma(tap(uv + texel * vec2(-1.0, -1.0))), ne = luma(tap(uv + texel * vec2(1.0, -1.0)));
        const float sw = luma(tap(uv + texel * vec2(-1.0, 1.0))), se = luma(tap(uv + texel * vec2(1.0, 1.0)));
        const float low = min(m, min(min(nw, ne), min(sw, se))), high = max(m, max(max(nw, ne), max(sw, se)));
        vec2 along = vec2(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
        const float reduce = max((nw + ne + sw + se) * 0.03125, 1.0 / 128.0);
        along = clamp(along / (min(abs(along.x), abs(along.y)) + reduce), vec2(-8.0), vec2(8.0)) * texel;
        const vec3 a = 0.5 * (tap(uv - along / 6.0) + tap(uv + along / 6.0));
        const vec3 b = a * 0.5 + 0.25 * (tap(uv - along * 0.5) + tap(uv + along * 0.5));
        colour = luma(b) < low || luma(b) > high ? a : b;
    }
    float alpha = cover;
    if (fx.p[1].x > 0.0) {   // darker toward the corners, over the host's own background too
        const float r = length((uv - 0.5) * 2.0) / 1.41421356, k = smoothstep(fx.p[1].y, 1.0, r);
        const float keep = 1.0 - fx.p[1].x * k * k * (3.0 - 2.0 * k) * 0.5 - fx.p[1].x * k * 0.5;
        alpha = 1.0 - (1.0 - cover) * keep;
        colour = colour * keep * cover / max(alpha, 1e-4);
    }
    oColor = dithered(vec4(colour, alpha));   // (into the shared image: dithered when that is 8 or 10 bits)
}
