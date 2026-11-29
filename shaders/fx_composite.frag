#version 450
// Depth of field and bokeh, the tone map, the glow laid over, colour correction (after ISX's).
// inputs: picture, half size picture, depth, depth of the see-through surfaces, glow
// p0: size, tone map (0 ACES, 1 AgX, 2 standard, 3 the table in inputs[5], 4 raw), glow on; p1: depth of field strength, focus distance (0: the centre),
// bokeh on, blades; p2: bokeh highlights, colour correction on, see-through on, hue (radians)
// p3: brightness, contrast, gamma, saturation; p4: vibrance, temperature, tint; p5: channel gains
#include "fx.glsl"
vec3 agxContrast(vec3 x) { const vec3 x2 = x * x, x4 = x2 * x2; return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232; }
vec3 agx(vec3 v) {
    const mat3 into = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772, 0.0784336, 0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 back = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417, -0.0980434501171241, -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    v = clamp(log2(into * max(v, vec3(1e-10))), -12.47393, 4.026069);
    return clamp(back * agxContrast((v + 12.47393) / 16.499999), 0.0, 1.0);   // already encoded for the screen
}
// a renderer's view transform from a table (color_lut.h): logarithmic axes, one slice per blue, side by side
vec3 entry(ivec3 i) { return texelFetch(inputs[5], ivec2(i.b * 65 + i.r, i.g), 0).rgb; }
vec3 looked(vec3 c) {
    const float n = 65.0, floor_ = 1.0 / 1024.0, top = 256.0;
    const vec3 at_ = clamp(log2((max(c, vec3(0.0)) + floor_) / floor_) / log2((top + floor_) / floor_), 0.0, 1.0) * (n - 1.0);
    const ivec3 low = ivec3(min(floor(at_), vec3(n - 2.0)));
    const vec3 f = at_ - vec3(low);
    // between the four corners of the tetrahedron around the point, so that greys are made from greys alone
    const ivec3 first = f.r >= f.g ? (f.r >= f.b ? ivec3(1, 0, 0) : ivec3(0, 0, 1)) : (f.g >= f.b ? ivec3(0, 1, 0) : ivec3(0, 0, 1));
    const ivec3 last = f.r < f.g ? (f.r < f.b ? ivec3(1, 0, 0) : ivec3(0, 0, 1)) : (f.g < f.b ? ivec3(0, 1, 0) : ivec3(0, 0, 1));   // the axis of the smallest part
    const float most = max(f.r, max(f.g, f.b)), least = min(f.r, min(f.g, f.b)), middle = f.r + f.g + f.b - most - least;
    return (1.0 - most) * entry(low) + (most - middle) * entry(low + first) + (middle - least) * entry(low + ivec3(1) - last) + least * entry(low + ivec3(1));
}
vec3 toneMapped(vec3 c) {
    const int which = int(fx.p[0].z + 0.5);
    if (which == 1) return agx(c);
    if (which == 3) return looked(c);
    if (which == 4) return clamp(c, 0.0, 1.0);
    return toScreen(which == 0 ? filmic(c) : clamp(c, 0.0, 1.0));
}
vec3 corrected(vec3 c) {
    if (fx.p[2].y < 0.5) return c;
    const float hue = fx.p[2].w, temperature = fx.p[4].y, tint = fx.p[4].z;
    c *= fx.p[5].rgb;
    c *= vec3(1.0 + 0.30 * temperature, 1.0 - 0.20 * tint, 1.0 - 0.30 * temperature);
    if (abs(hue) > 1e-4) {
        const float cs = cos(hue), sn = sin(hue);
        const float y = dot(c, vec3(0.299, 0.587, 0.114)), i = dot(c, vec3(0.596, -0.274, -0.322)), q = dot(c, vec3(0.211, -0.523, 0.312));
        const float i2 = i * cs - q * sn, q2 = i * sn + q * cs;
        c = vec3(y + 0.956 * i2 + 0.621 * q2, y - 0.272 * i2 - 0.647 * q2, y - 1.106 * i2 + 1.703 * q2);
    }
    const float luma = dot(c, vec3(0.299, 0.587, 0.114));
    const float saturation = fx.p[3].w * (1.0 + fx.p[4].x * (1.0 - clamp(max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b)), 0.0, 1.0)));
    c = vec3(luma) + (c - vec3(luma)) * saturation + fx.p[3].x;
    c = (c - 0.5) * fx.p[3].y + 0.5;
    return clamp(pow(clamp(c, 0.0, 1.0), vec3(1.0 / max(fx.p[3].z, 0.01))), 0.0, 1.0);
}
float depthAt(vec2 uv) {
    float d = textureLod(inputs[2], uv, 0.0).r;
    if (fx.p[2].z > 0.5) d = min(d, textureLod(inputs[3], uv, 0.0).r);
    return d;
}
float distanceAt(vec2 uv) {
    const float d = depthAt(uv);
    return d >= 0.999999 ? scene.sizes.x * 1000.0 : max(-viewAt(uv, d).z, 1e-4);
}
float confusion(float away, float focus) { return clamp(abs(away - focus) / max(away, 1e-4) * fx.p[1].x * 5.0, 0.0, 1.0); }

void main() {
    const vec2 size = fx.p[0].xy, uv = gl_FragCoord.xy / size;
    const vec4 own = textureLod(inputs[0], uv, 0.0);
    const bool plain = own.a > 1.5;   // a colour that is shown as it is (not tone mapped)
    float cover = plain ? own.a - 2.0 : own.a;
    vec3 colour = own.rgb;
    if (fx.p[1].x > 0.0) {
        float focus = fx.p[1].y;
        if (focus <= 0.0) {   // what is in the middle of the view; with nothing there, the scene's origin
            float nearest = 1e30;
            for (int i = 0; i < 5; ++i) {
                const vec2 at_ = vec2(0.5) + (i == 0 ? vec2(0.0) : vec2(i < 3 ? (i == 1 ? -8.0 : 8.0) : 0.0, i > 2 ? (i == 3 ? -8.0 : 8.0) : 0.0) / size);
                if (depthAt(at_) < 0.999999) nearest = min(nearest, distanceAt(at_));
            }
            focus = nearest < 1e29 ? nearest : max(-(scene.view * vec4(0.0, 0.0, 0.0, 1.0)).z, 1e-3);
        }
        const float away = distanceAt(uv), mine = confusion(away, focus), radius = mine * 26.0 * max(size.y / 1080.0, 0.5);
        if (radius > 0.6) {
            const bool bokeh = fx.p[1].z > 0.5;
            const int taps = bokeh ? 64 : 48;
            const float turn = 6.2831853 * noise(gl_FragCoord.xy), blades = fx.p[1].w;
            vec4 sum = vec4(colour * cover, cover);
            float weights = 1.0;
            for (int i = 0; i < taps; ++i) {
                float r = sqrt((float(i) + 0.5) / float(taps)) * radius;
                const float a = float(i) * 2.399963 + turn;
                if (blades > 2.5) { const float part = 6.2831853 / blades; r *= cos(0.5 * part) / cos(mod(a, part) - 0.5 * part); }
                const vec2 there = uv + vec2(cos(a), sin(a)) * r / size;
                vec4 s;
                if (!bokeh && radius > 6.0) s = textureLod(inputs[1], there, 0.0);   // far out of focus: the half size copy fills the gaps
                else {
                    const vec4 c = textureLod(inputs[0], there, 0.0);
                    const float k = c.a > 1.5 ? c.a - 2.0 : c.a;
                    s = vec4(c.rgb * k, k);
                }
                const float theirs = distanceAt(there);
                float w = theirs < away ? clamp(confusion(theirs, focus) / max(mine, 1e-3), 0.0, 1.0) : 1.0;   // a sharp surface in front does not smear over a blurred one behind
                if (bokeh) w *= 1.0 + fx.p[2].x * 6.0 * smoothstep(1.0, 4.0, max(s.r, max(s.g, s.b)));   // bright points become discs
                sum += s * w;
                weights += w;
            }
            sum /= weights;
            cover = sum.a;
            colour = sum.rgb / max(sum.a, 1e-5);
        }
    }
    vec3 shown = plain ? toScreen(clamp(colour, 0.0, 1.0)) : toneMapped(colour);
    if (fx.p[0].w > 0.5) {   // the glow, laid over after the tone map; over the empty background it adds coverage of its own
        const vec3 glow = clamp(toneMapped(textureLod(inputs[4], uv, 0.0).rgb) - toneMapped(vec3(0.0)), 0.0, 1.0);
        const float more = cover + (1.0 - cover) * clamp(max(glow.r, max(glow.g, glow.b)), 0.0, 1.0);
        const vec3 together = cover * (1.0 - (1.0 - shown) * (1.0 - glow)) + (1.0 - cover) * glow;
        if (more > 1e-4) shown = clamp(together / more, 0.0, 1.0);
        cover = more;
    }
    oColor = vec4(corrected(shown), cover);
}
