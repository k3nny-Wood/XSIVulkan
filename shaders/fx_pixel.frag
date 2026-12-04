#version 450
// One run of fused per-pixel FX Tree nodes (src/fx_graph.cpp): up to five steps read from the values, p[1..5] = (kind, a, b, c);
// kind 0 ends. 1 exposure (a: stops), 2 gamma (a), 3 invert (a: 1 the colour), 4 grayscale (a, b, c: the weights). p[0].xy: the
// size. The alpha is left alone (the picture's alpha carries the glass flag, see fx_half.frag).
#include "fx.glsl"
void main() {
    const vec2 uv = gl_FragCoord.xy / fx.p[0].xy;
    vec4 c = textureLod(inputs[0], uv, 0.0);
    for (int i = 1; i < 6; ++i) {
        const int kind = int(fx.p[i].x + 0.5);
        if (kind == 0) break;
        if (kind == 1) c.rgb *= exp2(fx.p[i].y);
        else if (kind == 2) c.rgb = pow(max(c.rgb, vec3(0.0)), vec3(1.0 / max(fx.p[i].y, 1e-4)));
        else if (kind == 3) { if (fx.p[i].y != 0.0) c.rgb = vec3(1.0) - c.rgb; }
        else if (kind == 4) c.rgb = vec3(dot(c.rgb, fx.p[i].yzw));
    }
    oColor = c;
}
