#version 450
// FX Tree operators that move or sample the picture (src/fx_graph.cpp GpuGeometry). p0: size, aspect; p1.x: kind. All positions are
// fractions of the picture, y up. 0 Transform: p2 = (translation x, y, pivot x, y), p3 = (scale x, y, rotation in radians, aspect), p4.rgb = fill colour.
// 1 Crop: p2 = (left, bottom, right, top), p4.rgb = fill. 2 Radial blur: p2 = (centre x, y, zoom, angle in radians).
// Outside the picture (or the crop) the fill colour shows, with full coverage.
#include "fx.glsl"
vec2 toUp(vec2 uv) { return vec2(uv.x, 1.0 - uv.y); }
vec2 toDown(vec2 p) { return vec2(p.x, 1.0 - p.y); }
void main() {
    const vec2 size = fx.p[0].xy, uv = gl_FragCoord.xy / size;
    const int kind = int(fx.p[1].x + 0.5);
    const float aspect = fx.p[0].z;
    const vec4 fill = vec4(fx.p[4].rgb, 1.0);
    vec2 p = toUp(uv);
    if (kind == 0) {
        const vec2 pivot = vec2(0.5) + fx.p[2].zw;
        vec2 c = (p - pivot - fx.p[2].xy) * vec2(aspect, 1.0);
        const float a = -fx.p[3].z, ca = cos(a), sa = sin(a);
        c = vec2(c.x * ca - c.y * sa, c.x * sa + c.y * ca) / max(abs(fx.p[3].xy), vec2(1e-4)) * sign(fx.p[3].xy + vec2(1e-9));
        const vec2 src = c / vec2(aspect, 1.0) + pivot;
        if (src.x < 0.0 || src.x > 1.0 || src.y < 0.0 || src.y > 1.0) { oColor = fill; return; }
        oColor = textureLod(inputs[0], toDown(src), 0.0);
    } else if (kind == 1) {
        if (p.x < fx.p[2].x || p.x > fx.p[2].z || p.y < fx.p[2].y || p.y > fx.p[2].w) { oColor = fill; return; }
        oColor = textureLod(inputs[0], uv, 0.0);
    } else if (kind == 3) {
        // lens warps: p2 = (centre x, y, diameter, amount), p3.x = 0 swirl, 1 pinch, 2 spherize, 3 twist; p3.y = twist axis
        const vec2 centre = fx.p[2].xy, k = vec2(aspect, 1.0);
        const float radius = max(0.5 * fx.p[2].z, 1e-3), amount = fx.p[2].w;
        const int sub = int(fx.p[3].x + 0.5);
        vec2 d = (p - centre) * k;
        const float r = length(d) / radius;
        if (sub == 3) {      // Twist: the turn grows along the axis
            const float along = fx.p[3].y > 0.5 ? d.x : d.y, a = amount * along * 2.0, ca = cos(a), sa = sin(a);
            d = vec2(d.x * ca - d.y * sa, d.x * sa + d.y * ca);
        } else if (r < 1.0) {
            if (sub == 0) { const float a = amount * (1.0 - r) * (1.0 - r), ca = cos(a), sa = sin(a); d = vec2(d.x * ca - d.y * sa, d.x * sa + d.y * ca); }
            else if (sub == 1) d *= 1.0 - amount * (1.0 - r) * (1.0 - r);
            else d *= mix(1.0, (1.0 - sqrt(max(1.0 - r * r, 0.0))) / max(r, 1e-4), clamp(amount, -1.0, 1.0));
        }
        oColor = textureLod(inputs[0], toDown(clamp(centre + d / k, 0.0, 1.0)), 0.0);
    } else {
        const vec2 centre = fx.p[2].xy;
        vec4 sum = vec4(0.0);
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        for (int i = 0; i < 32; ++i) {
            const float t = float(i) / 31.0, s = mix(1.0, max(fx.p[2].z, 1e-3), t), a = fx.p[2].w * t, ca = cos(a), sa = sin(a);
            vec2 d = (p - centre) * vec2(aspect, 1.0);
            d = vec2(d.x * ca - d.y * sa, d.x * sa + d.y * ca) / s;
            sum += textureLod(inputs[0], toDown(clamp(centre + d / vec2(aspect, 1.0), 0.0, 1.0)), 0.0);
        }
        oColor = vec4(sum.rgb / 32.0, own.a);
    }
}
