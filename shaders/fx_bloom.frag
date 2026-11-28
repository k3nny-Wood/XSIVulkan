#version 450
// The glow: the weighted sum of the five blurred levels, and the lens flare made from the same bright parts.
// p0: size of this image; p1: bloom strength, radius; p2: flare strength, streak, aspect
#include "fx.glsl"
float weighted(float f) { return mix(f, 1.2 - f, fx.p[1].y); }
float edge(vec2 p) {
    const float aspect = fx.p[2].z;
    const vec2 d = (p - 0.5) * vec2(aspect, 1.0);
    return pow(clamp(1.0 - length(d) / (0.5 * length(vec2(aspect, 1.0))), 0.0, 1.0), 2.0);
}
void main() {
    const vec2 uv = gl_FragCoord.xy / fx.p[0].xy;
    vec3 b = vec3(0.0);
    if (fx.p[1].x > 0.0)
        b = 3.0 * fx.p[1].x * (weighted(1.0) * textureLod(inputs[0], uv, 0.0).rgb + weighted(0.8) * textureLod(inputs[1], uv, 0.0).rgb + weighted(0.6) * textureLod(inputs[2], uv, 0.0).rgb
                             + weighted(0.4) * textureLod(inputs[3], uv, 0.0).rgb + weighted(0.2) * textureLod(inputs[4], uv, 0.0).rgb);
    if (fx.p[2].x > 0.0) {
        const vec2 inward = vec2(0.5) - uv;
        vec3 f = vec3(0.0);
        for (int i = 1; i <= 5; ++i) {   // ghosts: the bright parts seen through the centre
            const vec2 p = uv + inward * (float(i) * 0.55 - 0.1);
            const vec3 tint = mix(vec3(1.0, 0.55, 0.35), vec3(0.35, 0.6, 1.0), fract(float(i) * 0.37 + 0.1));
            f += textureLod(inputs[1], p, 0.0).rgb * tint * edge(p) * (1.2 / float(i + 1));
        }
        const vec2 ring = normalize(inward + 1e-5) * 0.42;   // halo, split into colours a little
        f += vec3(textureLod(inputs[2], uv + ring * 1.03, 0.0).r, textureLod(inputs[2], uv + ring, 0.0).g, textureLod(inputs[2], uv + ring * 0.97, 0.0).b) * edge(uv + ring) * 0.6;
        if (fx.p[2].y > 0.0) {   // anamorphic streak
            vec3 s = vec3(0.0);
            for (int i = -12; i <= 12; ++i) { const float t = float(i) / 12.0; s += textureLod(inputs[2], uv + vec2(t * 0.35, 0.0), 0.0).rgb * (1.0 - abs(t)) * (1.0 - abs(t)); }
            f += s * vec3(0.25, 0.45, 1.0) * fx.p[2].y * 0.25;
        }
        b += f * fx.p[2].x * 3.0;
    }
    oColor = vec4(b, 1.0);
}
