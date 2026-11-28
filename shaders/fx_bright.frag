#version 450
// Bloom, after ISX's (three.js's UnrealBloomPass): the parts brighter than the threshold, at half size.
// p0: size of this image, texel of the picture; p1: threshold
#include "fx.glsl"
void main() {
    const vec2 uv = gl_FragCoord.xy / fx.p[0].xy, texel = fx.p[0].zw;
    vec3 c = vec3(0.0);
    for (int i = 0; i < 4; ++i) {
        const vec4 s = textureLod(inputs[0], uv + texel * (vec2(i & 1, i >> 1) * 2.0 - 1.0), 0.0);
        c += min(s.rgb, vec3(64.0)) * (s.a > 1.5 ? s.a - 2.0 : s.a);
    }
    c *= 0.25;
    const float l = max(c.r, max(c.g, c.b));
    oColor = vec4(c * max(l - fx.p[1].x, 0.0) / max(l, 1e-4), 1.0);
}
