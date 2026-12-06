#version 450
// FX Tree operators that move or sample the picture (src/fx_graph.cpp GpuGeometry). p0: size, aspect; p1.x: kind. All positions are
// fractions of the picture, y up. 0 Transform: p2 = (translation x, y, pivot x, y), p3 = (scale x, y, rotation in radians, aspect), p4.rgb = fill colour.
// 1 Crop: p2 = (left, bottom, right, top), p4.rgb = fill. 2 Radial blur: p2 = (centre x, y, zoom, angle in radians).
// Outside the picture (or the crop) the fill colour shows, with full coverage.
#include "fx.glsl"
vec2 toUp(vec2 uv) { return vec2(uv.x, 1.0 - uv.y); }
vec2 toDown(vec2 p) { return vec2(p.x, 1.0 - p.y); }
float hash2(vec2 c, float z) {       // Hoskins' hash without sine: no visible pattern in the cells
    vec3 p3 = fract(vec3(c.xyx + z * 0.1031) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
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
    } else if (kind == 4) {
        // window filters: p2 = (sub, radius x, radius y, a), p3.x = b. 0 edge detect (Sobel on the luminance, a = scale, b = minimum), 1 median, 2 rank (a = level 0..1), 3 min / max (a: 0 min, 1 max)
        const vec2 px = 1.0 / size;
        const int sub = int(fx.p[2].x + 0.5), rx = int(fx.p[2].y + 0.5), ry = int(fx.p[2].z + 0.5);
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        if (sub == 0) {
            float l[9];
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) l[(j + 1) * 3 + i + 1] = dot(textureLod(inputs[0], uv + vec2(i, j) * px, 0.0).rgb, vec3(0.3, 0.59, 0.11));
            const float gx = (l[2] + 2.0 * l[5] + l[8]) - (l[0] + 2.0 * l[3] + l[6]), gy = (l[6] + 2.0 * l[7] + l[8]) - (l[0] + 2.0 * l[1] + l[2]);
            float e = length(vec2(gx, gy)) * fx.p[2].w;
            if (e < fx.p[3].x) e = 0.0;
            oColor = vec4(vec3(e), own.a);
        } else {
            float v[3][25];
            int count = 0;
            for (int j = -ry; j <= ry; ++j) for (int i = -rx; i <= rx; ++i) {
                const vec3 c = textureLod(inputs[0], uv + vec2(i, j) * px, 0.0).rgb;
                v[0][count] = c.r; v[1][count] = c.g; v[2][count] = c.b;
                ++count;
            }
            vec3 outc = vec3(0.0);
            for (int ch = 0; ch < 3; ++ch) {
                for (int a = 1; a < count; ++a) {     // insertion sort
                    const float key = v[ch][a];
                    int b = a - 1;
                    while (b >= 0 && v[ch][b] > key) { v[ch][b + 1] = v[ch][b]; --b; }
                    v[ch][b + 1] = key;
                }
                int pick = count / 2;
                if (sub == 2) pick = int(clamp(fx.p[2].w, 0.0, 1.0) * float(count - 1) + 0.5);
                if (sub == 3) pick = fx.p[2].w > 0.5 ? count - 1 : 0;
                outc[ch] = v[ch][pick];
            }
            oColor = vec4(outc, own.a);
        }
    } else if (kind == 8) {
        // Mosaic: p2 = (tile size px, grout width px, lighten grout 0..10, opacity 0..1). Jittered-grid cells; each is one flat colour with a lit bevel.
        const vec2 pos = gl_FragCoord.xy;
        const float cell = fx.p[2].x;
        const vec2 g = floor(pos / cell);
        float d1 = 1e9, d2 = 1e9;
        vec2 c1 = vec2(0.0), c2 = vec2(0.0);
        for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
            const vec2 id = g + vec2(i, j);
            const vec2 pt = (id + 0.15 + 0.7 * vec2(hash2(id, 3.0), hash2(id, 9.0))) * cell;
            const float d = length(pos - pt);
            if (d < d1) { d2 = d1; c2 = c1; d1 = d; c1 = pt; } else if (d < d2) { d2 = d; c2 = pt; }
        }
        const float edge = (d2 - d1) * 0.5 * (1.0 + 0.0);       // approx distance to the border between the two cells
        const vec4 src = textureLod(inputs[0], clamp(c1 / size, 0.0, 1.0), 0.0);
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        const float bevel = clamp(edge / max(cell * 0.35, 1.0), 0.0, 1.0);
        const vec2 lightDir = normalize(vec2(-1.0, 1.0));
        const float lit = dot(normalize(pos - c1 + 1e-3), lightDir) * (1.0 - bevel) * 0.55;
        vec3 col = src.rgb * (1.0 + lit);
        const float grout = 1.0 - smoothstep(fx.p[2].y * 0.5 - 0.5, fx.p[2].y * 0.5 + 0.5, edge);
        col = mix(col, src.rgb * (0.35 + 0.065 * fx.p[2].z), grout);
        oColor = vec4(mix(own.rgb, col, fx.p[2].w), own.a);
    } else if (kind >= 15 && kind <= 23) {
        // painterly effects, own models: p2 = (a, b, c, d), p3.w = opacity
        const vec2 px = 1.0 / size, pos = gl_FragCoord.xy;
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        const vec3 lw = vec3(0.3, 0.59, 0.11);
        const float lum = dot(own.rgb, lw);
        vec3 col = own.rgb;
        if (kind == 15 || kind == 16) {          // Charcoal / Chalk and Charcoal: strokes on paper
            const float h = hash2(floor(pos * 0.5), 2.0);
            float edge = 0.0;
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) edge += abs(dot(textureLod(inputs[0], uv + vec2(i, j) * px * 2.0, 0.0).rgb, lw) - lum);
            edge *= 0.5;
            if (kind == 15) col = vec3(1.0 - clamp(edge * (1.0 + fx.p[2].x) * 2.0 + (1.0 - lum) * (0.25 + 0.06 * fx.p[2].y) * (0.7 + 0.6 * h), 0.0, 1.0));
            else {
                const float dark = clamp((0.45 - lum) * 3.0 * (fx.p[2].x / 6.0), 0.0, 1.0), light = clamp((lum - 0.55) * 3.0 * (fx.p[2].y / 6.0), 0.0, 1.0);
                col = vec3(0.55) * (1.0 - dark * (0.6 + 0.4 * h)) + light * (0.45 + 0.4 * h) * fx.p[2].z;
                col -= edge * 0.6;
            }
        } else if (kind == 17) {                 // Chrome: the brightness bent through a reflection curve
            const float t = lum * (1.5 + fx.p[2].x * 0.6) * 3.14159;
            const float v = 0.5 + 0.5 * sin(t + 1.0) * (1.0 - 0.04 * fx.p[2].y) + 0.12 * (lum - 0.5);
            col = vec3(v * 0.9, v * 0.97, v * 1.1);
        } else if (kind == 18) {                 // Craquelure: a network of cracks (cell borders) on the picture
            const float cell = max(fx.p[2].x, 4.0);
            const vec2 g = floor(pos / cell);
            float d1 = 1e9, d2 = 1e9;
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                const vec2 id = g + vec2(i, j);
                const float d = length(pos - (id + 0.15 + 0.7 * vec2(hash2(id, 3.0), hash2(id, 9.0))) * cell);
                if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) d2 = d;
            }
            const float crack = 1.0 - smoothstep(0.3, 0.3 + max(fx.p[2].y * 0.25, 0.7), (d2 - d1) * 0.5);
            col = own.rgb * (1.0 - crack * (0.8 - 0.05 * fx.p[2].z));
        } else if (kind == 19) {                 // Dark Strokes: dark areas get dark strokes, light areas light ones
            const vec2 r = vec2(pos.x * 0.8 + pos.y * 0.6, pos.y * 0.8 - pos.x * 0.6);
            const float stroke = hash2(floor(vec2(r.x / 14.0, r.y / 2.0)), 1.0);
            const float dark = clamp((0.4 - lum) * 2.5, 0.0, 1.0) * stroke * fx.p[2].y * 0.18, light = clamp((lum - 0.6) * 2.5, 0.0, 1.0) * (1.0 - stroke) * fx.p[2].z * 0.2;
            col = own.rgb * (1.0 - dark) + light;
        } else if (kind == 20) {                 // Dry Brush / Fresco / Watercolor: flat strokes, edges kept (Kuwahara)
            const int r = int(clamp(abs(fx.p[2].w - 1.0) < 0.5 ? fx.p[2].x * 0.5 : fx.p[2].x, 1.0, 5.0));      // Fresco keeps small dabs
            vec3 meanBest = own.rgb;
            float varBest = 1e9;
            for (int q = 0; q < 4; ++q) {
                const ivec2 o = ivec2((q & 1) == 0 ? -r : 0, (q & 2) == 0 ? -r : 0);
                vec3 sum = vec3(0.0); float sq = 0.0; float cnt = 0.0;
                for (int j = 0; j <= r; ++j) for (int i = 0; i <= r; ++i) {
                    const vec3 c = textureLod(inputs[0], uv + vec2(o + ivec2(i, j)) * px, 0.0).rgb;
                    sum += c; sq += dot(c, c); cnt += 1.0;
                }
                const vec3 m = sum / cnt;
                const float v = sq / cnt - dot(m, m);
                if (v < varBest) { varBest = v; meanBest = m; }
            }
            col = meanBest;
            const int kindFinish = int(fx.p[2].w + 0.5);
            if (kindFinish == 1) { col = pow(max(col, 0.0), vec3(0.7)); col = mix(vec3(dot(col, lw)), col, 0.85); col = mix(col, vec3(1.0), 0.18) + (hash2(floor(pos * 0.5), 4.0) - 0.5) * 0.05 * fx.p[2].z; }      // Fresco: pale, bright, soft dabs (as the FX Viewer)
            else if (kindFinish == 2) col = mix(col, vec3(dot(col, lw)), -0.15) + (hash2(floor(pos * 0.5), 4.0) - 0.5) * 0.04 * fx.p[2].z - 0.04 * fx.p[2].y * (1.0 - dot(col, lw));   // Watercolor: soft, saturated, paper grain
            else col = floor(col * 12.0 + 0.5) / 12.0;                                              // Dry Brush
        } else if (kind == 21) {                 // Graphic Pen: diagonal ink lines on paper
            const float line = abs(fract((pos.x + pos.y) / max(fx.p[2].x * 0.5, 3.0)) - 0.5) * 2.0;
            const float ink = 1.0 - smoothstep(0.0, 0.25, line - (1.0 - lum) * 1.1 + 0.15);
            col = vec3(1.0 - ink);
        } else if (kind == 22) {                 // Smudge Stick: the picture smeared along a diagonal, highlights lightened
            vec3 sum = vec3(0.0);
            const float len = 2.0 + fx.p[2].x * 3.0;
            for (int i = -4; i <= 4; ++i) sum += textureLod(inputs[0], uv + vec2(1.0, -1.0) * float(i) / 4.0 * len * px, 0.0).rgb;
            col = sum / 9.0;
            col += max(dot(col, lw) - (1.0 - fx.p[2].y * 0.03), 0.0) * fx.p[2].z * 0.25;
        } else {                                 // Spatter: pixels scattered within a radius
            const vec2 j = vec2(hash2(floor(pos), 6.0), hash2(floor(pos), 13.0)) - 0.5;
            col = textureLod(inputs[0], clamp(uv + j * fx.p[2].x * 1.5 * px, 0.0, 1.0), 0.0).rgb;
        }
        oColor = vec4(mix(own.rgb, clamp(col, 0.0, 1.0), fx.p[3].w), own.a);
    } else if (kind >= 9 && kind <= 14) {
        // more painterly effects: p2 = (a, b, c, d), p3.w = opacity
        const vec2 px = 1.0 / size, pos = gl_FragCoord.xy;
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        const vec3 lw = vec3(0.3, 0.59, 0.11);
        vec3 col = own.rgb;
        if (kind == 9) {            // Emboss: grey relief of the brightness slope, a = relief, b = light angle
            const vec2 dir = vec2(cos(fx.p[2].y), -sin(fx.p[2].y)) * px;
            const float h1 = dot(textureLod(inputs[0], uv + dir, 0.0).rgb, lw), h0 = dot(textureLod(inputs[0], uv - dir, 0.0).rgb, lw);
            col = own.rgb * clamp(0.65 + (h1 - h0) * fx.p[2].x * 0.6, 0.0, 1.6);      // as the FX Viewer: the picture's colours where the relief faces the light, dark elsewhere
        } else if (kind == 10) {    // Poster Edges: a = edge thickness, b = edge intensity, c = posterization
            const float levels = 8.0 + max(fx.p[2].z, 0.0) * 4.0;      // finer steps: the FX Viewer keeps most of the colour
            col = floor(own.rgb * levels + 0.5) / levels;
            const vec2 e = px * max(fx.p[2].x * 0.5, 1.0);
            float l[9];
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) l[(j + 1) * 3 + i + 1] = dot(textureLod(inputs[0], uv + vec2(i, j) * e, 0.0).rgb, lw);
            const float gx = (l[2] + 2.0 * l[5] + l[8]) - (l[0] + 2.0 * l[3] + l[6]), gy = (l[6] + 2.0 * l[7] + l[8]) - (l[0] + 2.0 * l[1] + l[2]);
            col *= 1.0 - smoothstep(0.4, 1.0, length(vec2(gx, gy)) * fx.p[2].y);      // thin black outlines on the strong edges only
        } else if (kind == 11) {    // Ripple: a = size, b = magnitude
            const float period = max(fx.p[2].x, 1.0) * 4.0, amp = fx.p[2].y * 0.8;
            const vec2 move = vec2(sin(pos.y / period * 6.2832 + sin(pos.x / period * 1.7) * 2.0), sin(pos.x / period * 6.2832 + sin(pos.y / period * 1.3) * 2.0)) * amp;
            col = textureLod(inputs[0], clamp(uv + move * px, 0.0, 1.0), 0.0).rgb;
        } else if (kind == 12) {    // Film Grain: a = grain, b = highlight area, c = highlight intensity
            const float lum = dot(col, lw);
            const float n = hash2(floor(pos), 5.0) + hash2(floor(pos), 11.0) - 1.0;
            col += n * fx.p[2].x * 0.03 * (1.0 - 0.5 * lum);
            col += max(lum - (1.0 - fx.p[2].y * 0.04), 0.0) * fx.p[2].z * 0.2;
        } else if (kind == 13) {    // Halftone Screen: a = size, b = contrast, c = 0 circle, 1 dot, 2 line
            float lum = dot(col, lw);
            lum = clamp((lum - 0.5) * (1.0 + fx.p[2].y * 0.2) + 0.5, 0.0, 1.0);
            const float ca = 0.7071, sa = 0.7071;
            const vec2 r = vec2(pos.x * ca - pos.y * sa, pos.x * sa + pos.y * ca) / fx.p[2].x;
            const vec2 f = fract(r) - 0.5;
            float ink;
            if (fx.p[2].z > 1.5) ink = 1.0 - smoothstep(0.0, 0.5, abs(f.y) / max(1.0 - lum, 1e-3) * 0.5 + 0.0) ;
            else ink = 1.0 - smoothstep(0.0, 1.0, (length(f) - 0.7071 * sqrt(1.0 - lum)) * fx.p[2].x * 0.7 + 0.5);
            col = vec3(1.0 - clamp(ink, 0.0, 1.0));
        } else {                    // Neon Glow: a = glow size, b = brightness
            const float rad = fx.p[2].x;
            float e = 0.0;
            for (int k = 0; k < 12; ++k) {
                const float a = 6.2832 * float(k) / 12.0;
                const vec2 q = uv + vec2(cos(a), sin(a)) * rad * px * (0.5 + 0.5 * float(k % 2));
                const float c0 = dot(textureLod(inputs[0], q, 0.0).rgb, lw);
                e += abs(c0 - dot(own.rgb, lw));
            }
            e /= 12.0;
            col = mix(own.rgb * 0.35, vec3(0.25, 0.8, 1.0) * (0.5 + own.rgb), clamp(e * fx.p[2].y * 0.5, 0.0, 1.0));
        }
        oColor = vec4(mix(own.rgb, clamp(col, 0.0, 1.0), fx.p[3].w), own.a);
    } else if (kind >= 5 && kind <= 7) {
        const vec2 px = 1.0 / size;
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        if (kind == 7) {
            // turbulent distortion: p2 = (lattice x, y, offset x, y) as fractions, p3 = (scale x, y, z offset)
            // three octaves of smooth lattice noise (each twice as fine, half as strong); the picture moves by up to about one lattice cell times the scale
            vec2 n = vec2(0.0);
            float amp = 1.0, norm = 0.0;
            for (int o = 0; o < 3; ++o) {
                const float ang = 0.9 * float(o) + 0.4, ca = cos(ang), sa = sin(ang);
                vec2 q = (p + fx.p[2].zw) / fx.p[2].xy;
                q = vec2(q.x * ca - q.y * sa, q.x * sa + q.y * ca) * exp2(float(o)) + float(o) * 7.3;
                const float z = fx.p[3].z * 0.37 + float(o);
                const vec2 i = floor(q), f = fract(q), w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
                const vec2 a = vec2(hash2(i, z), hash2(i + 17.0, z)), b = vec2(hash2(i + vec2(1, 0), z), hash2(i + vec2(1, 0) + 17.0, z));
                const vec2 c = vec2(hash2(i + vec2(0, 1), z), hash2(i + vec2(0, 1) + 17.0, z)), d = vec2(hash2(i + vec2(1, 1), z), hash2(i + vec2(1, 1) + 17.0, z));
                n += (mix(mix(a, b, w.x), mix(c, d, w.x), w.y) * 2.0 - 1.0) * amp;
                norm += amp; amp *= 0.5;
            }
            n /= norm;
            const vec2 move = n * fx.p[3].xy * fx.p[2].xy * 1.5;
            oColor = textureLod(inputs[0], clamp(uv + vec2(move.x, -move.y), 0.0, 1.0), 0.0);
        } else {
            // bump matte (inputs[1]): its brightness is the height; p2.x = scale, p2.y = light angle (kind 6), p4.rgb = light colour
            const vec2 e = 2.0 * px;
            const vec3 lw = vec3(0.3, 0.59, 0.11);
            const float hx = dot(textureLod(inputs[1], uv + vec2(e.x, 0), 0.0).rgb - textureLod(inputs[1], uv - vec2(e.x, 0), 0.0).rgb, lw);
            const float hy = dot(textureLod(inputs[1], uv + vec2(0, e.y), 0.0).rgb - textureLod(inputs[1], uv - vec2(0, e.y), 0.0).rgb, lw);
            const vec2 grad = vec2(hx, hy) * 0.5;      // per pixel
            if (kind == 5) {
                oColor = textureLod(inputs[0], clamp(uv - grad * fx.p[2].x * 150.0 * px, 0.0, 1.0), 0.0);
            } else {
                const vec3 nrm = normalize(vec3(-grad * fx.p[2].x * 12.0, 1.0));
                const vec3 light = normalize(vec3(cos(fx.p[2].y), -sin(fx.p[2].y), 1.0));
                const float shade = dot(nrm, light) / dot(vec3(0, 0, 1), light);     // flat ground keeps the picture
                oColor = vec4(own.rgb * max(shade, 0.0) * fx.p[4].rgb, own.a);
            }
        }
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
