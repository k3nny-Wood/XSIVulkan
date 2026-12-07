#version 450
// FX Tree operators that move or sample the picture (src/fx_graph.cpp GpuGeometry). p0: size, aspect; p1.x: kind. All positions are
// fractions of the picture, y up. 0 Transform: p2 = (translation x, y, pivot x, y), p3 = (scale x, y, rotation in radians, aspect), p4.rgb = fill colour.
// 1 Crop: p2 = (left, bottom, right, top), p4.rgb = fill. 2 Radial blur: p2 = (centre x, y, zoom, angle in radians).
// Outside the picture (or the crop) the fill colour shows, with full coverage.
#include "fx.glsl"
vec2 toUp(vec2 uv) { return vec2(uv.x, 1.0 - uv.y); }
vec2 toDown(vec2 p) { return vec2(p.x, 1.0 - p.y); }
float sobelAt(vec2 uv, vec2 e) {       // edge strength of the brightness
    const vec3 lw = vec3(0.3, 0.59, 0.11);
    float l[9];
    for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) l[(j + 1) * 3 + i + 1] = dot(textureLod(inputs[0], clamp(uv + vec2(i, j) * e, 0.0, 1.0), 0.0).rgb, lw);
    const float gx = (l[2] + 2.0 * l[5] + l[8]) - (l[0] + 2.0 * l[3] + l[6]), gy = (l[6] + 2.0 * l[7] + l[8]) - (l[0] + 2.0 * l[1] + l[2]);
    return length(vec2(gx, gy));
}
float hash2(vec2 c, float z) {       // Hoskins' hash without sine: no visible pattern in the cells
    vec3 p3 = fract(vec3(c.xyx + z * 0.1031) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float vnoise(vec2 p) {                 // smooth value noise
    const vec2 i = floor(p), f = fract(p), w = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash2(i, 41.0), hash2(i + vec2(1, 0), 41.0), w.x), mix(hash2(i + vec2(0, 1), 41.0), hash2(i + vec2(1, 1), 41.0), w.x), w.y);
}
float texH(int type, vec2 p) {         // the four textures of the texture controls: 0 brick, 1 burlap, 2 canvas, 3 sandstone
    if (type == 0) { const vec2 q = vec2(p.x / 14.0 + 0.5 * floor(p.y / 7.0), p.y / 7.0), f = fract(q); return 1.0 - clamp(step(f.x, 0.09) + step(f.y, 0.14), 0.0, 1.0) * 0.8 + 0.08 * (hash2(floor(q), 5.0) - 0.5); }
    if (type == 2) return 0.5 + 0.2 * sin(p.x * 2.1) + 0.2 * sin(p.y * 2.1) + 0.1 * (hash2(floor(p * 0.6), 9.0) - 0.5);
    if (type == 3) return 0.6 * vnoise(p * 0.8) + 0.3 * vnoise(p * 1.9) + 0.2 * hash2(floor(p), 12.0);
    return 0.5 + 0.28 * sin(p.x * 1.3) * sin(p.y * 1.3) + 0.4 * (hash2(floor(p * 0.8), 31.0) - 0.5);
}
float texLit(int type, vec2 p, float ang) {     // the texture lit from the angle (screen y up)
    const vec2 g = vec2(texH(type, p + vec2(1, 0)) - texH(type, p - vec2(1, 0)), texH(type, p + vec2(0, 1)) - texH(type, p - vec2(0, 1)));
    return -dot(g, vec2(cos(ang), sin(ang)));
}
float burlap(vec2 p) {                 // a woven canvas height
    return 0.5 + 0.28 * sin(p.x * 1.3) * sin(p.y * 1.3) + 0.4 * (hash2(floor(p * 0.8), 31.0) - 0.5);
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
        vec2 srcDown = toDown(src);
        if (fx.p[5].x > 0.5) srcDown = (floor(srcDown * size) + 0.5) / size;      // Point filtering (Resize)
        oColor = textureLod(inputs[0], srcDown, 0.0);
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
            const int dt = int(fx.p[3].y + 0.5);
            const float wm = dt == 1 ? 1.0 : 2.0;      // Prewitt weights the middle row like the others
            float gx = (l[2] + wm * l[5] + l[8]) - (l[0] + wm * l[3] + l[6]), gy = (l[6] + wm * l[7] + l[8]) - (l[0] + wm * l[1] + l[2]);
            if (dt == 1) { gx *= 4.0 / 3.0; gy *= 4.0 / 3.0; }      // same overall weight as Sobel
            if (dt == 2) {      // Nevatia: a gradient over a wider window
                const float a = dot(textureLod(inputs[0], uv + vec2(2, 0) * px, 0.0).rgb - textureLod(inputs[0], uv - vec2(2, 0) * px, 0.0).rgb, vec3(0.3, 0.59, 0.11));
                const float b = dot(textureLod(inputs[0], uv + vec2(0, 2) * px, 0.0).rgb - textureLod(inputs[0], uv - vec2(0, 2) * px, 0.0).rgb, vec3(0.3, 0.59, 0.11));
                gx = gx * 0.5 + a * 2.0; gy = gy * 0.5 + b * 2.0;
            }
            float e = length(vec2(gx, gy)) * fx.p[2].w;
            if (e < fx.p[3].x) e = 0.0;
            oColor = vec4(vec3(e), own.a);
        } else if (int(fx.p[3].y + 0.5) >= 0 && fx.p[3].y > -0.5) {
            // the whole pixel with the picked rank of the search value (red, green, blue, alpha or luminance)
            float key[25]; vec4 cc[25];
            int count = 0;
            const int mode = int(fx.p[3].y + 0.5);
            for (int j = -ry; j <= ry; ++j) for (int i = -rx; i <= rx; ++i) {
                const vec4 c = textureLod(inputs[0], uv + vec2(i, j) * px, 0.0);
                cc[count] = c;
                key[count] = mode == 0 ? c.r : mode == 1 ? c.g : mode == 2 ? c.b : mode == 3 ? c.a : dot(c.rgb, vec3(0.3, 0.59, 0.11));
                ++count;
            }
            for (int a = 1; a < count; ++a) {
                const float k0 = key[a]; const vec4 c0 = cc[a];
                int b = a - 1;
                while (b >= 0 && key[b] > k0) { key[b + 1] = key[b]; cc[b + 1] = cc[b]; --b; }
                key[b + 1] = k0; cc[b + 1] = c0;
            }
            int pick = count / 2;
            if (sub == 2) pick = int(clamp(fx.p[2].w, 0.0, 1.0) * float(count - 1) + 0.5);
            if (sub == 3) pick = fx.p[2].w > 0.5 ? count - 1 : 0;
            const float ownKey = mode == 0 ? own.r : mode == 1 ? own.g : mode == 2 ? own.b : mode == 3 ? own.a : dot(own.rgb, vec3(0.3, 0.59, 0.11));
            oColor = abs(key[pick] - ownKey) <= fx.p[3].x ? own : cc[pick];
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
    } else if (kind >= 24 && kind <= 46) {
        // painterly effects of Painterly Effect 2 and 3, own models: p2 = (a, b, c, d), p3.w = opacity
        const vec2 px = 1.0 / size, pos = gl_FragCoord.xy;
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        const vec3 lw = vec3(0.3, 0.59, 0.11);
        const float lum = dot(own.rgb, lw);
        const float noise = hash2(floor(pos), 21.0), grain = hash2(floor(pos * 0.5), 8.0);
        vec3 col = own.rgb;
        if (kind == 24) {                 // Accented Edges: edges drawn light over the picture
            col = own.rgb + sobelAt(uv, px * max(fx.p[2].x, 1.0)) * fx.p[2].y * 0.05;
        } else if (kind == 40) {                  // Sprayed Strokes: each line of pixels along the direction is shifted by its own random amount, so long ragged streaks appear
            const int dirIndex = int(fx.p[2].z + 0.5) & 3;
            const float ang = dirIndex == 0 ? 0.785 : dirIndex == 1 ? 0.0 : dirIndex == 2 ? -0.785 : 1.5708;
            const vec2 dir = vec2(cos(ang), -sin(ang)), nrm = vec2(-dir.y, dir.x);
            const float across = dot(pos, nrm), along = dot(pos, dir);
            const float reach = (fx.p[2].x + fx.p[2].y) * 2.0;
            const float off = (hash2(vec2(floor(across / 1.5), floor(along / (reach * 1.2 + 4.0))), 14.0) - 0.5) * 2.0 * reach;
            const float side = (hash2(floor(pos), 19.0) - 0.5) * fx.p[2].y * 0.3;
            col = textureLod(inputs[0], clamp(uv + (dir * off + nrm * side) * px, 0.0, 1.0), 0.0).rgb;
        } else if (kind == 25) {   // Angled / Sprayed Strokes: the picture smeared along a direction that follows the tone
            const float ang = lum > 0.5 ? 0.785 : -0.785;
            const vec2 dir = vec2(cos(ang), -sin(ang));
            const float len = fx.p[2].x * 0.5;
            vec3 sum = vec3(0.0);
            for (int i = 0; i < 8; ++i) {
                const float t = (float(i) / 7.0 - 0.5) * len;
                const float jitter = 0.0;
                sum += textureLod(inputs[0], clamp(uv + (dir * t + vec2(-dir.y, dir.x) * jitter) * px, 0.0, 1.0), 0.0).rgb;
            }
            col = sum / 8.0;
        } else if (kind == 26 || kind == 36) {    // Bas Relief / Plaster: a two-tone relief of the brightness
            const vec2 d = vec2(cos(fx.p[2].w), -sin(fx.p[2].w)) * px * (1.0 + fx.p[2].y * 0.3);
            const float h = dot(textureLod(inputs[0], uv + d, 0.0).rgb - textureLod(inputs[0], uv - d, 0.0).rgb, lw);
            const float shade = clamp(0.5 + h * fx.p[2].x * (kind == 26 ? 1.0 : 0.8), 0.0, 1.0);
            col = kind == 26 ? vec3(shade) : mix(vec3(0.25, 0.22, 0.2), vec3(0.95, 0.9, 0.85), shade) * (0.6 + 0.4 * lum);
        } else if (kind == 27) {                  // Colored Pencil: hatched colour on paper, pencil outlines
            const float hatch = 0.5 + 0.5 * sin((pos.x + pos.y) * 3.14159 / max(fx.p[2].x * 0.6, 1.0));
            const float cover = clamp(0.55 + 0.45 * hatch * (0.5 + fx.p[2].y * 0.06), 0.0, 1.0);
            const vec3 paper = vec3(0.6 + fx.p[2].z * 0.004);
            col = mix(paper, own.rgb, cover) - sobelAt(uv, px * 2.0) * 0.5 * (0.4 + fx.p[2].y * 0.05);
        } else if (kind == 28) {                  // Conte Crayon: brown and cream on a canvas weave
            const float weave = 0.5 + 0.25 * sin(pos.x * 1.7) * sin(pos.y * 1.7) + 0.25 * (noise - 0.5);
            const float t = clamp((lum - 0.5) * 2.0 + (weave - 0.5) * fx.p[2].z * 0.3, -1.0, 1.0);
            col = t < 0.0 ? mix(vec3(0.5, 0.45, 0.4), vec3(0.2, 0.12, 0.08), -t) : mix(vec3(0.5, 0.45, 0.4), vec3(0.96, 0.92, 0.85), t);
        } else if (kind == 29) {                  // Diffuse Glow: a white glow around the brights, with grain
            vec3 glow = vec3(0.0);
            for (int k = 0; k < 12; ++k) {
                const float a = 6.2832 * float(k) / 12.0, rr = 6.0 + 8.0 * float(k % 3);
                glow += max(textureLod(inputs[0], clamp(uv + vec2(cos(a), sin(a)) * rr * px * 1.5, 0.0, 1.0), 0.0).rgb - 0.55, 0.0);
            }
            col = own.rgb + glow / 12.0 * fx.p[2].y * 0.35 + (noise - 0.5) * fx.p[2].x * 0.012;
        } else if (kind == 30) {                  // Glowing Edges: bright edges on black
            const float e = sobelAt(uv, px * max(fx.p[2].x, 1.0)) * fx.p[2].y * 0.35;
            col = normalize(own.rgb + 0.05) * (1.2 * clamp(e, 0.0, 1.0));
        } else if (kind == 31) {                  // Ink Outlines: ink edges over a light picture
            const float e = clamp(sobelAt(uv, px * 1.5) * (1.5 + fx.p[2].y * 0.12), 0.0, 1.0);
            col = mix(own.rgb * 0.9 + 0.1, vec3(0.04), e);
        } else if (kind == 32) {                  // Note Paper: grey grainy paper with the bright areas raised
            float bl = lum;
            for (int k = 0; k < 8; ++k) { const float a = 0.785 * float(k); bl += dot(textureLod(inputs[0], clamp(uv + vec2(cos(a), sin(a)) * 2.5 * px, 0.0, 1.0), 0.0).rgb, lw); }
            bl /= 9.0;
            const float thr = 0.5 + (25.0 - fx.p[2].x) * 0.006;
            const float up = bl > thr ? 1.0 : 0.0;
            const vec2 d = vec2(1.0, -1.0) * px * 1.5;
            const float upAt = dot(textureLod(inputs[0], clamp(uv + d, 0.0, 1.0), 0.0).rgb, lw) > thr ? 1.0 : 0.0;
            const float paper = 0.78 + (burlap(pos * 0.9) - 0.5) * 0.02 * (2.0 + fx.p[2].y * 0.4) + (noise - 0.5) * 0.03;
            col = vec3(mix(paper, 0.97, up) - (up - upAt) * 0.12 * (0.5 + fx.p[2].z * 0.1));
        } else if (kind == 34) {                  // Patchwork: square tiles in the picture's colour with a one pixel bevel
            const float cell = max(fx.p[2].x, 4.0);
            const vec2 g = floor(pos / cell), f = (pos - g * cell);
            const vec3 c = textureLod(inputs[0], clamp((g + 0.5) * cell / size, 0.0, 1.0), 0.0).rgb;
            const float lightEdge = (f.x < 1.0 || f.y > cell - 1.0) ? 1.0 : 0.0, darkEdge = (f.x > cell - 1.0 || f.y < 1.0) ? 1.0 : 0.0;
            col = c * (1.0 + (lightEdge - darkEdge) * (0.12 + fx.p[2].y * 0.05));
        } else if (kind == 35) {                  // Photocopy: thin grey edge lines on white paper
            col = mix(fx.p[5].rgb, fx.p[4].rgb, clamp(sobelAt(uv, px) * (0.7 + fx.p[2].y * 0.25), 0.0, 1.0));
        } else if (kind == 37) {                  // Plastic Wrap: broad soft highlights over the full colour
            const vec2 d = px * 4.0;
            const float h = dot(textureLod(inputs[0], uv + d, 0.0).rgb - textureLod(inputs[0], uv - d, 0.0).rgb, lw);
            col = own.rgb * 0.97 + pow(clamp(0.5 + h * fx.p[2].y * 0.9, 0.0, 1.0), 4.0) * fx.p[2].x * 0.045;
        } else if (kind == 38) {                  // Reticulation: black and white grain
            col = (lum + (noise - 0.5) * (0.3 + fx.p[2].x * 0.03) > 0.5) ? fx.p[5].rgb : fx.p[4].rgb;
        } else if (kind == 39) {                  // Sponge: soft mottled blobs
            const float sc = 3.0 + fx.p[2].x * 1.5;
            const vec2 jump = (vec2(vnoise(pos / sc), vnoise(pos / sc + 17.3)) - 0.5) * (5.0 + fx.p[2].y * 0.6);
            vec3 sum = vec3(0.0);
            for (int k = 0; k < 4; ++k) sum += textureLod(inputs[0], clamp(uv + (jump + vec2(k & 1, k >> 1) - 0.5) * px, 0.0, 1.0), 0.0).rgb;
            col = sum / 4.0;
        } else if (kind == 40) {                  // Sprayed Strokes: each line of pixels along the direction is shifted by its own random amount, so long ragged streaks appear
            const int dirIndex = int(fx.p[2].z + 0.5) & 3;
            const float ang = dirIndex == 0 ? 0.785 : dirIndex == 1 ? 0.0 : dirIndex == 2 ? -0.785 : 1.5708;
            const vec2 dir = vec2(cos(ang), -sin(ang)), nrm = vec2(-dir.y, dir.x);
            const float across = dot(pos, nrm), along = dot(pos, dir);
            const float reach = (fx.p[2].x + fx.p[2].y) * 2.0;
            const float off = (hash2(vec2(floor(across / 1.5), floor(along / (reach * 1.2 + 4.0))), 14.0) - 0.5) * 2.0 * reach;
            const float side = (hash2(floor(pos), 19.0) - 0.5) * fx.p[2].y * 0.3;
            col = textureLod(inputs[0], clamp(uv + (dir * off + nrm * side) * px, 0.0, 1.0), 0.0).rgb;
        } else if (kind == 25) {   // Angled / Sprayed Strokes: the picture smeared along a direction that follows the tone
            const float ang = lum > 0.5 ? 0.785 : -0.785;
            const vec2 dir = vec2(cos(ang), -sin(ang));
            const float len = fx.p[2].x * 0.5;
            vec3 sum = vec3(0.0);
            for (int i = 0; i < 8; ++i) {
                const float t = (float(i) / 7.0 - 0.5) * len;
                const float jitter = 0.0;
                sum += textureLod(inputs[0], clamp(uv + (dir * t + vec2(-dir.y, dir.x) * jitter) * px, 0.0, 1.0), 0.0).rgb;
            }
            col = sum / 8.0;
        } else if (kind == 26 || kind == 36) {    // Bas Relief / Plaster: a two-tone relief of the brightness
            const vec2 d = vec2(1.0, -1.0) * px * (1.0 + fx.p[2].y * 0.3);
            const float h = dot(textureLod(inputs[0], uv + d, 0.0).rgb - textureLod(inputs[0], uv - d, 0.0).rgb, lw);
            const float shade = clamp(0.5 + h * fx.p[2].x * (kind == 26 ? 1.0 : 0.8), 0.0, 1.0);
            col = kind == 26 ? vec3(shade) : mix(vec3(0.25, 0.22, 0.2), vec3(0.95, 0.9, 0.85), shade) * (0.6 + 0.4 * lum);
        } else if (kind == 27) {                  // Colored Pencil: hatched colour on paper, pencil outlines
            const float hatch = 0.5 + 0.5 * sin((pos.x + pos.y) * 3.14159 / max(fx.p[2].x * 0.6, 1.0));
            const float cover = clamp(0.55 + 0.45 * hatch * (0.5 + fx.p[2].y * 0.06), 0.0, 1.0);
            const vec3 paper = vec3(0.6 + fx.p[2].z * 0.004);
            col = mix(paper, own.rgb, cover) - sobelAt(uv, px * 2.0) * 0.5 * (0.4 + fx.p[2].y * 0.05);
        } else if (kind == 28) {                  // Conte Crayon: brown and cream on a canvas weave
            const float weave = 0.5 + 0.25 * sin(pos.x * 1.7) * sin(pos.y * 1.7) + 0.25 * (noise - 0.5);
            const float t = clamp((lum - 0.5) * 2.0 + (weave - 0.5) * fx.p[2].z * 0.3, -1.0, 1.0);
            col = t < 0.0 ? mix(vec3(0.5, 0.45, 0.4), vec3(0.2, 0.12, 0.08), -t) : mix(vec3(0.5, 0.45, 0.4), vec3(0.96, 0.92, 0.85), t);
        } else if (kind == 29) {                  // Diffuse Glow: a white glow around the brights, with grain
            vec3 glow = vec3(0.0);
            for (int k = 0; k < 12; ++k) {
                const float a = 6.2832 * float(k) / 12.0, rr = 6.0 + 8.0 * float(k % 3);
                glow += max(textureLod(inputs[0], clamp(uv + vec2(cos(a), sin(a)) * rr * px * 1.5, 0.0, 1.0), 0.0).rgb - 0.55, 0.0);
            }
            col = own.rgb + glow / 12.0 * fx.p[2].y * 0.35 + (noise - 0.5) * fx.p[2].x * 0.012;
        } else if (kind == 30) {                  // Glowing Edges: bright edges on black
            const float e = sobelAt(uv, px * max(fx.p[2].x, 1.0)) * fx.p[2].y * 0.35;
            col = normalize(own.rgb + 0.05) * (1.2 * clamp(e, 0.0, 1.0));
        } else if (kind == 31) {                  // Ink Outlines: ink edges over a light picture
            const float e = clamp(sobelAt(uv, px * 1.5) * (1.5 + fx.p[2].y * 0.12), 0.0, 1.0);
            col = mix(own.rgb * 0.9 + 0.1, vec3(0.04), e);
        } else if (kind == 32) {                  // Note Paper: embossed paper in two tones
            const float t = lum + (grain - 0.5) * fx.p[2].y * 0.04 + (noise - 0.5) * 0.1;
            const vec2 d = px * 1.5;
            const float h = dot(textureLod(inputs[0], uv + d, 0.0).rgb - textureLod(inputs[0], uv - d, 0.0).rgb, lw);
            col = (t > 0.5 - (fx.p[2].x - 25.0) * 0.004 ? vec3(0.93, 0.9, 0.84) : vec3(0.55, 0.5, 0.45)) * clamp(1.0 + h * fx.p[2].z * 0.6, 0.5, 1.4);
        } else if (kind == 34) {                  // Patchwork: square tiles in the picture's colour, lit bevel
            const float cell = max(fx.p[2].x, 4.0);
            const vec2 g = floor(pos / cell), f = fract(pos / cell);
            const vec3 c = textureLod(inputs[0], clamp((g + 0.5) * cell / size, 0.0, 1.0), 0.0).rgb;
            const float bev = (f.x < 0.15 || f.y > 0.85 ? 1.0 : 0.0) * 0.25 - (f.x > 0.85 || f.y < 0.15 ? 1.0 : 0.0) * 0.25;
            col = c * (1.0 + bev * fx.p[2].y * 0.15);
        } else if (kind == 35) {                  // Photocopy: thin grey edge lines on white paper
            col = vec3(1.0 - clamp(sobelAt(uv, px) * (0.7 + fx.p[2].y * 0.25), 0.0, 1.0));
        } else if (kind == 37) {                  // Plastic Wrap: broad soft highlights over the full colour
            const vec2 d = px * 4.0;
            const float h = dot(textureLod(inputs[0], uv + d, 0.0).rgb - textureLod(inputs[0], uv - d, 0.0).rgb, lw);
            col = own.rgb * 0.97 + pow(clamp(0.5 + h * fx.p[2].y * 0.9, 0.0, 1.0), 4.0) * fx.p[2].x * 0.045;
        } else if (kind == 38) {                  // Reticulation: black and white grain
            col = vec3(lum + (noise - 0.5) * (0.3 + fx.p[2].x * 0.03) > 0.5 ? 1.0 : 0.0);
        } else if (kind == 39) {                  // Sponge: blotchy dabs
            const vec2 jump = (vec2(hash2(floor(pos / 4.0), 3.0), hash2(floor(pos / 4.0), 15.0)) - 0.5) * (4.0 + fx.p[2].x * 2.0);
            col = floor(textureLod(inputs[0], clamp(uv + jump * px, 0.0, 1.0), 0.0).rgb * 8.0 + 0.5) / 8.0;
        } else if (kind == 45) {                  // Palette Knife: flat irregular patches of the average colour under them (a = size, b = detail, c = softness)
            const float cell = max(fx.p[2].x * 1.6, 6.0);
            const vec2 g = floor(pos / cell);
            float d1 = 1e9; vec2 c1 = vec2(0.0);
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                const vec2 id = g + vec2(i, j);
                const vec2 pt = (id + 0.1 + 0.8 * vec2(hash2(id, 3.0), hash2(id, 9.0))) * cell;
                const float d = length(pos - pt);
                if (d < d1) { d1 = d; c1 = pt; }
            }
            vec3 cellCol = textureLod(inputs[0], clamp(c1 / size, 0.0, 1.0), 0.0).rgb;
            const float rr = cell * 0.35;
            for (int k = 0; k < 6; ++k) { const float a = 1.0472 * float(k); cellCol += textureLod(inputs[0], clamp((c1 + vec2(cos(a), sin(a)) * rr) / size, 0.0, 1.0), 0.0).rgb; }
            cellCol /= 7.0;
            vec3 local = own.rgb;
            for (int k = 0; k < 6; ++k) { const float a = 1.0472 * float(k); local += textureLod(inputs[0], clamp(uv + vec2(cos(a), sin(a)) * cell * 0.3 * px, 0.0, 1.0), 0.0).rgb; }
            local /= 7.0;
            col = mix(local, cellCol, 0.55);      // smooth shading across patches, no visible borders
        } else if (kind == 41) {                  // Stained Glass: cells of one colour, dark lead borders, a little light
            const float cell = max(fx.p[2].x, 6.0);
            const vec2 g = floor(pos / cell);
            float d1 = 1e9, d2 = 1e9; vec2 c1 = vec2(0.0);
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                const vec2 id = g + vec2(i, j);
                const vec2 pt = (id + 0.15 + 0.7 * vec2(hash2(id, 3.0), hash2(id, 9.0))) * cell;
                const float d = length(pos - pt);
                if (d < d1) { d2 = d1; d1 = d; c1 = pt; } else if (d < d2) d2 = d;
            }
            const vec3 c = textureLod(inputs[0], clamp(c1 / size, 0.0, 1.0), 0.0).rgb;
            const float edge = (d2 - d1) * 0.5;
            const float lead = 1.0 - smoothstep(fx.p[2].y * 0.5 - 0.5, fx.p[2].y * 0.5 + 0.5, edge);
            col = mix(c * (1.0 + 0.12 * fx.p[2].z * (1.0 - d1 / cell)), vec3(0.03), lead);
        } else if (kind == 42) {                  // Torn Edges: pure black and white blobs with ragged borders
            float bl = lum;
            for (int k = 0; k < 8; ++k) { const float a = 0.785 * float(k); bl += dot(textureLod(inputs[0], clamp(uv + vec2(cos(a), sin(a)) * (2.0 + fx.p[2].y * 0.4) * px, 0.0, 1.0), 0.0).rgb, lw); }
            bl /= 9.0;
            const float ragged = (vnoise(pos / 2.0) - 0.5) * (0.05 + fx.p[2].z * 0.004);
            col = (bl + ragged > 0.5 + (25.0 - fx.p[2].x) * 0.006) ? fx.p[5].rgb : fx.p[4].rgb;
        } else if (kind == 43) {                  // Water Paper: fibrous soft blotches
            const float a = hash2(floor(pos / 8.0), 17.0) * 6.2832;
            vec3 sum = vec3(0.0);
            for (int i = 0; i < 6; ++i) sum += textureLod(inputs[0], clamp(uv + vec2(cos(a), sin(a)) * (float(i) - 2.5) * fx.p[2].x * 0.25 * px, 0.0, 1.0), 0.0).rgb;
            col = (sum / 6.0 - 0.5) * (0.6 + fx.p[2].z * 0.008) + 0.5 + (fx.p[2].y - 60.0) * 0.004;
        } else if (kind == 46) {                  // Rough Pastels: long ragged strokes over a canvas weave (a = stroke length, b = detail, c = relief, d = scaling %)
            const vec2 dir = normalize(vec2(1.0, -0.45)), nrm = vec2(-dir.y, dir.x);
            const float across = dot(pos, nrm), along = dot(pos, dir);
            const float reach = fx.p[2].x * 1.2 + 6.0;
            vec3 sum = vec3(0.0);
            for (int i = 0; i < 8; ++i) {
                const float t = (float(i) / 7.0 - 0.5) * reach * (0.6 + 0.8 * hash2(vec2(floor(across / 2.0), floor(along / (reach * 1.5))), 23.0));
                sum += textureLod(inputs[0], clamp(uv + dir * t * px, 0.0, 1.0), 0.0).rgb;
            }
            col = sum / 8.0;
            col *= 1.0 + texLit(int(fx.p[3].x + 0.5), pos / max(fx.p[3].z / 100.0, 0.25), fx.p[3].y) * fx.p[2].z * 0.05;
        } else {                                  // Texturizer: a lit burlap bump over the picture
            col = own.rgb * (1.0 + texLit(int(fx.p[3].x + 0.5), pos / max(fx.p[3].z / 100.0, 0.25), fx.p[3].y) * fx.p[2].y * 0.12);
        }
        oColor = vec4(mix(own.rgb, clamp(col, 0.0, 1.0), fx.p[3].w), own.a);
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
            else if (kindFinish >= 3) {                                                              // Paint Daubs / Palette Knife / Rough Pastels / Underpainting
                const float canvas = 0.5 + 0.25 * sin(pos.x * 1.7) * sin(pos.y * 1.7) + 0.25 * (hash2(floor(pos), 21.0) - 0.5);
                if (kindFinish == 4) col = mix(vec3(dot(col, lw)), col, 1.15);
                else if (kindFinish == 5) col = col * (0.85 + 0.3 * canvas);
                else if (kindFinish == 6) col = mix(col, vec3(1.0), 0.3) * (0.9 + 0.2 * canvas);
            }
            else col = floor(col * 12.0 + 0.5) / 12.0;                                              // Dry Brush
        } else if (kind == 21) {                 // Graphic Pen: diagonal ink lines on paper
            const int gdir = int(fx.p[2].y + 0.5) & 3;
            const vec2 gn = gdir == 0 ? vec2(-0.7071, 0.7071) : gdir == 1 ? vec2(0.0, 1.0) : gdir == 2 ? vec2(0.7071, 0.7071) : vec2(1.0, 0.0);
            const float line = abs(fract(dot(pos, gn) / max(fx.p[2].x * 0.5, 3.0)) - 0.5) * 2.0;
            const float ink = 1.0 - smoothstep(0.0, 0.25, line - (1.0 - lum) * 1.1 + 0.15);
            col = mix(fx.p[5].rgb, fx.p[4].rgb, ink);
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
            col = mix(fx.p[5].rgb, fx.p[4].rgb, clamp(ink, 0.0, 1.0));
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
    } else if (kind >= 49 && kind <= 54) {
        // last painterly effects, own models: p2 = (a, b, c, d), p3 = (texture type, light angle, scaling %, opacity), p4.rgb = background, p5.rgb = foreground
        const vec2 px = 1.0 / size, pos = gl_FragCoord.xy;
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        const vec3 lw = vec3(0.3, 0.59, 0.11);
        const float lum = dot(own.rgb, lw);
        vec3 col = own.rgb;
        if (kind == 49) {                 // Crosshatch: a = stroke length, b = sharpness, c = strength. Hatch lines in up to three directions, more where it is darker
            vec3 sum = own.rgb;
            for (int k = 1; k <= 4; ++k) sum += textureLod(inputs[0], clamp(uv + vec2(cos(float(k) * 1.5708 + 0.4), sin(float(k) * 1.5708 + 0.4)) * 2.0 * px, 0.0, 1.0), 0.0).rgb;
            const vec3 soft = sum / 5.0;
            const float sl = dot(soft, lw);
            const float spacing = 3.0 + 0.0 * fx.p[2].x;
            float ink = 0.0;
            for (int d = 0; d < 3; ++d) {
                const vec2 n = d == 0 ? vec2(0.7071, 0.7071) : d == 1 ? vec2(0.7071, -0.7071) : vec2(0.0, 1.0);
                const float threshold = d == 0 ? 0.8 : d == 1 ? 0.55 : 0.3;
                const float wob = (hash2(vec2(floor(dot(pos, vec2(-n.y, n.x)) / max(fx.p[2].x, 2.0)), floor(dot(pos, n) / spacing)), float(d) + 3.0) - 0.5) * 0.25;
                const float line = abs(fract(dot(pos, n) / spacing) - 0.5) * 2.0;
                const float width = clamp((threshold - sl) * 2.2 + wob, 0.0, 1.0);
                ink = max(ink, 1.0 - smoothstep(width - 0.15 / max(fx.p[2].y * 0.25 + 0.3, 0.3), width, line));
            }
            col = soft * (1.0 - ink * clamp(0.35 + fx.p[2].z * 0.25, 0.0, 1.0));
        } else if (kind == 50) {          // Cutout: a = number of levels, b = edge simplicity, c = edge fidelity. Flat colour regions like cut paper
            const int r = int(clamp(fx.p[2].y, 0.0, 6.0));
            vec3 sum = vec3(0.0); float cnt = 0.0;
            for (int j = -r; j <= r; j += 2) for (int i = -r; i <= r; i += 2) { sum += textureLod(inputs[0], clamp(uv + vec2(i, j) * px * 1.5, 0.0, 1.0), 0.0).rgb; cnt += 1.0; }
            const vec3 soft = mix(sum / cnt, own.rgb, clamp(fx.p[2].z * 0.2, 0.0, 0.8));
            const float levels = max(fx.p[2].x, 2.0);
            col = floor(soft * levels) / (levels - 1.0);
        } else if (kind == 51) {          // Glass: a = distortion, b = smoothness, texture controls in p3. The picture seen through a bumpy glass
            const float scale = max(fx.p[3].z / 100.0, 0.25);
            const int type = int(fx.p[3].x + 0.5);
            const vec2 q = pos / scale;
            vec2 grad;
            if (type == 0) {              // blocks: each tile bends the picture towards its own direction
                const vec2 cell = floor(q / 16.0), f = fract(q / 16.0) - 0.5;
                grad = vec2(hash2(cell, 3.0), hash2(cell, 8.0)) * 2.0 - 1.0 + f * 1.2;
            } else if (type == 1) {       // canvas
                grad = vec2(texH(2, q + vec2(1, 0)) - texH(2, q - vec2(1, 0)), texH(2, q + vec2(0, 1)) - texH(2, q - vec2(0, 1))) * 2.0;
            } else if (type == 2) {       // frosted: fine noise
                grad = vec2(hash2(floor(q * 0.7), 5.0), hash2(floor(q * 0.7), 6.0)) * 2.0 - 1.0;
            } else {                      // tiny lenses: a grid of round lenses
                const vec2 f = fract(q / 9.0) - 0.5;
                grad = f * 3.0;
            }
            const float soften = 1.0 / (1.0 + 0.25 * fx.p[2].y);
            col = textureLod(inputs[0], clamp(uv + grad * soften * fx.p[2].x * 1.6 * px, 0.0, 1.0), 0.0).rgb;
        } else if (kind == 52) {          // Grain: a = graininess, b = grain type, c = contrast
            const int gt = int(fx.p[2].y + 0.5);
            const float amount = fx.p[2].x * 0.012;
            float n = hash2(floor(pos), 5.0) - 0.5;
            float mid = 1.0 - abs(lum - 0.5) * 1.2;       // grain shows most in the mid tones
            if (gt == 1) n = (hash2(floor(pos), 5.0) + hash2(floor(pos + vec2(1, 0)), 5.0) + hash2(floor(pos + vec2(0, 1)), 5.0) + hash2(floor(pos + vec2(1, 1)), 5.0)) * 0.25 - 0.5;      // soft
            else if (gt == 2) n = hash2(floor(pos), 5.0) > 0.97 ? 1.0 : (hash2(floor(pos), 5.0) < 0.02 ? -1.0 : 0.0);      // sprinkles: sparse light and dark dots
            else if (gt == 3) n = vnoise(pos * 0.35) - 0.5;      // clumped
            else if (gt == 4) n = (hash2(floor(pos), 5.0) - 0.5) * 1.6;      // contrasty
            else if (gt == 5) n = hash2(floor(pos * 0.4), 5.0) - 0.5;      // enlarged
            else if (gt == 6) { n = hash2(floor(pos * 0.6), 5.0) > 1.0 - 0.25 * (1.0 - lum) - 0.04 ? -1.0 : 0.0; mid = 1.0; }      // stippled: dark dots, denser in the dark
            else if (gt == 7) n = hash2(vec2(floor(pos.y), 5.0), 7.0) * 0.6 + (hash2(floor(pos), 5.0) - 0.5) * 0.4 - 0.3;      // horizontal streaks
            else if (gt == 8) n = hash2(vec2(floor(pos.x), 5.0), 9.0) * 0.6 + (hash2(floor(pos), 5.0) - 0.5) * 0.4 - 0.3;      // vertical streaks
            else if (gt == 9) { n = hash2(floor(pos), 5.0) > 0.93 ? -1.0 : 0.0; mid = 1.0; }      // speckle: dark specks
            col = own.rgb + n * amount * mid * (gt == 2 || gt == 6 || gt == 9 ? 1.0 : 1.0);
            col = (col - 0.5) * (1.0 + (fx.p[2].z - 50.0) * 0.012) + 0.5;
        } else if (kind == 53) {          // Stamp: a = light/dark balance, b = smoothness. Two flat tones: the foreground colour on the bright side
            vec3 sum = own.rgb; float cnt = 1.0;
            const int r = int(clamp(fx.p[2].y, 0.0, 8.0));
            for (int j = -r; j <= r; j += 2) for (int i = -r; i <= r; i += 2) { sum += textureLod(inputs[0], clamp(uv + vec2(i, j) * px, 0.0, 1.0), 0.0).rgb; cnt += 1.0; }
            const float bl = dot(sum / cnt, lw);
            const float t = smoothstep(0.5 - (fx.p[2].x - 25.0) * 0.01 - 0.02, 0.5 - (fx.p[2].x - 25.0) * 0.01 + 0.02, bl);
            col = mix(fx.p[4].rgb, fx.p[5].rgb, t);
        } else {                          // Sumi-e: a = stroke width, b = stroke pressure, c = contrast. Soft black ink strokes on white paper
            const float w = max(fx.p[2].x * 0.35, 1.0);
            float bl = 0.0, wsum = 0.0;
            for (int k = 0; k < 12; ++k) {
                const float a = 2.39996 * float(k), rr = sqrt((float(k) + 0.5) / 12.0);
                bl += dot(textureLod(inputs[0], clamp(uv + vec2(cos(a), sin(a)) * rr * w * 2.0 * px, 0.0, 1.0), 0.0).rgb, lw); wsum += 1.0;
            }
            bl /= wsum;
            const float edge = sobelAt(uv, px * w);
            const float bleed = 0.85 + 0.3 * vnoise(pos / 3.0);
            float ink = (1.0 - bl) * (0.7 + 0.1 * fx.p[2].y) + edge * (0.8 + 0.3 * fx.p[2].y);
            ink = clamp((ink - 0.35) * (1.0 + fx.p[2].z * 0.12) + 0.35, 0.0, 1.0) * bleed;
            col = vec3(1.0 - clamp(ink, 0.0, 1.0) * 0.95);
        }
        oColor = vec4(mix(own.rgb, clamp(col, 0.0, 1.0), fx.p[3].w), own.a);
    } else if (kind == 47) {
        // Band Pass: p2 = (inner radius, outer radius, bias, scale): the picture times bias plus the band between two blurs
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        vec3 inner = own.rgb, outer = own.rgb;
        const vec2 px = 1.0 / size;
        for (int k = 0; k < 16; ++k) {
            const float a = 2.39996 * float(k), r = sqrt((float(k) + 0.5) / 16.0);
            inner += textureLod(inputs[0], clamp(uv + vec2(cos(a), sin(a)) * r * fx.p[2].x * px, 0.0, 1.0), 0.0).rgb;
            outer += textureLod(inputs[0], clamp(uv + vec2(cos(a), sin(a)) * r * fx.p[2].y * px, 0.0, 1.0), 0.0).rgb;
        }
        oColor = vec4(own.rgb * fx.p[2].z + (inner - outer) / 17.0 * fx.p[2].w, own.a);
    } else if (kind == 48) {
        // Video noise removal: a blur that keeps edges. p2.x = radius scale, p2.y = edge threshold
        const vec4 own = textureLod(inputs[0], uv, 0.0);
        const vec2 px = 1.0 / size;
        const float reach = max(fx.p[2].x, 0.0) * 2.0, sigma = max(1.0 - fx.p[2].y, 0.02) * 0.5 + 0.03;
        vec3 sum = own.rgb; float wsum = 1.0;
        for (int j = -2; j <= 2; ++j) for (int i = -2; i <= 2; ++i) {
            if (i == 0 && j == 0) continue;
            const vec3 c = textureLod(inputs[0], clamp(uv + vec2(i, j) * px * max(reach * 0.5, 1.0), 0.0, 1.0), 0.0).rgb;
            const float d = length(c - own.rgb), w = exp(-d * d / (2.0 * sigma * sigma));
            sum += c * w; wsum += w;
        }
        oColor = vec4(sum / wsum, own.a);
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
