#version 450
// One pass of an FX Tree neighbourhood operator (blurs, sharpen; src/fx_graph.cpp GpuFilter): a line of taps along a direction.
// p[0] = (width, height, direction in pixels x, y); p[1] = (kind, radius in pixels, sigma, stride between taps); p[2].x = sharpen
// amount (not 0; p[2].y set: a high pass, original * p[2].z + (original - blurred) * amount; the result is original + (original - blurred) * amount, the original being inputs[1]). Kinds: 0 gaussian, 1 box,
// 2 quartic. The alpha is the centre's (it is the picture's coverage, see fx_half.frag).
#include "fx.glsl"
void main() {
    const vec2 size = fx.p[0].xy;
    const vec2 uv = gl_FragCoord.xy / size;
    const vec2 step = fx.p[0].zw / size;
    const int kind = int(fx.p[1].x + 0.5);
    const float radius = fx.p[1].y, sigma = max(fx.p[1].z, 1e-3), stride = max(fx.p[1].w, 1.0);
    const vec4 centre = textureLod(inputs[0], uv, 0.0);
    const int n = min(int(ceil(radius / stride)), 32);
    vec3 sum = vec3(0.0);
    float total = 0.0;
    for (int i = -n; i <= n; ++i) {
        const float d = float(i) * stride;
        float w = 1.0;
        if (kind == 0) w = exp(-0.5 * d * d / (sigma * sigma));
        else if (kind == 2) { const float x = d / (radius + 1.0); w = (1.0 - x * x) * (1.0 - x * x); }
        sum += w * textureLod(inputs[0], uv + step * d, 0.0).rgb;
        total += w;
    }
    vec3 blurred = sum / total;
    if (fx.p[2].x != 0.0) { const vec3 o = textureLod(inputs[1], uv, 0.0).rgb; blurred = fx.p[2].y > 0.5 ? o * fx.p[2].z + (o - blurred) * fx.p[2].x : o + (o - blurred) * fx.p[2].x; }
    oColor = vec4(blurred, centre.a);
}
