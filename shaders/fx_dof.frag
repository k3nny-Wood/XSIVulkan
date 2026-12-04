#version 450
// The FX Tree's DepthOfField operator on the viewport's own depth (src/fx_graph.cpp GpuDepthOfField).
// inputs: 0 the picture, 2 the depth. p0: size; p1: near focus, far focus, blur radius in pixels at full strength, largest radius (0: no limit).
// The radius of a pixel grows from 0 at the edge of the focus range: (near - z) / near in front of it, (z - far) / z behind it.
#include "fx.glsl"
float distanceAt(vec2 uv) {
    const float d = textureLod(inputs[2], uv, 0.0).r;
    return d >= 0.999999 ? scene.sizes.x * 1000.0 : max(-viewAt(uv, d).z, 1e-4);
}
float radiusOf(float z) {
    const float nearFocus = fx.p[1].x, farFocus = fx.p[1].y;
    float r = 0.0;
    if (z < nearFocus) r = (nearFocus - z) / max(nearFocus, 1e-4);
    else if (z > farFocus) r = (z - farFocus) / max(z, 1e-4);
    r *= fx.p[1].z;
    if (fx.p[1].w > 0.0) r = min(r, fx.p[1].w);
    return min(r, 48.0);
}
void main() {
    const vec2 size = fx.p[0].xy, uv = gl_FragCoord.xy / size;
    const vec4 own = textureLod(inputs[0], uv, 0.0);
    const bool plain = own.a > 1.5;
    float cover = plain ? own.a - 2.0 : own.a;
    const float away = distanceAt(uv), radius = radiusOf(away);
    vec3 colour = own.rgb;
    if (radius > 0.6) {
        const int taps = 48;
        const float turn = 6.2831853 * stillNoise(gl_FragCoord.xy);
        vec4 sum = vec4(own.rgb * cover, cover);
        float weights = 1.0;
        for (int i = 0; i < taps; ++i) {
            const float r = sqrt((float(i) + 0.5) / float(taps)) * radius, a = float(i) * 2.399963 + turn;
            const vec2 there = uv + vec2(cos(a), sin(a)) * r / size;
            const vec4 c = textureLod(inputs[0], there, 0.0);
            const float k = c.a > 1.5 ? c.a - 2.0 : c.a;
            const float theirs = distanceAt(there), theirRadius = radiusOf(theirs);
            // a sharp surface in front does not smear over a blurred one behind
            const float w = theirs < away ? clamp(theirRadius / max(radius, 1e-3), 0.0, 1.0) : 1.0;
            sum += vec4(c.rgb * k, k) * w;
            weights += w;
        }
        sum /= weights;
        cover = sum.a;
        colour = sum.rgb / max(sum.a, 1e-5);
    }
    oColor = vec4(colour, plain ? cover + 2.0 : cover);
}
