#version 450
// One run of fused per-pixel FX Tree nodes (src/fx_graph.cpp, GpuProgramStep): a small program read from a buffer. p[0] = (width,
// height, where the program starts in vec4s, which register is written out). The program: (steps, inputs) first, then per step a head
// (kind, destination register, register A, register B) and the settings. Registers 0.. are the inputs, then one per step.
// The alpha is left alone (the picture's alpha carries the glass flag, see fx_half.frag).
#include "fx.glsl"
layout(std430, set = 1, binding = 9) readonly buffer Program { vec4 d[]; } prog;

const vec3 kLuma = vec3(0.3, 0.59, 0.11);

// One Color Correct set (src/fx_graph.cpp ApplyCcSet, same arithmetic): 12 vec4s at `at`.
float ccLevels(vec4 lv, float v) { return lv.z + (v - lv.x) / max(lv.y - lv.x, 1e-6) * (lv.w - lv.z); }
vec3 ccSet(int at, vec3 inC) {
    const vec4 m0 = prog.d[at], m1 = prog.d[at + 1], m2 = prog.d[at + 2], g = prog.d[at + 3], lc = prog.d[at + 4], cg = prog.d[at + 5], co = prog.d[at + 6], ct = prog.d[at + 7];
    const vec3 c = vec3(dot(inC, vec3(m0.x, m1.x, m2.x)), dot(inC, vec3(m0.y, m1.y, m2.y)), dot(inC, vec3(m0.z, m1.z, m2.z)));
    const float angle = radians(m0.w), ca = cos(angle), sa = sin(angle), k = (1.0 - ca) / 3.0, r3 = 0.57735027 * sa;
    const vec3 h = vec3(dot(c, vec3(ca + k, k - r3, k + r3)), dot(c, vec3(k + r3, ca + k, k - r3)), dot(c, vec3(k - r3, k + r3, ca + k)));
    const float l = dot(h, kLuma);
    vec3 v = (l + (h - l) * m1.w) * (1.0 + g.x) + m2.w;
    const vec3 gamma = vec3(lc.y, lc.z, lc.w);
    v = pow(max(v * cg.xyz + co.xyz, vec3(0.0)), 1.0 / max(gamma, vec3(1e-4)));
    v = (v - 0.5) * (1.0 + ct.xyz) + 0.5;
    v = pow(max(v * g.z + g.w, vec3(0.0)), vec3(1.0 / max(g.y, 1e-4)));
    v = (v - 0.5) * (1.0 + lc.x) + 0.5;
    v = vec3(ccLevels(prog.d[at + 8], v.x), ccLevels(prog.d[at + 9], v.y), ccLevels(prog.d[at + 10], v.z));
    return vec3(ccLevels(prog.d[at + 11], v.x), ccLevels(prog.d[at + 11], v.y), ccLevels(prog.d[at + 11], v.z));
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
        const int kind = int(h.x + 0.5), dst = int(h.y + 0.5), a = int(h.z + 0.5), b = int(h.w + 0.5);
        const vec4 A = r[a], B = r[b];
        vec4 o = A;
        int used = 1;
        if (kind == 1) { o.rgb = A.rgb * exp2(prog.d[at + 1].x); used = 2; }
        else if (kind == 2) { o.rgb = pow(max(A.rgb, vec3(0.0)), vec3(1.0 / max(prog.d[at + 1].x, 1e-4))); used = 2; }
        else if (kind == 3) { if (prog.d[at + 1].x != 0.0) o.rgb = vec3(1.0) - A.rgb; used = 2; }
        else if (kind == 4) { o.rgb = vec3(dot(A.rgb, prog.d[at + 1].xyz)); used = 2; }
        else if (kind == 5) {
            const vec4 p1 = prog.d[at + 1];
            const float a = p1.x * (p1.y != 0.0 ? (B.a > 1.5 ? B.a - 2.0 : B.a) : 1.0);
            o.rgb = (p1.y != 0.0 ? B.rgb : prog.d[at + 2].xyz) * a + A.rgb * (1.0 - a);
            used = 3;
        }
        else if (kind == 6) { const vec4 p1 = prog.d[at + 1]; o.rgb = A.rgb + (dot(A.rgb, kLuma) * p1.xyz - A.rgb) * p1.w; used = 2; }
        else if (kind == 7) {
            o.rgb = pow(max(A.rgb * prog.d[at + 2].xyz + prog.d[at + 3].xyz, vec3(0.0)), 1.0 / max(prog.d[at + 1].xyz, vec3(1e-4)));
            used = 4;
        }
        else if (kind == 8) {
            const int mask = int(prog.d[at + 1].x + 0.5);
            const float l = dot(A.rgb, kLuma);
            const float ws = 1.0 - smoothstep(0.0, 0.5, l), wh = smoothstep(0.5, 1.0, l), wm = max(1.0 - ws - wh, 0.0);
            vec3 acc = A.rgb;
            const int master = at + 2;
            int set = master + ((mask & 1) != 0 ? 12 : 0);
            int count = (mask & 1) != 0 ? 1 : 0;
            if ((mask & 2) != 0) { acc += ws * (ccSet(set, A.rgb) - A.rgb); set += 12; ++count; }
            if ((mask & 4) != 0) { acc += wm * (ccSet(set, A.rgb) - A.rgb); set += 12; ++count; }
            if ((mask & 8) != 0) { acc += wh * (ccSet(set, A.rgb) - A.rgb); set += 12; ++count; }
            o.rgb = (mask & 1) != 0 ? ccSet(master, acc) : acc;
            used = 2 + 12 * count;
        }
        r[dst] = o;
        at += used;
    }
    oColor = r[outReg];
}
