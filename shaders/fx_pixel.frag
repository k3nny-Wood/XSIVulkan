#version 450
// One run of fused per-pixel FX Tree nodes (src/fx_graph.cpp, GpuProgramStep): a small program read from a buffer. p[0] = (width,
// height, where the program starts in vec4s, which register is written out). The program: (steps, inputs) first, then per step a head
// (kind, destination register, register A, register B) and the settings. Registers 0.. are the inputs, then one per step.
// The alpha is left alone (the picture's alpha carries the coverage, see fx_half.frag).
// Curves are 64 samples of an input 0..1, 16 vec4s each, laid out after the settings in the order of the bits of a mask vec4.
#include "fx.glsl"
layout(std430, set = 1, binding = 9) readonly buffer Program { vec4 d[]; } prog;

const vec3 kLuma = vec3(0.3, 0.59, 0.11);

float curveAt(int at, float x) {
    const float f = clamp(x, 0.0, 1.0) * 63.0;
    const int i = min(int(f), 62), j = i + 1;
    const float a = prog.d[at + (i >> 2)][i & 3], b = prog.d[at + (j >> 2)][j & 3];
    return a + (b - a) * (f - float(i));
}
// where the curve of bit `bit` starts: after `first`, one block for each lower bit that is set in the mask
int curveStart(int first, int mask, int bit) { return first + 16 * bitCount(mask & ((1 << bit) - 1)); }

vec3 rgbToHsv(vec3 c) {
    const float mx = max(c.r, max(c.g, c.b)), mn = min(c.r, min(c.g, c.b)), d = mx - mn;
    float h = 0.0;
    if (d > 1e-6) {
        if (mx == c.r) h = mod((c.g - c.b) / d, 6.0);
        else if (mx == c.g) h = (c.b - c.r) / d + 2.0;
        else h = (c.r - c.g) / d + 4.0;
        h /= 6.0;
        if (h < 0.0) h += 1.0;
    }
    return vec3(h, mx > 1e-6 ? d / mx : 0.0, mx);
}
vec3 hsvToRgb(vec3 h) {
    const float hh = (h.x - floor(h.x)) * 6.0, f = hh - floor(hh), p = h.z * (1.0 - h.y), q = h.z * (1.0 - h.y * f), t = h.z * (1.0 - h.y * (1.0 - f));
    const int i = int(hh) % 6;
    if (i == 0) return vec3(h.z, t, p);
    if (i == 1) return vec3(q, h.z, p);
    if (i == 2) return vec3(p, h.z, t);
    if (i == 3) return vec3(p, q, h.z);
    if (i == 4) return vec3(t, p, h.z);
    return vec3(h.z, p, q);
}
// the luminance through a curve: the colour is scaled so that its luminance becomes the curve's value
vec3 lumaThrough(int curve, vec3 c) {
    const float l = dot(c, kLuma), l2 = curveAt(curve, l);
    return l > 1e-5 ? c * (l2 / l) : vec3(l2);
}

// One Color Correct set (src/fx_graph.cpp ApplyCcSet, same arithmetic): 12 vec4s at `at`, then a mask of its curves (R, G, B, L) and the curves.
float ccLevels(vec4 lv, float v) { return lv.z + (v - lv.x) / max(lv.y - lv.x, 1e-6) * (lv.w - lv.z); }
int ccSize(int at) { return 13 + 16 * bitCount(int(prog.d[at + 12].x + 0.5)); }
vec3 ccSet(int at, vec3 inC) {
    const vec4 m0 = prog.d[at], m1 = prog.d[at + 1], m2 = prog.d[at + 2], g = prog.d[at + 3], lc = prog.d[at + 4], cg = prog.d[at + 5], co = prog.d[at + 6], ct = prog.d[at + 7];
    const int curveMask = int(prog.d[at + 12].x + 0.5), first = at + 13;
    const vec3 c = vec3(dot(inC, vec3(m0.x, m1.x, m2.x)), dot(inC, vec3(m0.y, m1.y, m2.y)), dot(inC, vec3(m0.z, m1.z, m2.z)));
    const float angle = radians(m0.w), ca = cos(angle), sa = sin(angle), k = (1.0 - ca) / 3.0, r3 = 0.57735027 * sa;
    const vec3 h = vec3(dot(c, vec3(ca + k, k - r3, k + r3)), dot(c, vec3(k + r3, ca + k, k - r3)), dot(c, vec3(k - r3, k + r3, ca + k)));
    const float l = dot(h, kLuma);
    vec3 v = (l + (h - l) * m1.w) * (1.0 + g.x) + m2.w;
    const vec3 gamma = vec3(lc.y, lc.z, lc.w);
    v = pow(max(v * cg.xyz + co.xyz, vec3(0.0)), 1.0 / max(gamma, vec3(1e-4)));
    v = (v - 0.5) * (1.0 + ct.xyz) + 0.5;
    for (int i = 0; i < 3; ++i) if ((curveMask & (1 << i)) != 0) v[i] = curveAt(curveStart(first, curveMask, i), v[i]);
    v = pow(max(v * g.z + g.w, vec3(0.0)), vec3(1.0 / max(g.y, 1e-4)));
    v = (v - 0.5) * (1.0 + lc.x) + 0.5;
    if ((curveMask & 8) != 0) { const int s = curveStart(first, curveMask, 3); v = vec3(curveAt(s, v.x), curveAt(s, v.y), curveAt(s, v.z)); }
    v = vec3(ccLevels(prog.d[at + 8], v.x), ccLevels(prog.d[at + 9], v.y), ccLevels(prog.d[at + 10], v.z));
    return vec3(ccLevels(prog.d[at + 11], v.x), ccLevels(prog.d[at + 11], v.y), ccLevels(prog.d[at + 11], v.z));
}

// One light of a LensFlare, seen from pixel p (picture fractions, y up, d in picture heights): core, a ring and ghosts along the line through the
// centre, the glow and the star. A procedural stand-in for the preset picture.
vec3 flareLight(vec2 p, vec2 L, float asp, float scale, vec4 star, vec4 star2, vec4 glow) {
    const float aspect = fx.p[0].x / fx.p[0].y;
    const vec2 k = vec2(aspect * asp, 1.0);
    const vec2 d = (p - L) * k;
    const float r = length(d);
    float v = exp(-pow(r / (0.012 * scale), 2.0)) + 0.35 * exp(-pow(r / (0.05 * scale), 2.0));
    v += 0.25 * exp(-pow((r - 0.14 * scale) / (0.012 * scale), 2.0));
    for (int i = 1; i <= 3; ++i) {
        const vec2 g = L + (vec2(0.5) - L) * (0.8 + 0.6 * float(i));
        const float gr = length((p - g) * k), rad = (0.02 + 0.012 * float(i)) * scale;
        v += 0.18 / float(i) * (1.0 - smoothstep(rad * 0.7, rad, gr));
    }
    if (glow.z > 0.5) v += glow.x * exp(-pow(r / max(glow.y * 0.3, 1e-3), 1.0 + glow.w));
    if (star.x > 0.5) {
        const float a = atan(d.y, d.x) - star2.x, n = max(star.y, 1.0);
        const float ray = pow(abs(cos(0.5 * n * a)), 1.0 / max(star.w * 8.0, 0.05));
        v += star2.y * ray * exp(-r / max(star.z * 0.5, 1e-3)) * 0.6;
    }
    return vec3(v);
}

void main() {
    const vec2 uv = gl_FragCoord.xy / fx.p[0].xy;
    const int base = int(fx.p[0].z + 0.5);
    const vec4 head = prog.d[base];
    const int steps = int(head.x + 0.5), ins = int(head.y + 0.5), outReg = int(fx.p[0].w + 0.5);
    vec4 r[16];
    for (int i = 0; i < 16; ++i) r[i] = vec4(0.0);
    for (int i = 0; i < ins && i < 6; ++i) r[i] = textureLod(inputs[i], uv, 0.0);
    int at = base + 1;
    for (int s = 0; s < steps; ++s) {
        const vec4 h = prog.d[at];
        const int kindAll = int(h.x + 0.5), kindRaw = kindAll % 100000, kind = kindRaw % 100, matte = kindRaw / 100 - 1, alphaMatte = kindAll / 100000, dst = int(h.y + 0.5), a = int(h.z + 0.5), b = int(h.w + 0.5);
        const vec4 A = r[a], B = r[b];
        vec4 o = A;
        int used = 1;
        if (kind == 1) { o.rgb = A.rgb * exp2(prog.d[at + 1].x); used = 2; }
        else if (kind == 2) { o.rgb = pow(max(A.rgb, vec3(0.0)), vec3(1.0 / max(prog.d[at + 1].x, 1e-4))); used = 2; }
        else if (kind == 3) { if (prog.d[at + 1].x != 0.0) o.rgb = vec3(1.0) - A.rgb; used = 2; }
        else if (kind == 4) { o.rgb = vec3(dot(A.rgb, prog.d[at + 1].xyz)); used = 2; }
        else if (kind == 5) {      // Over / Composite: p1 = (opacity, FGType, matte register + 1); FGType 0 not pre-multiplied, 1 pre-multiplied, 2 on the backing colour (p2), 3 on black
            const vec4 p1 = prog.d[at + 1];
            const int fgType = int(p1.y + 0.5);
            const float cov = B.a > 1.5 ? B.a - 2.0 : B.a;
            float mk = p1.x;
            if (p1.z > 0.5) { const vec4 M = r[int(p1.z + 0.5) - 1]; mk *= clamp(dot(M.rgb, kLuma), 0.0, 1.0) * (M.a > 1.5 ? M.a - 2.0 : M.a); }     // the Matte port: its luminance
            vec3 fg = B.rgb;
            float a2 = mk * cov;
            if (fgType >= 2) { fg = B.rgb * cov + (fgType == 2 ? prog.d[at + 2].xyz : vec3(0.0)) * (1.0 - cov); a2 = mk; }
            o.rgb = (fgType == 1 ? fg * mk : fg * a2) + A.rgb * (1.0 - a2);
            used = 3;
        }
        else if (kind == 6) { const vec4 p1 = prog.d[at + 1]; o.rgb = A.rgb + (dot(A.rgb, kLuma) * p1.xyz - A.rgb) * p1.w; used = 2; }
        else if (kind == 7) {      // HSV Adjust: gamma, gain, offset, then the curves R, G, B, L, hue, saturation
            vec3 v = pow(max(A.rgb * prog.d[at + 2].xyz + prog.d[at + 3].xyz, vec3(0.0)), 1.0 / max(prog.d[at + 1].xyz, vec3(1e-4)));
            const int mask = int(prog.d[at + 4].x + 0.5), first = at + 5;
            for (int i = 0; i < 3; ++i) if ((mask & (1 << i)) != 0) v[i] = curveAt(curveStart(first, mask, i), v[i]);
            if ((mask & 8) != 0) v = lumaThrough(curveStart(first, mask, 3), v);
            if ((mask & 48) != 0) {
                vec3 hsv = rgbToHsv(v);
                if ((mask & 16) != 0) hsv.x = curveAt(curveStart(first, mask, 4), hsv.x);
                if ((mask & 32) != 0) hsv.y = curveAt(curveStart(first, mask, 5), hsv.y);
                v = hsvToRgb(hsv);
            }
            o.rgb = v;
            used = 5 + 16 * bitCount(mask);
        }
        else if (kind == 8) {
            const int mask = int(prog.d[at + 1].x + 0.5);
            const bool regions = prog.d[at + 1].y > 0.5;
            const float l = dot(A.rgb, kLuma);
            vec3 acc = A.rgb;
            int set = at + 2;
            const int master = set;
            int total = 2;
            if ((mask & 1) != 0) { const int size = ccSize(set); set += size; total += size; }
            float w[3];
            w[0] = 1.0 - smoothstep(0.0, 0.5, l); w[2] = smoothstep(0.5, 1.0, l); w[1] = max(1.0 - w[0] - w[2], 0.0);
            // the sets after the master, and where the region curves lie behind them
            int sets = set;
            for (int i = 1; i < 4; ++i) if ((mask & (1 << i)) != 0) sets += ccSize(sets);
            if (regions) for (int i = 0; i < 3; ++i) w[i] = curveAt(sets + 16 * i, l);
            for (int i = 1; i < 4; ++i) {
                if ((mask & (1 << i)) == 0) continue;
                acc += w[i - 1] * (ccSet(set, A.rgb) - A.rgb);
                const int size = ccSize(set);
                set += size; total += size;
            }
            if (regions) total += 48;
            o.rgb = (mask & 1) != 0 ? ccSet(master, acc) : acc;
            used = total;
        }
        else if (kind == 9) {      // RGB Adjust
            const int mask = int(prog.d[at + 1].x + 0.5);
            for (int i = 0; i < 3; ++i) if ((mask & (1 << i)) != 0) o.rgb[i] = curveAt(curveStart(at + 2, mask, i), A.rgb[i]);
            used = 2 + 16 * bitCount(mask);
        }
        else if (kind == 10) {     // Luma Adjust
            const int mask = int(prog.d[at + 1].x + 0.5);
            if ((mask & 1) != 0) o.rgb = lumaThrough(at + 2, A.rgb);
            used = 2 + 16 * bitCount(mask);
        }
        else if (kind == 11) {     // CMY Adjust: the complements go through the curves
            const int mask = int(prog.d[at + 1].x + 0.5);
            for (int i = 0; i < 3; ++i) if ((mask & (1 << i)) != 0) o.rgb[i] = 1.0 - curveAt(curveStart(at + 2, mask, i), 1.0 - A.rgb[i]);
            used = 2 + 16 * bitCount(mask);
        }
        else if (kind == 12) { const vec4 p1 = prog.d[at + 1]; o.rgb = A.rgb + (p1.xyz - A.rgb) * p1.w; used = 2; }
        else if (kind == 13) {     // LensFlare: added to the picture, light by light
            const vec4 p1 = prog.d[at + 1], p2 = prog.d[at + 2], p3 = prog.d[at + 3], p4 = prog.d[at + 4];
            const int lights = int(p4.z + 0.5);
            const vec2 pp = vec2(uv.x, 1.0 - uv.y);
            vec3 add = vec3(0.0);
            for (int i = 0; i < 3; ++i) {
                if ((lights & (1 << i)) == 0) continue;
                const vec4 lc = prog.d[at + 5 + 2 * i], lp = prog.d[at + 6 + 2 * i];
                add += lc.rgb * flareLight(pp, lp.xy, p1.z, p1.y, p2, vec4(p3.x, p3.y, 0.0, 0.0), vec4(p4.x, p3.w, 1.0, p4.y) * vec4(1.0, 1.0, p3.z, 1.0));
            }
            o.rgb = A.rgb + add * p1.x;
            used = 11;
        }
        else if (kind == 14) { o = mix(A, B, prog.d[at + 1].x); used = 2; }
        else if (kind == 15) {     // Wipe: the edge runs from the far side of the picture to the near one along the angle
            const vec4 p1 = prog.d[at + 1];
            const vec2 dir = normalize(vec2(p1.z, p1.w) + vec2(1e-6)), q = (vec2(uv.x, 1.0 - uv.y) - 0.5) * vec2(fx.p[0].x / fx.p[0].y, 1.0);
            const float hw = 0.5 * (abs(dir.x) * fx.p[0].x / fx.p[0].y + abs(dir.y)), pos = dot(q, dir) + hw;     // 0..2*hw across the picture
            const float edge = p1.x * (2.0 * hw + 2.0 * p1.y) - p1.y, soft = max(p1.y, 1e-4);
            o = mix(B, A, smoothstep(edge - soft, edge + soft, pos));
            used = 2;
        }
        else if (kind == 16) {     // SwapComponent: the source channel of each output channel (alpha too, so a matte can be swapped in)
            const vec4 p1 = prog.d[at + 1];
            o = vec4(A[int(p1.x + 0.5)], A[int(p1.y + 0.5)], A[int(p1.z + 0.5)], A[int(p1.w + 0.5)]);
            used = 2;
        }
        else if (kind == 17 || kind == 18) {     // Log2Lin / Lin2Log: Cineon codes and the display gamma
            const vec4 p1 = prog.d[at + 1];
            const float off = prog.d[at + 2].x, film = max(p1.y, 1e-3), g = max(p1.x, 1e-3);
            if (kind == 17) {
                const vec3 lin = (pow(vec3(10.0), (1023.0 * A.rgb - p1.w) * 0.002 / film) - off) / (1.0 - off);
                o.rgb = pow(max(lin, vec3(0.0)), vec3(1.0 / g));
            } else {
                const vec3 lin = pow(max(A.rgb, vec3(0.0)), vec3(g));
                o.rgb = (p1.w + log(max(lin * (1.0 - off) + off, vec3(1e-6))) / log(10.0) * film / 0.002) / 1023.0;
            }
            used = 3;
        }
        else if (kind == 19) {     // Luma / Chroma / Color / Hue Extract: the alpha is the graph of the luminance, the chroma, the likeness to a colour or to its hue
            const vec4 p1 = prog.d[at + 1], p2 = prog.d[at + 2];
            const int mode = int(p1.x + 0.5);
            float x;
            if (mode == 0) x = dot(A.rgb, kLuma);
            else if (mode == 1) x = max(A.r, max(A.g, A.b)) - min(A.r, min(A.g, A.b));
            else if (mode == 2) x = 1.0 - length(A.rgb - p2.xyz) / 1.7320508;
            else { const float hd = abs(rgbToHsv(A.rgb).x - rgbToHsv(p2.xyz).x); x = 1.0 - 2.0 * min(hd, 1.0 - hd); }
            const float al = clamp(p1.z > 0.5 ? curveAt(at + 3, x) : x, 0.0, 1.0);
            o = vec4(p1.y > 0.5 ? A.rgb * al : A.rgb, al);
            used = 3 + (p1.z > 0.5 ? 16 : 0);
        }
        else if (kind == 20) {     // Cutout: the picture with the matte's luminance as its alpha
            const float m = clamp(dot(B.rgb, kLuma), 0.0, 1.0) * (B.a > 1.5 ? B.a - 2.0 : B.a);
            o = vec4(prog.d[at + 1].x > 0.5 ? A.rgb * m : A.rgb, m);
            used = 2;
        }
        else if (kind == 21) {     // PreMultiply (0) / un-premultiply (1) by the alpha
            const float al = A.a > 1.5 ? A.a - 2.0 : A.a;
            o.rgb = prog.d[at + 1].x > 0.5 ? (al > 1e-4 ? A.rgb / al : A.rgb) : A.rgb * al;
            used = 2;
        }
        else if (kind == 22) {     // MathComposite: A background, B foreground; op 0 add, 1 sub, 2 multiply, 3 screen, 4 xor, 5 min, 6 max, 7 difference
            const int op = int(prog.d[at + 1].x + 0.5);
            vec3 m;
            if (op == 0) m = A.rgb + B.rgb;
            else if (op == 1) m = A.rgb - B.rgb;
            else if (op == 2) m = A.rgb * B.rgb;
            else if (op == 3) m = A.rgb + B.rgb - A.rgb * B.rgb;
            else if (op == 4) m = A.rgb + B.rgb - 2.0 * A.rgb * B.rgb;
            else if (op == 5) m = min(A.rgb, B.rgb);
            else if (op == 6) m = max(A.rgb, B.rgb);
            else m = abs(A.rgb - B.rgb);
            o.rgb = mix(A.rgb, m, prog.d[at + 1].y);
            used = 2;
        }
        else if (kind == 23 || kind == 24) {     // DifferenceExtract / CompExtract: the alpha is a graph of the difference of two pictures, or of one colour component
            const vec4 p1 = prog.d[at + 1];
            const int mode = int(p1.x + 0.5);
            float x;
            if (kind == 23) {
                const vec3 d = abs(A.rgb - B.rgb);
                const vec3 ha = rgbToHsv(A.rgb), hb = rgbToHsv(B.rgb);
                if (mode == 0) x = length(d) / 1.7320508;
                else if (mode == 1) x = d.r; else if (mode == 2) x = d.g; else if (mode == 3) x = d.b;
                else if (mode == 4) x = length(vec3(min(abs(ha.x - hb.x), 1.0 - abs(ha.x - hb.x)) * 2.0, abs(ha.y - hb.y), abs(ha.z - hb.z))) / 1.7320508;
                else if (mode == 5) x = min(abs(ha.x - hb.x), 1.0 - abs(ha.x - hb.x)) * 2.0;
                else if (mode == 6) x = abs(ha.y - hb.y); else x = abs(ha.z - hb.z);
                x *= p1.w;
            } else {
                x = mode == 0 ? A.r : mode == 1 ? A.g : mode == 2 ? A.b : mode == 3 ? 1.0 - A.r : mode == 4 ? 1.0 - A.g : 1.0 - A.b;
            }
            const float al = clamp(p1.z > 0.5 ? curveAt(at + 3, x) : x, 0.0, 1.0);
            o = vec4(p1.y > 0.5 ? A.rgb * al : A.rgb, al);
            used = 3 + (p1.z > 0.5 ? 16 : 0);
        }
        else if (kind == 25) {     // ColorPaste: the colour pasted through the matte (brightness x coverage), scaled by opacity
            const float m = clamp(dot(B.rgb, kLuma), 0.0, 1.0) * (B.a > 1.5 ? B.a - 2.0 : B.a) * prog.d[at + 1].w;
            o.rgb = mix(A.rgb, prog.d[at + 1].xyz, clamp(m, 0.0, 1.0));
            used = 2;
        }
        else if (kind == 26) {     // Noise / NewGrain: grain per colour in blocks (p1 = type, strengths; p2 = block sizes)
            const vec4 p1 = prog.d[at + 1], p2 = prog.d[at + 2];
            const vec2 pp = gl_FragCoord.xy;
            vec3 g;
            for (int c = 0; c < 3; ++c) {
                const vec2 blk = floor(pp / max(p2[c], 1.0)) + float(c) * 13.7;
                const float h1 = fract(sin(dot(blk, vec2(127.1, 311.7))) * 43758.5453), h2 = fract(sin(dot(blk, vec2(269.5, 183.3))) * 24634.6345);
                g[c] = (h1 + h2 - 1.0) * 2.0 * p1[c + 1];
            }
            o.rgb = p1.x > 0.5 ? A.rgb * (1.0 + g) : A.rgb + g;
            used = 3;
        }
        else if (kind == 27) {     // FlareRing: a ring of light about the centre, jittered by the seed (radius and width are fractions of the picture's height)
            const vec4 p1 = prog.d[at + 1], p2 = prog.d[at + 2];
            const vec2 q = (vec2(uv.x, 1.0 - uv.y) - p2.xy) * vec2(fx.p[0].x / fx.p[0].y, 1.0);
            const float ang = atan(q.y, q.x), jit = (fract(sin(floor((ang + 3.14159) * 24.0) * 12.9898 + p2.w) * 43758.5453) - 0.5) * p2.z * 0.3;
            const float ring = exp(-pow((length(q) - p1.y - jit) / max(p1.z * 0.5, 1e-3), 2.0)) * p1.x;
            o.rgb = p1.w > 0.5 ? A.rgb + ring - A.rgb * ring : A.rgb + ring;
            used = 3;
        }
        else if (kind == 28) {     // Grad: a colour ramp (up to 16 stops sorted by position) along a line, about a point, around a point or as flame. p1 = (stops, cubic, type, repeat + 2 * pixel type), p2 = (start, end) in pixels, p3 = (amount, octaves, size), p4 = (spacing x, y, offset x, y)
            const vec4 p1 = prog.d[at + 1], p2 = prog.d[at + 2], p3 = prog.d[at + 3], p4 = prog.d[at + 4];
            const int cnt = int(p1.x + 0.5), gtype = int(p1.z + 0.5), flags = int(p1.w + 0.5);
            const vec2 q = vec2(uv.x, 1.0 - uv.y) * fx.p[0].xy, rel = q - p2.xy, d = p2.zw - p2.xy;
            const float len2 = max(dot(d, d), 1e-6);
            float t;
            if (gtype == 0) t = dot(rel, d) / len2;
            else if (gtype == 1) t = length(rel) / sqrt(len2);
            else if (gtype == 2) t = fract((atan(rel.y, rel.x) - atan(d.y, d.x)) / 6.2831853);
            else {                                  // flame: the ramp along the line, torn by noise that grows with the amount
                float n = 0.0, amp = 0.5;
                vec2 np = (q - p4.zw) / max(p4.xy * 40.0, vec2(1.0));
                for (int o2 = 0; o2 < 4; ++o2) { if (o2 >= int(p3.y + 0.5)) break; const vec2 ip = floor(np), fp = fract(np), w = fp * fp * (3.0 - 2.0 * fp); n += amp * mix(mix(fract(sin(dot(ip, vec2(12.9898, 78.233))) * 43758.5453), fract(sin(dot(ip + vec2(1, 0), vec2(12.9898, 78.233))) * 43758.5453), w.x), mix(fract(sin(dot(ip + vec2(0, 1), vec2(12.9898, 78.233))) * 43758.5453), fract(sin(dot(ip + vec2(1, 1), vec2(12.9898, 78.233))) * 43758.5453), w.x), w.y); np *= 2.0; amp *= 0.5; }
                t = dot(rel, d) / len2 + (n - 0.5) * 2.0 * p3.x;
            }
            t = (flags & 1) != 0 ? fract(t) : clamp(t, 0.0, 1.0);
            vec4 col = prog.d[at + 5];
            const float firstPos = prog.d[at + 21].x;
            if (t > firstPos) {
                col = prog.d[at + 5 + cnt - 1];
                for (int i = 0; i < 15; ++i) {
                    if (i + 1 >= cnt) break;
                    const float pa = prog.d[at + 21 + (i >> 2)][i & 3], pb = prog.d[at + 21 + ((i + 1) >> 2)][(i + 1) & 3];
                    if (t <= pb) { float f = clamp((t - pa) / max(pb - pa, 1e-6), 0.0, 1.0); if (p1.y > 0.5) f = f * f * (3.0 - 2.0 * f); col = mix(prog.d[at + 5 + i], prog.d[at + 5 + i + 1], f); break; }
                }
            }
            const int ptype = flags >> 1;
            o = ptype == 0 ? vec4(col.rgb, 1.0) : ptype == 1 ? vec4(col.rgb * col.a, col.a) : col;
            used = 25;
        }
        else if (kind == 29) {     // Convolution: an 11 x 11 matrix (row 0 at the top), p1 = (size, scale)
            const vec4 p1 = prog.d[at + 1];
            const int hw = int(p1.x + 0.5) / 2;
            vec4 sum = vec4(0.0);
            for (int j = -5; j <= 5; ++j) for (int i = -5; i <= 5; ++i) {
                if (abs(i) > hw || abs(j) > hw) continue;
                const int idx = (j + 5) * 11 + (i + 5);
                sum += prog.d[at + 2 + (idx >> 2)][idx & 3] * textureLod(inputs[0], clamp(uv + vec2(i, j) / fx.p[0].xy, 0.0, 1.0), 0.0);
            }
            o = vec4(max(sum.rgb * p1.y, vec3(0.0)), A.a);
            used = 33;
        }
        if (matte >= 0) {      // Obey Matte: the matte picture's luminance * coverage, or its alpha when an extract made it; where the picture is empty (outside its image) nothing is masked
            const vec4 M = r[matte];
            const float cov = M.a > 1.5 ? M.a - 2.0 : M.a;
            const float mv = alphaMatte != 0 ? clamp(cov, 0.0, 1.0) : (M.a <= 0.0001 ? 1.0 : clamp(dot(M.rgb, kLuma), 0.0, 1.0) * cov);
            o.rgb = mix(A.rgb, o.rgb, mv);
        }
        r[dst] = o;
        at += used;
    }
    oColor = r[outReg];
}
