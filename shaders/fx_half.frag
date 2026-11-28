#version 450
// Half size copy of the picture, premultiplied by the coverage: what far out of focus points are read from.
#include "fx.glsl"
void main() {
    const vec2 uv = gl_FragCoord.xy / fx.p[0].xy, texel = fx.p[0].zw;
    vec4 sum = vec4(0.0);
    for (int i = 0; i < 4; ++i) {
        const vec4 c = textureLod(inputs[0], uv + texel * (vec2(i & 1, i >> 1) - 0.5), 0.0);
        const float cover = c.a > 1.5 ? c.a - 2.0 : c.a;
        sum += vec4(c.rgb * cover, cover);
    }
    oColor = sum * 0.25;
}
