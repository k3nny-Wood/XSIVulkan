#version 450
// One direction of a Gaussian blur. p0: size of this image, direction; p1: kernel radius
#include "fx.glsl"
float gauss(float i, float sigma) { return 0.39894 * exp(-0.5 * i * i / (sigma * sigma)) / sigma; }
void main() {
    const vec2 uv = gl_FragCoord.xy / fx.p[0].xy, step_ = fx.p[0].zw / fx.p[0].xy;
    const float kernel = fx.p[1].x, sigma = kernel / 3.0;
    vec3 sum = textureLod(inputs[0], uv, 0.0).rgb * gauss(0.0, sigma);
    for (int i = 1; i < 24; i += 2) {
        const float f = float(i);
        if (f >= kernel) break;
        const float a = gauss(f, sigma), b = f + 1.0 < kernel ? gauss(f + 1.0, sigma) : 0.0, w = a + b;
        const vec2 o = step_ * ((f * a + (f + 1.0) * b) / w);
        sum += (textureLod(inputs[0], uv + o, 0.0).rgb + textureLod(inputs[0], uv - o, 0.0).rgb) * w;
    }
    oColor = vec4(sum, 1.0);
}
