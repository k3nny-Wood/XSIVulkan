#include "fx_graph.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <cstdlib>
#include <cstring>
#include <set>

namespace fx {

int Graph::Add(const std::string& type, std::vector<int> inputs, std::map<std::string, float> params) {
    Node n;
    n.type = type;
    n.inputs = std::move(inputs);
    n.params = std::move(params);
    nodes.push_back(std::move(n));
    return int(nodes.size()) - 1;
}

// ---- the operators known so far (the first set of docs/PLAN_FXTREE.md; the FX Tree's own parameter names) ----------------------
// Pixels are linear RGBA, straight (not premultiplied) for now: parity with the real operators is step 3's job.

static void EvalExposure(const float* const* in, const Node& n, float* out) {
    const float k = std::exp2(n.Get("stops", 0.0f));
    out[0] = in[0][0] * k; out[1] = in[0][1] * k; out[2] = in[0][2] * k; out[3] = in[0][3];
}

static void EvalGamma(const float* const* in, const Node& n, float* out) {
    const float e = 1.0f / (std::max)(n.Get("gamma", 1.0f), 1e-4f);
    for (int c = 0; c < 3; ++c) out[c] = std::pow((std::max)(in[0][c], 0.0f), e);
    out[3] = in[0][3];
}

static void EvalInvert(const float* const* in, const Node& n, float* out) {
    const bool rgb = n.Get("InvertRGB", 1.0f) != 0.0f, alpha = n.Get("InvertAlpha", 1.0f) != 0.0f;
    for (int c = 0; c < 3; ++c) out[c] = rgb ? 1.0f - in[0][c] : in[0][c];
    out[3] = alpha ? 1.0f - in[0][3] : in[0][3];
}

static void EvalGrayscale(const float* const* in, const Node& n, float* out) {
    const float g = in[0][0] * n.Get("RWeight", 0.3f) + in[0][1] * n.Get("GWeight", 0.59f) + in[0][2] * n.Get("BWeight", 0.11f);
    out[0] = out[1] = out[2] = g;
    out[3] = in[0][3];
}

// Background, Foreground: the foreground over the background, scaled by Opacity. The picture's alpha is its coverage (the viewport
// adds 2 to it for colours that are shown as they are, see fx_half.frag); FGType 0 takes the constant colour R, G, B, fully covering,
// instead of the foreground picture. The alpha of the background stays (the effects after the tree read it as coverage).
static float Cover(float a) { return a > 1.5f ? a - 2.0f : a; }
static void EvalOver(const float* const* in, const Node& n, float* out) {
    const float k = n.Get("Opacity", 1.0f);
    const int type = int(n.Get("FGType", 1.0f) + 0.5f);      // 0 not pre-multiplied, 1 pre-multiplied, 2 on the backing colour R G B, 3 on black (auto)
    const float cov = Cover(in[1][3]);
    float fg[3] = {in[1][0], in[1][1], in[1][2]};
    float a = k * cov;
    if (type >= 2) {
        const float back[3] = {type == 2 ? n.Get("R", 0.0f) : 0.0f, type == 2 ? n.Get("G", 0.0f) : 0.0f, type == 2 ? n.Get("B", 0.0f) : 0.0f};
        for (int c = 0; c < 3; ++c) fg[c] = in[1][c] * cov + back[c] * (1.0f - cov);
        a = k;
    }
    for (int c = 0; c < 3; ++c) out[c] = (type == 1 ? fg[c] * k : fg[c] * a) + in[0][c] * (1.0f - a);
    out[3] = in[0][3];
}

// The settings of the colour operators below follow Softimage's parameter names; the arithmetic is a model of what they do (the
// FX Tree cannot be asked for a single frame, so there is no reference to compare with): see docs/PLAN_FXTREE.md section 11.
static const float kLuma[3] = {0.3f, 0.59f, 0.11f};
static float Luma(const float* c) { return c[0] * kLuma[0] + c[1] * kLuma[1] + c[2] * kLuma[2]; }

// Tint, mode 0: the picture's luminance in the tint colour, mixed with the picture by MixLevel.
static void EvalTint(const float* const* in, const Node& n, float* out) {
    const float tint[3] = {n.Get("R", 1.0f), n.Get("G", 0.0f), n.Get("B", 0.0f)}, mix = n.Get("MixLevel", 1.0f), l = Luma(in[0]);
    for (int c = 0; c < 3; ++c) out[c] = in[0][c] + (l * tint[c] - in[0][c]) * mix;
    out[3] = in[0][3];
}
// FadeColor: the picture towards the colour (R, G, B) by FadeLevel (FadeUpDown is not read: a model).
static void EvalFadeColor(const float* const* in, const Node& n, float* out) {
    const float col[3] = {n.Get("R", 0.0f), n.Get("G", 0.0f), n.Get("B", 0.0f)}, k = n.Get("FadeUpDown", 0.0f) != 0.0f ? 1.0f - n.Get("FadeLevel", 0.0f) : n.Get("FadeLevel", 0.0f);
    for (int c = 0; c < 3; ++c) out[c] = in[0][c] + (col[c] - in[0][c]) * k;
    out[3] = in[0][3];
}
// LensFlare is drawn on the GPU only (it needs the pixel's place); the reference evaluator passes the picture through.
static void EvalFlarePass(const float* const* in, const Node&, float* out) { for (int c = 0; c < 4; ++c) out[c] = in[0][c]; }
// Dissolve: input 1 into input 2 by DissolveLevel (0..1, or percent when above 1). Wipe: drawn on the GPU only (needs the pixel's place).
static float Level(float v) { return v > 1.0f ? v / 100.0f : v; }
static void EvalDissolve(const float* const* in, const Node& n, float* out) {
    float k = (std::min)((std::max)(Level(n.Get("DissolveLevel", 0.0f)), 0.0f), 1.0f);
    if (n.Get("DissolveInOut", 0.0f) != 0.0f) k = 1.0f - k;      // 0 in, 1 out (the level runs the other way: a model)
    for (int c = 0; c < 4; ++c) out[c] = in[0][c] + (in[1][c] - in[0][c]) * k;
}
// MathComposite (MathComposite_IllFx.spdl): A = background, B = foreground; MathOp 0 Add, 1 Sub, 2 Multiply, 3 Screen, 4 Xor (A+B-2AB), 5 Min, 6 Max,
// 7 Difference; MixLevel mixes the result with the background. The alpha of the background stays.
static float MathOp(int op, float a, float b) {
    switch (op) {
        case 0: return a + b;
        case 1: return a - b;
        case 2: return a * b;
        case 3: return a + b - a * b;
        case 4: return a + b - 2.0f * a * b;
        case 5: return (std::min)(a, b);
        case 6: return (std::max)(a, b);
        default: return std::fabs(a - b);
    }
}
static void EvalMathComposite(const float* const* in, const Node& n, float* out) {
    const int op = int(n.Get("MathOp", 3.0f) + 0.5f);
    const float mix = n.Get("MixLevel", 1.0f);
    for (int c = 0; c < 3; ++c) out[c] = in[0][c] + (MathOp(op, in[0][c], in[1][c]) - in[0][c]) * mix;
    out[3] = in[0][3];
}
// SwapComponent: each output channel is the source channel named by its setting (1 red, 2 green, 4 blue, 8 alpha; the defaults keep the picture).
static int ChannelOf(float flag) { const int f = int(flag + 0.5f); return f >= 8 ? 3 : f >= 4 ? 2 : f >= 2 ? 1 : 0; }
static void EvalSwap(const float* const* in, const Node& n, float* out) {
    const char* names[4] = {"Red", "Green", "Blue", "Alpha"};
    const float def[4] = {1, 2, 4, 8};
    float v[4];
    for (int c = 0; c < 4; ++c) v[c] = in[0][ChannelOf(n.Get(names[c], def[c]))];
    for (int c = 0; c < 4; ++c) out[c] = v[c];
}
// Log2Lin / Lin2Log: the Cineon curve (10 bit codes, reference black and white, film gamma), then the display gamma. A model of the real operators.
static float CineonOffset(const Node& n) { return std::pow(10.0f, (n.Get("refblack", 95.0f) - n.Get("refwhite", 685.0f)) * 0.002f / (std::max)(n.Get("FilmGamma", 0.6f), 1e-3f)); }
static void EvalLog2Lin(const float* const* in, const Node& n, float* out) {
    const float off = CineonOffset(n), film = (std::max)(n.Get("FilmGamma", 0.6f), 1e-3f), g = (std::max)(n.Get("Gamma", 1.7f), 1e-3f);
    for (int c = 0; c < 3; ++c) {
        const float lin = (std::pow(10.0f, (1023.0f * in[0][c] - n.Get("refwhite", 685.0f)) * 0.002f / film) - off) / (1.0f - off);
        out[c] = std::pow((std::max)(lin, 0.0f), 1.0f / g);
    }
    out[3] = in[0][3];
}
static void EvalLin2Log(const float* const* in, const Node& n, float* out) {
    const float off = CineonOffset(n), film = (std::max)(n.Get("FilmGamma", 0.6f), 1e-3f), g = (std::max)(n.Get("Gamma", 1.7f), 1e-3f);
    for (int c = 0; c < 3; ++c) {
        const float lin = std::pow((std::max)(in[0][c], 0.0f), g);
        out[c] = (n.Get("refwhite", 685.0f) + std::log10((std::max)(lin * (1.0f - off) + off, 1e-6f)) * film / 0.002f) / 1023.0f;
    }
    out[3] = in[0][3];
}
// Extract operators make a matte (the alpha) from the picture, Cutout applies a matte, PreMultiply multiplies by the alpha. GPU only (CPU: pass through).
static void EvalPass(const float* const* in, const Node&, float* out) { for (int c = 0; c < 4; ++c) out[c] = in[0][c]; }
static bool TintSupported(const Node& n) { return n.Get("TintMode", 0.0f) == 0.0f; }

// ---- curves --------------------------------------------------------------------------------------------------------------------------
// An FCurve parameter arrives as 64 samples of its input 0..1 (fx_tree.cpp); one that is still the default straight line is not stored.
static const std::vector<float>* CurveOf(const Node& n, const std::string& name) {
    auto i = n.curves.find(name);
    return i == n.curves.end() ? nullptr : &i->second;
}
static float CurveAt(const std::vector<float>& c, float x) {
    const float f = (std::min)((std::max)(x, 0.0f), 1.0f) * 63.0f;
    const int i = (std::min)(int(f), 62);
    return c[i] + (c[i + 1] - c[i]) * (f - float(i));
}
static void RgbToHsv(const float* c, float* h) {
    const float mx = (std::max)(c[0], (std::max)(c[1], c[2])), mn = (std::min)(c[0], (std::min)(c[1], c[2])), d = mx - mn;
    float hue = 0.0f;
    if (d > 1e-6f) {
        if (mx == c[0]) hue = std::fmod((c[1] - c[2]) / d, 6.0f);
        else if (mx == c[1]) hue = (c[2] - c[0]) / d + 2.0f;
        else hue = (c[0] - c[1]) / d + 4.0f;
        hue /= 6.0f;
        if (hue < 0.0f) hue += 1.0f;
    }
    h[0] = hue; h[1] = mx > 1e-6f ? d / mx : 0.0f; h[2] = mx;
}
static void HsvToRgb(const float* h, float* c) {
    const float hh = (h[0] - std::floor(h[0])) * 6.0f, f = hh - std::floor(hh), p = h[2] * (1.0f - h[1]), q = h[2] * (1.0f - h[1] * f), t = h[2] * (1.0f - h[1] * (1.0f - f));
    switch (int(hh) % 6) {
        case 0: c[0] = h[2]; c[1] = t; c[2] = p; break;
        case 1: c[0] = q; c[1] = h[2]; c[2] = p; break;
        case 2: c[0] = p; c[1] = h[2]; c[2] = t; break;
        case 3: c[0] = p; c[1] = q; c[2] = h[2]; break;
        case 4: c[0] = t; c[1] = p; c[2] = h[2]; break;
        default: c[0] = h[2]; c[1] = p; c[2] = q; break;
    }
}
// luminance through a curve: the colour is scaled so its luminance becomes curve(luminance)
static void LumaThrough(const std::vector<float>& curve, float* c) {
    const float l = Luma(c), l2 = CurveAt(curve, l);
    if (l > 1e-5f) { const float k = l2 / l; for (int i = 0; i < 3; ++i) c[i] *= k; }
    else for (int i = 0; i < 3; ++i) c[i] = l2;
}

// HSV Adjust: per channel c * gain + offset, then the gamma; the red / green / blue and luminance graphs; the hue and saturation graphs
// (hue -> hue, saturation -> saturation). Its graphs that are indexed by hue or luminance (Suppress, HR.., LR..) are not applied.
static const char* const kHsvCurves[4] = {"RGraph", "GGraph", "BGraph", "LGraph"};
static void EvalHsvAdjust(const float* const* in, const Node& n, float* out) {
    static const char* const gam[3] = {"RGamma", "GGamma", "BGamma"}, *const gai[3] = {"RGain", "GGain", "BGain"}, *const off[3] = {"ROffset", "GOffset", "BOffset"};
    for (int c = 0; c < 3; ++c) {
        const float v = in[0][c] * n.Get(gai[c], 1.0f) + n.Get(off[c], 0.0f);
        out[c] = std::pow((std::max)(v, 0.0f), 1.0f / (std::max)(n.Get(gam[c], 1.0f), 1e-4f));
        if (const std::vector<float>* k = CurveOf(n, kHsvCurves[c])) out[c] = CurveAt(*k, out[c]);
    }
    if (const std::vector<float>* k = CurveOf(n, kHsvCurves[3])) LumaThrough(*k, out);
    const std::vector<float>* hue = CurveOf(n, "HueGraph");
    const std::vector<float>* sat = CurveOf(n, "SaturationGraph");
    if (hue || sat) {
        float h[3];
        RgbToHsv(out, h);
        if (hue) h[0] = CurveAt(*hue, h[0]);
        if (sat) h[1] = CurveAt(*sat, h[1]);
        HsvToRgb(h, out);
    }
    out[3] = in[0][3];
}

// RGB Adjust: each channel through its graph. Luma Adjust: the luminance through its graph. CMY Adjust: the complement of each channel
// (cyan = 1 - red) through its graph. (A model: Luma Adjust's Mode is not read.)
static void EvalRgbAdjust(const float* const* in, const Node& n, float* out) {
    static const char* const names[3] = {"RedGraph", "GreenGraph", "BlueGraph"};
    for (int c = 0; c < 3; ++c) { const std::vector<float>* k = CurveOf(n, names[c]); out[c] = k ? CurveAt(*k, in[0][c]) : in[0][c]; }
    out[3] = in[0][3];
}
static void EvalLumaAdjust(const float* const* in, const Node& n, float* out) {
    for (int c = 0; c < 4; ++c) out[c] = in[0][c];
    if (const std::vector<float>* k = CurveOf(n, "LumaGraph")) LumaThrough(*k, out);
}
static void EvalCmyAdjust(const float* const* in, const Node& n, float* out) {
    static const char* const names[3] = {"CyanGraph", "MagentaGraph", "YellowGraph"};
    for (int c = 0; c < 3; ++c) { const std::vector<float>* k = CurveOf(n, names[c]); out[c] = k ? 1.0f - CurveAt(*k, 1.0f - in[0][c]) : in[0][c]; }
    out[3] = in[0][3];
}

// ---- Color Correct --------------------------------------------------------------------------------------------------------------
// Four sets of settings: Master, and Shadow / Midtone / Highlight which weigh in by the pixel's luminance through the operator's own region
// curves (ShadowRegion.. ; the defaults are 1 -> 0.275 -> 0, 0 -> 1 -> 0 and 0 -> 0.275 -> 1 over luminance 0..1). Each set packs into 12 vec4s
// (48 floats, below) that the GPU reads as they are, plus its R, G, B and L curves. One set does, in order: the 3x3 channel mix, the hue
// shift (degrees) and the saturation, Gain (c * (1 + Gain)) and Offset (+), then per channel gamma / gain / offset / contrast and its
// curve, the same for L on all three channels (its curve applied to each channel), and last the levels (min in, max in,
// min out, max out) of each channel and of L.
static const char* const kCcSuffix[48] = {
    "RtoR", "RtoG", "RtoB", "HueShift", "GtoR", "GtoG", "GtoB", "SatLevel", "BtoR", "BtoG", "BtoB", "Offset",
    "Gain", "LGamma", "LGain", "LOffset", "LContrast", "RGamma", "GGamma", "BGamma", "RGain", "GGain", "BGain", nullptr,
    "ROffset", "GOffset", "BOffset", nullptr, "RContrast", "GContrast", "BContrast", nullptr,
    "RMinInput", "RMaxInput", "RMinOutput", "RMaxOutput", "GMinInput", "GMaxInput", "GMinOutput", "GMaxOutput",
    "BMinInput", "BMaxInput", "BMinOutput", "BMaxOutput", "LMinInput", "LMaxInput", "LMinOutput", "LMaxOutput"};
static const float kCcDefault[48] = {
    1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0,
    0, 1, 1, 0, 0, 1, 1, 1, 1, 1, 1, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1};
static const char* const kCcSets[4] = {"Master", "Shadow", "Midtone", "Highlight"};
static const char* const kCcCurve[4] = {"RCurve", "GCurve", "BCurve", "LCurve"};

// The curves of one set (R, G, B, L): null when it has none that differs from the default.
static void CcCurves(const Node& n, int set, const std::vector<float>* out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = CurveOf(n, std::string(kCcSets[set]) + kCcCurve[i]);
}

// Packs the set into out[48]; false when the set does nothing (every setting at its default and no curve).
static bool PackCcSet(const Node& n, int set, float* out) {
    bool changed = false;
    for (int i = 0; i < 48; ++i) {
        out[i] = kCcDefault[i];
        if (!kCcSuffix[i]) continue;
        out[i] = n.Get((std::string(kCcSets[set]) + kCcSuffix[i]).c_str(), kCcDefault[i]);
        if (out[i] != kCcDefault[i]) changed = true;
    }
    const std::vector<float>* c[4];
    CcCurves(n, set, c);
    for (int i = 0; i < 4; ++i) if (c[i]) changed = true;
    return changed;
}

static float Smooth(float a, float b, float x) {
    const float t = (std::min)((std::max)((x - a) / (b - a), 0.0f), 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// One set on one colour (the model above; the GLSL in shaders/fx_pixel.frag is the same arithmetic).
static void ApplyCcSet(const float* s, const std::vector<float>* const* curve, const float* in, float* out) {
    float c[3] = {in[0] * s[0] + in[1] * s[4] + in[2] * s[8], in[0] * s[1] + in[1] * s[5] + in[2] * s[9], in[0] * s[2] + in[1] * s[6] + in[2] * s[10]};
    const float angle = s[3] * 3.14159265f / 180.0f, ca = std::cos(angle), sa = std::sin(angle), k = (1.0f - ca) / 3.0f, r3 = 0.57735027f * sa;
    const float h[3] = {c[0] * (ca + k) + c[1] * (k - r3) + c[2] * (k + r3), c[0] * (k + r3) + c[1] * (ca + k) + c[2] * (k - r3), c[0] * (k - r3) + c[1] * (k + r3) + c[2] * (ca + k)};
    const float l = Luma(h);
    for (int i = 0; i < 3; ++i) {
        float v = l + (h[i] - l) * s[7];
        v = v * (1.0f + s[12]) + s[11];
        v = std::pow((std::max)(v * s[20 + i] + s[24 + i], 0.0f), 1.0f / (std::max)(s[17 + i], 1e-4f));
        v = (v - 0.5f) * (1.0f + s[28 + i]) + 0.5f;
        if (curve[i]) v = CurveAt(*curve[i], v);
        v = std::pow((std::max)(v * s[14] + s[15], 0.0f), 1.0f / (std::max)(s[13], 1e-4f));
        v = (v - 0.5f) * (1.0f + s[16]) + 0.5f;
        if (curve[3]) v = CurveAt(*curve[3], v);
        const float* lv = s + 32 + 4 * i;
        v = lv[2] + (v - lv[0]) / (std::max)(lv[1] - lv[0], 1e-6f) * (lv[3] - lv[2]);
        const float* ll = s + 44;
        v = ll[2] + (v - ll[0]) / (std::max)(ll[1] - ll[0], 1e-6f) * (ll[3] - ll[2]);
        out[i] = v;
    }
}

static const char* const kCcRegion[3] = {"ShadowRegion", "MidtoneRegion", "HighlightRegion"};
static bool CcRegions(const Node& n, const std::vector<float>* out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = CurveOf(n, kCcRegion[i]);
    return out[0] && out[1] && out[2];
}

static void EvalColorCorrect(const float* const* in, const Node& n, float* out) {
    float set[4][48];
    bool on[4];
    const std::vector<float>* curves[4][4];
    for (int i = 0; i < 4; ++i) { on[i] = PackCcSet(n, i, set[i]); CcCurves(n, i, curves[i]); }
    const std::vector<float>* region[3];
    const float l = Luma(in[0]);
    float w[3];
    if (CcRegions(n, region)) for (int i = 0; i < 3; ++i) w[i] = CurveAt(*region[i], l);
    else { const float ws = 1.0f - Smooth(0.0f, 0.5f, l), wh = Smooth(0.5f, 1.0f, l); w[0] = ws; w[1] = (std::max)(1.0f - ws - wh, 0.0f); w[2] = wh; }
    float acc[3] = {in[0][0], in[0][1], in[0][2]};
    for (int i = 1; i < 4; ++i) {
        if (!on[i]) continue;
        float t[3];
        ApplyCcSet(set[i], curves[i], in[0], t);
        for (int c = 0; c < 3; ++c) acc[c] += w[i - 1] * (t[c] - in[0][c]);
    }
    if (on[0]) ApplyCcSet(set[0], curves[0], acc, out);
    else for (int c = 0; c < 3; ++c) out[c] = acc[c];
    out[3] = in[0][3];
}

// The FX Tree's own output operator: the picture goes through.
static void EvalCopy(const float* const* in, const Node&, float* out) { for (int c = 0; c < 4; ++c) out[c] = in[0][c]; }

static const OpDef kOps[] = {
    {"ClipOutOp", Kind::Pixel, 1, EvalCopy, nullptr},
    {"Viewport", Kind::Source, 0, nullptr, nullptr},
    {"ImageInput", Kind::Source, 0, nullptr, nullptr},
    {"Exposure", Kind::Pixel, 1, EvalExposure, nullptr},     // not a Softimage type: a plain exposure in stops (parameter "stops")
    {"Gamma", Kind::Pixel, 1, EvalGamma, nullptr},           // likewise ("gamma")
    {"Invert", Kind::Pixel, 1, EvalInvert, nullptr},
    {"Grayscale", Kind::Pixel, 1, EvalGrayscale, nullptr},
    {"Over", Kind::Pixel, 2, EvalOver, nullptr},
    {"Composite", Kind::Pixel, 3, EvalOver, nullptr},
    {"Dissolve", Kind::Pixel, 2, EvalDissolve, nullptr},
    {"DifferenceExtract", Kind::Pixel, 3, EvalPass, nullptr},      // inputs 1 and 2, then the Combine Matte (not used)
    {"CompExtract", Kind::Pixel, 2, EvalPass, nullptr},            // the input, then the Combine Matte (not used)
    {"ColorPaste", Kind::Pixel, 2, EvalPass, nullptr},             // the background, then the matte the colour is pasted through
    {"Noise", Kind::Pixel, 1, EvalPass, nullptr},
    {"Grad", Kind::Pixel, 1, EvalPass, nullptr},      // a generator: the picture on its input is not used
    {"ConvolutionFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Convolution", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"NewGrain", Kind::Pixel, 1, EvalPass, nullptr},
    {"FlareRing", Kind::Pixel, 1, EvalPass, nullptr},
    {"BitDepth", Kind::Pixel, 1, EvalPass, nullptr},               // a picture here has no bit depth of its own: passed through
    {"Interlace", Kind::Pixel, 1, EvalPass, nullptr},              // one picture has no fields: passed through
    {"Deinterlace", Kind::Pixel, 1, EvalPass, nullptr},
    {"BandPassFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"DespeckleFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Degrain", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"VideoNoiseRem", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Push", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"MathComposite", Kind::Pixel, 2, EvalMathComposite, nullptr},
    {"Wipe", Kind::Pixel, 2, EvalDissolve, nullptr},
    {"Tint", Kind::Pixel, 1, EvalTint, TintSupported},
    {"FadeColor", Kind::Pixel, 1, EvalFadeColor, nullptr},
    {"LumaExtract", Kind::Pixel, 2, EvalPass, nullptr},
    {"ChromaExtract", Kind::Pixel, 2, EvalPass, nullptr},
    {"ColorExtract", Kind::Pixel, 2, EvalPass, nullptr},
    {"HueExtract", Kind::Pixel, 2, EvalPass, nullptr},
    {"Cutout", Kind::Pixel, 2, EvalPass, nullptr},
    {"PreMultiply", Kind::Pixel, 1, EvalPass, nullptr},
    {"SwapComponent", Kind::Pixel, 1, EvalSwap, nullptr},
    {"Log2Lin", Kind::Pixel, 1, EvalLog2Lin, nullptr},
    {"Lin2Log", Kind::Pixel, 1, EvalLin2Log, nullptr},
    {"LensFlare", Kind::Pixel, 1, EvalFlarePass, nullptr},
    {"HSVAdjust", Kind::Pixel, 1, EvalHsvAdjust, nullptr},
    {"ColorCorrect", Kind::Pixel, 1, EvalColorCorrect, nullptr},
    {"RGBAdjust", Kind::Pixel, 1, EvalRgbAdjust, nullptr},
    {"LumaAdjust", Kind::Pixel, 1, EvalLumaAdjust, nullptr},
    {"CMYAdjust", Kind::Pixel, 1, EvalCmyAdjust, nullptr},
    {"GaussianBlur", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"BoxBlur", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"FastBlur", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"QuarticBlur", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"DirBlur", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"SharpenFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"DepthOfField", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Transform3D", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Crop", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"RadialBlur", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"LowPassFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"HighPassFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"EdgeDetect", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"MedianFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"RankFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"MinMaxFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"MinMaxChanFilter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Swirl", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Twist", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Pinch", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Spherize", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Resize", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Emboss", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"PosterEdges", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Poster Edges", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Ripple", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"FilmGrain", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Film Grain", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"HalftoneScreen", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Halftone Screen", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"NeonGlow", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Neon Glow", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Charcoal", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"ChalkAndCharcoal", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Chalk and Charcoal", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"ChalkandCharcoal", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Chrome", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Craquelure", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"DarkStrokes", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Dark Strokes", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"DryBrush", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Dry Brush", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Fresco", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"GraphicPen", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Graphic Pen", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"SmudgeStick", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Smudge Stick", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Spatter", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Watercolor", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"AccentedEdges", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Accented Edges", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"AngledStrokes", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Angled Strokes", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"BasRelief", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Bas Relief", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"ColoredPencil", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Colored Pencil", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"ConteCrayon", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Conte Crayon", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"DiffuseGlow", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Diffuse Glow", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"GlowingEdges", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Glowing Edges", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"InkOutlines", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Ink Outlines", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"NotePaper", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Note Paper", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"PaintDaubs", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Paint Daubs", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"PaletteKnife", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Palette Knife", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Patchwork", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Photocopy", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Plaster", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"PlasticWrap", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Plastic Wrap", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Reticulation", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"RoughPastels", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Rough Pastels", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Sponge", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"SprayedStrokes", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Sprayed Strokes", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"StainedGlass", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Stained Glass", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"TornEdges", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Torn Edges", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Underpainting", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"WaterPaper", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Water Paper", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Texturizer", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Crosshatch", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"PainterlyCutout", Kind::Neighbourhood, 1, nullptr, nullptr},      // the painterly Cutout; the plain name "Cutout" is the matte extractor
    {"Painterly Cutout", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Glass", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Grain", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Stamp", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Sumi-e", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Sumi_e", Kind::Neighbourhood, 1, nullptr, nullptr},
    {"Mosaic", Kind::Neighbourhood, 1, nullptr, nullptr},         // painterly plugin effects (painterlyfx.dll): stone tiles with grout
    {"BumpShade", Kind::Neighbourhood, 2, nullptr, nullptr},      // the second picture is the bump matte (an unconnected one is black: flat)
    {"BumpDistort", Kind::Neighbourhood, 2, nullptr, nullptr},
    {"TurbDistort", Kind::Neighbourhood, 2, nullptr, nullptr},    // the second picture is the attenuation matte (not used yet)
};

const OpDef* FindOp(const std::string& type) {
    for (const OpDef& d : kOps) if (type == d.type) return &d;
    return nullptr;
}

// A blur's strength is its size in pixels: gaussian sigma = size / 2, box radius = size / 2, quartic radius = size (a model of Softimage's).
static FilterPass Line(int kind, float dx, float dy, float size) {
    FilterPass f;
    f.kind = kind; f.dx = dx; f.dy = dy;
    const float s = (std::max)(size, 0.0f);
    f.sigma = (std::max)(s * 0.5f, 1e-3f);
    f.radius = kind == 0 ? std::ceil(3.0f * f.sigma) : kind == 1 ? s * 0.5f : s;
    f.stride = (std::max)(1.0f, std::ceil(f.radius / 32.0f));
    return f;
}

bool GpuFilter(const Node& n, FilterPlan& p) {
    p = FilterPlan();
    const std::string& t = n.type;
    if (t == "GaussianBlur") { p.pass[0] = Line(0, 1, 0, n.Get("Width", 2.0f)); p.pass[1] = Line(0, 0, 1, n.Get("Height", 2.0f)); p.passes = 2; return true; }
    if (t == "BoxBlur") { p.pass[0] = Line(1, 1, 0, n.Get("Width", 3.0f)); p.pass[1] = Line(1, 0, 1, n.Get("Height", 3.0f)); p.passes = 2; return true; }
    if (t == "QuarticBlur") { p.pass[0] = Line(2, 1, 0, n.Get("Width", 3.0f)); p.pass[1] = Line(2, 0, 1, n.Get("Height", 3.0f)); p.passes = 2; return true; }
    if (t == "FastBlur") {      // BlurType: 0 horizontal, 1 vertical, 2 and 3 the diagonals, 4 + (both lines), 5 X (both diagonals), 6 all (a square)
        const float s = n.Get("Size", 3.0f);
        const int type = int(n.Get("BlurType", 6.0f) + 0.5f);
        const float d = 0.70710678f, sd = s * d;
        if (type == 0) { p.pass[0] = Line(0, 1, 0, s); p.passes = 1; }
        else if (type == 1) { p.pass[0] = Line(0, 0, 1, s); p.passes = 1; }
        else if (type == 2) { p.pass[0] = Line(0, d, -d, s); p.passes = 1; }
        else if (type == 3) { p.pass[0] = Line(0, d, d, s); p.passes = 1; }
        else if (type == 5) { p.pass[0] = Line(0, d, -d, s); p.pass[1] = Line(0, d, d, s); p.passes = 2; }
        else { p.pass[0] = Line(0, 1, 0, s); p.pass[1] = Line(0, 0, 1, s); p.passes = 2; }
        (void)sd;
        return true;
    }
    if (t == "SharpenFilter") {
        const float s = n.Get("Radius", 2.0f);
        p.pass[0] = Line(0, 1, 0, s); p.pass[1] = Line(0, 0, 1, s); p.passes = 2;
        p.sharpen = n.Get("EffectScale", 1.0f);
        if (p.sharpen == 0.0f) p.passes = 0;
        return true;
    }
    if (t == "LowPassFilter") { const float r = n.Get("Radius", 2.0f); p.pass[0] = Line(0, 1, 0, r); p.pass[1] = Line(0, 0, 1, r); p.passes = 2; return true; }
    if (t == "HighPassFilter") {       // the picture times Bias plus what the blur takes away, scaled (what the FX Viewer shows for the defaults: the picture with its detail raised)
        const float r = n.Get("Radius", 2.0f);
        p.pass[0] = Line(0, 1, 0, r); p.pass[1] = Line(0, 0, 1, r); p.passes = 2;
        p.sharpen = n.Get("EffectScale", 1.0f); p.high = true; p.highBias = n.Get("Bias", 1.0f);
        if (p.sharpen == 0.0f) p.passes = 0;
        return true;
    }
    if (t == "DirBlur") {
        const float a = n.Get("Direction", 0.0f) * 3.14159265f / 180.0f;
        p.pass[0] = Line(1, std::cos(a), std::sin(a), n.Get("Length", 10.0f));
        p.passes = 1;
        return true;
    }
    return false;
}

bool MatteIsAlpha(const Graph& g, int node) {
    for (int guard = 0; node >= 0 && node < int(g.nodes.size()) && guard < 64; ++guard) {
        const std::string& t = g.nodes[node].type;
        if (t == "LumaExtract" || t == "ChromaExtract" || t == "ColorExtract" || t == "HueExtract" || t == "Cutout" || t == "DifferenceExtract" || t == "CompExtract") return true;
        if (g.nodes[node].inputs.empty()) return false;
        node = g.nodes[node].inputs[0];
    }
    return false;
}

bool GpuGeometry(const Node& n, GeoParams& g) {
    g = GeoParams();
    const float kW = 1920.0f, kH = 1080.0f, kRad = 3.14159265f / 180.0f;
    g.fill[0] = n.Get("R", 0.0f); g.fill[1] = n.Get("G", 0.0f); g.fill[2] = n.Get("B", 0.0f);
    if (n.type == "Transform3D") {       // the first posx / posy is the position, the second (posx#1) the pivot
        g.kind = 0;
        g.v[0][0] = n.Get("posx", 0.0f) / kW; g.v[0][1] = n.Get("posy", 0.0f) / kH;
        g.v[0][2] = n.Get("posx#1", 0.0f) / kW; g.v[0][3] = n.Get("posy#1", 0.0f) / kH;
        g.v[1][0] = n.Get("sclx", 1.0f); g.v[1][1] = n.Get("scly", 1.0f); g.v[1][2] = n.Get("rotz", 0.0f) * kRad;
        return true;
    }
    if (n.type == "Crop") {
        g.kind = 1;
        g.v[0][0] = n.Get("Left", 0.0f) / kW; g.v[0][1] = n.Get("Bottom", 0.0f) / kH;
        g.v[0][2] = n.Get("Right", kW) / kW; g.v[0][3] = n.Get("Top", kH) / kH;
        g.fill[0] = g.fill[1] = g.fill[2] = 0.0f;
        return true;
    }
    if (n.type == "Resize") {            // the picture keeps its size: SclWidth / SclHeight (percent) scale it about the centre, the flips mirror it
        g.kind = 0;
        const bool pixels = n.Get("UsePixelSize", 0.0f) != 0.0f;       // a size in pixels would change the picture's size: not shown
        float sx = pixels ? 1.0f : n.Get("SclWidth", 100.0f) / 100.0f, sy = pixels ? 1.0f : n.Get("SclHeight", 100.0f) / 100.0f;
        if (n.Get("FlipHorz", 0.0f) != 0.0f) sx = -sx;
        if (n.Get("FlipVert", 0.0f) != 0.0f) sy = -sy;
        g.v[0][0] = n.Get("SclOffX", 0.0f) / kW; g.v[0][1] = n.Get("SclOffY", 0.0f) / kH;
        g.v[1][0] = sx; g.v[1][1] = sy;
        g.v[2][0] = n.Get("Filtering", 1.0f) < 0.5f ? 1.0f : 0.0f;      // Point filtering: nearest pixel
        return true;
    }
    if (n.type == "Swirl" || n.type == "Twist" || n.type == "Pinch" || n.type == "Spherize") {     // lens warps about a centre (models: Amount in degrees for Swirl and Twist, a fraction or percent for the others)
        g.kind = 3;
        const float a = n.Get("Amount", 0.0f);
        g.v[0][0] = n.Get("CenterX", 0.5f); g.v[0][1] = n.Get("CenterY", 0.5f); g.v[0][2] = n.Get("Diameter", 1.0f);
        const bool angle = n.type == "Swirl" || n.type == "Twist";
        g.v[0][3] = angle ? a * kRad : (std::fabs(a) > 1.0f ? a / 100.0f : a);
        g.v[1][0] = n.type == "Swirl" ? 0.0f : n.type == "Pinch" ? 1.0f : n.type == "Spherize" ? 2.0f : 3.0f;
        g.v[1][1] = n.Get("Axis", 0.0f);
        return true;
    }
    {   // more painterly effects (own models): the shared Opacity (percent) is v[1][3]. The type may be spelled with or without spaces, a setting with or without too.
        std::string type;
        for (char c : n.type) if (c != ' ') type += char(std::tolower((unsigned char)c));
        auto P = [&](const char* spaced, float def) {
            std::string plain;
            for (const char* c = spaced; *c; ++c) if (*c != ' ') plain += (*c == '/' ? '_' : *c);
            return n.params.count(plain) ? n.Get(plain.c_str(), def) : n.Get(spaced, def);
        };
        const float opacity = (std::min)((std::max)(P("Opacity", 100.0f), 0.0f), 100.0f) / 100.0f;
        g.v[1][3] = opacity;
        g.fill[0] = P("BgR", 0.0f); g.fill[1] = P("BgG", 0.0f); g.fill[2] = P("BgB", 0.0f);      // the background and foreground colours of the two-tone effects (Photocopy, Torn Edges...)
        g.v[2][0] = P("FgR", 1.0f); g.v[2][1] = P("FgG", 1.0f); g.v[2][2] = P("FgB", 1.0f);
        static const float kLightAngle[8] = {-90.0f, -135.0f, 180.0f, 135.0f, 90.0f, 45.0f, 0.0f, -45.0f};      // the SPDL order: bottom, bottom left, left, top left, top, top right, right, bottom right
        auto lightAngle = [&](const char* name, float def) { return kLightAngle[int(P(name, def) + 0.5f) & 7] * kRad; };
        g.v[1][0] = P("TexType", 1.0f); g.v[1][1] = lightAngle("TexLightPos", 5.0f); g.v[1][2] = P("TexScaling", 100.0f);
        if (type == "accentededges") { g.kind = 24; g.v[0][0] = P("Edge Width", 2.0f); g.v[0][1] = P("Edge Brightness", 38.0f); return true; }
        if (type == "angledstrokes") { g.kind = 25; g.v[0][0] = P("Stroke Length", 15.0f); g.v[0][1] = P("Direction Balance", 50.0f); return true; }
        if (type == "basrelief") { g.kind = 26; g.v[0][0] = P("Detail", 13.0f); g.v[0][1] = P("Smoothness", 3.0f); g.v[0][3] = lightAngle("LightPosition", 3.0f); return true; }
        if (type == "coloredpencil") { g.kind = 27; g.v[0][0] = P("Pencil Width", 4.0f); g.v[0][1] = P("Stroke Pressure", 8.0f); g.v[0][2] = P("Paper Brightness", 50.0f); return true; }
        if (type == "contecrayon") { g.kind = 28; g.v[0][0] = P("Foreground Level", 11.0f); g.v[0][1] = P("Background Level", 7.0f); g.v[0][2] = P("TexRelief", 4.0f); return true; }
        if (type == "diffuseglow") { g.kind = 29; g.v[0][0] = P("Graininess", 6.0f); g.v[0][1] = P("Glow Amount", 10.0f); g.v[0][2] = P("Clear Amount", 15.0f); return true; }
        if (type == "glowingedges") { g.kind = 30; g.v[0][0] = P("Edge Width", 2.0f); g.v[0][1] = P("Edge Brightness", 6.0f); return true; }
        if (type == "inkoutlines") { g.kind = 31; g.v[0][0] = P("Stroke Length", 4.0f); g.v[0][1] = P("Dark Intensity", 20.0f); g.v[0][2] = P("Light Intensity", 10.0f); return true; }
        if (type == "notepaper") { g.kind = 32; g.v[0][0] = P("Image Balance", 25.0f); g.v[0][1] = P("Graininess", 10.0f); g.v[0][2] = P("Relief", 11.0f); return true; }
        if (type == "paletteknife") { g.kind = 45; g.v[0][0] = (std::max)(P("Stroke Size", 25.0f), 4.0f); g.v[0][1] = P("Stroke Detail", 3.0f); g.v[0][2] = P("Softness", 5.0f); return true; }
        if (type == "roughpastels") { g.kind = 46; g.v[0][0] = P("Stroke Length", 6.0f); g.v[0][1] = P("Stroke Detail", 4.0f); g.v[0][2] = P("TexRelief", 20.0f); g.v[0][3] = P("TexScaling", 100.0f); return true; }
        if (type == "paintdaubs" || type == "underpainting") {
            g.kind = 20; g.v[0][3] = type == "paintdaubs" ? 3.0f : 6.0f;
            g.v[0][0] = (std::min)(P("Brush Size", 6.0f) * 0.5f, 5.0f); g.v[0][1] = 5.0f; g.v[0][2] = 1.0f;
            return true;
        }
        if (type == "patchwork") { g.kind = 34; g.v[0][0] = (std::max)(P("Square Size", 4.0f) * 1.3f, 4.0f); g.v[0][1] = P("Relief", 8.0f); return true; }
        if (type == "photocopy") { g.kind = 35; g.v[0][0] = P("Detail", 7.0f); g.v[0][1] = P("Darkness", 7.0f); return true; }
        if (type == "plaster") { g.kind = 36; g.v[0][0] = P("Image Balance", 20.0f); g.v[0][1] = P("Smoothness", 2.0f); g.v[0][3] = lightAngle("LightPosition", 3.0f); return true; }
        if (type == "plasticwrap") { g.kind = 37; g.v[0][0] = P("Highlight Strength", 15.0f); g.v[0][1] = P("Detail", 9.0f); g.v[0][2] = P("Smoothness", 7.0f); return true; }
        if (type == "reticulation") { g.kind = 38; g.v[0][0] = P("Density", 12.0f); g.v[0][1] = P("Black Level", 40.0f); g.v[0][2] = P("White Level", 5.0f); return true; }
        if (type == "sponge") { g.kind = 39; g.v[0][0] = P("Brush Size", 2.0f); g.v[0][1] = P("Definition", 12.0f); return true; }
        if (type == "sprayedstrokes") { g.kind = 40; g.v[0][0] = P("Stroke Length", 12.0f); g.v[0][1] = P("Spray Radius", 7.0f); g.v[0][2] = P("Stroke Direction", 1.0f); return true; }      // direction: 0 right diagonal, 1 horizontal, 2 left diagonal, 3 vertical (Photoshop's order, a guess)
        if (type == "stainedglass") { g.kind = 41; g.v[0][0] = (std::max)(P("Cell Size", 10.0f) * 3.0f, 8.0f); g.v[0][1] = P("Border Thickness", 4.0f); g.v[0][2] = P("Light Intensity", 3.0f); return true; }
        if (type == "tornedges") { g.kind = 42; g.v[0][0] = P("Image Balance", 25.0f); g.v[0][1] = P("Smoothness", 11.0f); g.v[0][2] = P("Contrast", 17.0f); return true; }
        if (type == "waterpaper") { g.kind = 43; g.v[0][0] = P("Fiber Length", 15.0f); g.v[0][1] = P("Brightness", 60.0f); g.v[0][2] = P("Contrast", 80.0f); return true; }
        if (type == "texturizer") { g.kind = 44; g.v[0][0] = P("TexScaling", 100.0f); g.v[0][1] = P("TexRelief", 4.0f); return true; }
        if (type == "crosshatch") { g.kind = 49; g.v[0][0] = P("Stroke Length", 9.0f); g.v[0][1] = P("Sharpness", 6.0f); g.v[0][2] = P("Strength", 1.0f); return true; }
        if (type == "painterlycutout") { g.kind = 50; g.v[0][0] = P("No. of Levels", 6.0f); g.v[0][1] = P("Edge Simplicity", 4.0f); g.v[0][2] = P("Edge Fidelity", 2.0f); return true; }
        if (type == "glass") { g.kind = 51; g.v[0][0] = P("Distortion", 5.0f); g.v[0][1] = P("Smoothness", 3.0f); g.v[1][0] = P("TexType", 0.0f); return true; }      // Glass types: 0 blocks, 1 canvas, 2 frosted, 3 tiny lens
        if (type == "grain") { g.kind = 52; g.v[0][0] = P("Graininess", 40.0f); g.v[0][1] = P("GrainType", 0.0f); g.v[0][2] = P("Contrast", 50.0f); return true; }
        if (type == "stamp") { g.kind = 53; g.v[0][0] = P("Light/Dark Balance", 25.0f); g.v[0][1] = P("Smoothness", 5.0f); return true; }
        if (type == "sumie" || type == "sumi-e" || type == "sumi_e") { g.kind = 54; g.v[0][0] = P("Stroke Width", 10.0f); g.v[0][1] = P("Stroke Pressure", 2.0f); g.v[0][2] = P("Contrast", 16.0f); return true; }
        if (type == "charcoal") { g.kind = 15; g.v[0][0] = P("Charcoal Thickness", 1.0f); g.v[0][1] = P("Detail", 5.0f); return true; }
        if (type == "chalkandcharcoal") { g.kind = 16; g.v[0][0] = P("Charcoal Area", 6.0f); g.v[0][1] = P("Chalk Area", 6.0f); g.v[0][2] = P("Stroke Pressure", 1.0f); return true; }
        if (type == "chrome") { g.kind = 17; g.v[0][0] = P("Detail", 4.0f); g.v[0][1] = P("Smoothness", 7.0f); return true; }
        if (type == "craquelure") { g.kind = 18; g.v[0][0] = P("Crack Spacing", 15.0f); g.v[0][1] = P("Crack Width", 6.0f); g.v[0][2] = P("Crack Brightness", 9.0f); return true; }
        if (type == "darkstrokes") { g.kind = 19; g.v[0][0] = P("Balance", 5.0f); g.v[0][1] = P("Black Intensity", 6.0f); g.v[0][2] = P("White Intensity", 2.0f); return true; }
        if (type == "drybrush" || type == "fresco" || type == "watercolor") {      // paint: a Kuwahara filter (flat strokes keeping edges) with a different finish each
            g.kind = 20; g.v[0][3] = type == "drybrush" ? 0.0f : type == "fresco" ? 1.0f : 2.0f;
            g.v[0][0] = type == "watercolor" ? P("Brush Detail", 9.0f) * 0.3f : P("Brush Size", 2.0f) + 1.0f; g.v[0][1] = type == "watercolor" ? P("Shadow Intensity", 1.0f) : P("Brush Detail", 8.0f); g.v[0][2] = P("Texture", 1.0f);
            return true;
        }
        if (type == "graphicpen") { g.kind = 21; g.v[0][0] = P("Stroke Length", 15.0f); g.v[0][1] = P("Stroke Direction", 0.0f); g.v[0][2] = P("Light/Dark Balance", 50.0f); return true; }
        if (type == "smudgestick") { g.kind = 22; g.v[0][0] = P("Stroke Length", 2.0f); g.v[0][1] = P("Highlight Area", 12.0f); g.v[0][2] = P("Intensity", 10.0f); return true; }
        if (type == "spatter") { g.kind = 23; g.v[0][0] = P("Spray Radius", 10.0f); g.v[0][1] = P("Smoothness", 5.0f); return true; }
        if (type == "emboss") { g.kind = 9; g.v[0][0] = P("Relief", 3.0f); g.v[0][1] = lightAngle("LightPosition", 3.0f); return true; }      // Light Position: top left, top, top right, right, bottom right, bottom, bottom left, left (a guess at the order)
        if (type == "posteredges") { g.kind = 10; g.v[0][0] = P("Edge Thickness", 2.0f); g.v[0][1] = P("Edge Intensity", 1.0f); g.v[0][2] = P("Posterization", 2.0f); return true; }
        if (type == "ripple") { g.kind = 11; g.v[0][0] = P("Ripple Size", 5.0f); g.v[0][1] = P("Ripple Magnitude", 5.0f); return true; }
        if (type == "filmgrain") { g.kind = 12; g.v[0][0] = P("Grain", 4.0f); g.v[0][1] = P("Highlight Area", 0.0f); g.v[0][2] = P("Highlight Intensity", P("Intensity", 10.0f)); return true; }
        if (type == "halftonescreen") { g.kind = 13; g.v[0][0] = (std::max)(P("Size", 12.0f), 2.0f); g.v[0][1] = P("Contrast", 5.0f); g.v[0][2] = P("Screen Type", 0.0f); return true; }
        if (type == "neonglow") { g.kind = 14; g.v[0][0] = (std::max)(std::fabs(P("Glow Size", 5.0f)), 1.0f); g.v[0][1] = P("Glow Brightness", 15.0f); return true; }
    }
    if (n.type == "Mosaic") {            // irregular tiles of about TileSize pixels, GroutWidth wide gaps (darker, lighter with LightenGrout), a bevel lit from the top left; Opacity is a percent
        g.kind = 8;
        g.v[0][0] = (std::max)(n.Get("TileSize", 13.0f), 2.0f); g.v[0][1] = (std::max)(n.Get("GroutWidth", 2.0f), 0.0f);
        g.v[0][2] = n.Get("LightenGrout", 5.0f); g.v[0][3] = (std::min)((std::max)(n.Get("Opacity", 100.0f), 0.0f), 100.0f) / 100.0f;
        return true;
    }
    if (n.type == "BumpDistort") { g.kind = 5; g.v[0][0] = n.Get("BumpScale", 1.0f); return true; }       // models: the picture is moved along the slope of the bump matte's brightness
    if (n.type == "BumpShade") {         // a light from LightDirection (degrees about the picture) shades the relief of the bump matte, tinted by R G B
        g.kind = 6;
        g.v[0][0] = n.Get("BumpScale", 1.0f); g.v[0][1] = n.Get("LightDirection", 70.0f) * kRad;
        g.fill[0] = n.Get("R", 1.0f); g.fill[1] = n.Get("G", 1.0f); g.fill[2] = n.Get("B", 1.0f);
        return true;
    }
    if (n.type == "TurbDistort") {       // a smooth noise on a lattice of LatXSize x LatYSize pixels moves the picture by XScale / YScale
        g.kind = 7;
        g.v[0][0] = (std::max)(n.Get("LatXSize", 50.0f), 1.0f) / kW; g.v[0][1] = (std::max)(n.Get("LatYSize", 50.0f), 1.0f) / kH;
        g.v[0][2] = n.Get("LatXOff", 0.0f) / kW; g.v[0][3] = n.Get("LatYOff", 0.0f) / kH;
        g.v[1][0] = n.Get("XScale", 1.0f); g.v[1][1] = n.Get("YScale", 1.0f); g.v[1][2] = n.Get("LatZOff", 0.0f);
        return true;
    }
    if (n.type == "BandPassFilter") { g.kind = 47; g.v[0][0] = n.Get("InnerRadius", 2.0f); g.v[0][1] = n.Get("OuterRadius", 3.0f); g.v[0][2] = n.Get("Bias", 1.0f); g.v[0][3] = n.Get("EffectScale", 1.0f); return true; }      // models: the picture times Bias plus the band between two blurs
    if (n.type == "VideoNoiseRem") { g.kind = 48; g.v[0][0] = (std::max)(n.Get("Scale", 1.0f), 0.0f); g.v[0][1] = n.Get("EdgeThreshold", 0.8f); return true; }      // an edge keeping blur
    if (n.type == "DespeckleFilter" || n.type == "Degrain") {         // image mode: a median over the radius (up to 5 x 5)
        g.kind = 4; g.v[0][0] = 1.0f;
        const float r = n.type == "Degrain" ? (n.Get("Green", 3.0f) - 1.0f) * 0.5f : n.Get("Radius", 2.0f);
        g.v[0][1] = g.v[0][2] = (std::min)((std::max)(std::floor(r), 1.0f), 2.0f);
        return true;
    }
    if (n.type == "Push") {              // the picture slides out of the frame towards the corner or side named by PushType, Amount of its size, leaving the border colour
        g.kind = 0;
        static const float dir[8][2] = {{-1, -1}, {1, -1}, {0, 1}, {1, 0}, {-1, 0}, {-1, 1}, {1, 1}, {0, -1}};
        const int t = (std::min)((std::max)(int(n.Get("PushType", 0.0f) + 0.5f), 0), 7);
        const float k = n.Get("Amount", 0.0f) * (n.Get("Reverse", 0.0f) != 0.0f ? -1.0f : 1.0f);
        g.v[0][0] = dir[t][0] * k; g.v[0][1] = dir[t][1] * k;
        g.v[1][0] = 1.0f; g.v[1][1] = 1.0f;
        return true;
    }
    if (n.type == "EdgeDetect") { g.kind = 4; g.v[0][0] = 0; g.v[0][3] = n.Get("Scaling", 1.0f); g.v[1][0] = n.Get("MinLevel", 0.0f); g.v[1][1] = n.Get("DetectType", 0.0f); return true; }      // DetectType: 0 Sobel, 1 Prewitt, 2 Nevatia (approximated by a wider gradient)
    if (n.type == "MedianFilter" || n.type == "RankFilter" || n.type == "MinMaxFilter" || n.type == "MinMaxChanFilter") {      // a window up to 5 x 5 pixels
        g.kind = 4;
        g.v[0][0] = n.type == "MedianFilter" ? 1.0f : n.type == "RankFilter" ? 2.0f : 3.0f;
        g.v[0][1] = (std::min)((std::max)(std::floor((n.Get("Width", 3.0f) - 1.0f) * 0.5f), 0.0f), 2.0f);
        g.v[0][2] = (std::min)((std::max)(std::floor((n.Get("Height", 3.0f) - 1.0f) * 0.5f), 0.0f), 2.0f);
        const float level = n.Get("Level", 0.0f);
        g.v[0][3] = n.type == "RankFilter" ? (level > 1.0f ? level / 100.0f : level) : n.Get("MinMax", 0.0f);
        g.v[1][0] = n.Get("Tolerance", 0.0f);      // a pixel whose search value is within the tolerance of the result keeps its own colour (a model)
        g.v[1][1] = n.type == "MinMaxChanFilter" ? -1.0f : n.Get("SearchMode", 4.0f);      // the colour of the pixel picked by its red, green, blue, alpha or luminance; -1 sorts each channel alone
        return true;
    }
    if (n.type == "RadialBlur") {        // the picture is averaged along the way from itself to a copy zoomed and turned about the centre
        g.kind = 2;
        g.v[0][0] = n.Get("CenterX", 0.5f); g.v[0][1] = n.Get("CenterY", 0.5f); g.v[0][2] = n.Get("Zoom", 1.0f); g.v[0][3] = n.Get("Angle", 0.0f) * kRad;
        return true;
    }
    return false;
}

// Softimage's flength (focal length, 80 by default) and scale set the strength: a model, 24 pixels at the defaults.
bool GpuDepthOfField(const Node& n, DofParams& d) {
    if (n.type != "DepthOfField") return false;
    d.nearFocus = n.Get("nearfocus", 10.0f);
    d.farFocus = (std::max)(n.Get("farfocus", 20.0f), d.nearFocus);
    d.strength = n.Get("scale", 1.0f) * n.Get("flength", 80.0f) * 0.3f;
    d.maxRadius = (std::max)(n.Get("maxcoc", 0.0f), 0.0f);
    return true;
}

// The GPU form (shaders/fx_pixel.frag): kinds 0 copy, 1 exposure, 2 gamma, 3 invert, 4 grayscale, 5 over, 6 tint, 7 HSV adjust,
// 8 Color Correct (a vec4 of which sets follow as bits: 1 master, 2 shadow, 4 midtone, 8 highlight; then 12 vec4s for each).
int GpuProgramStep(const Node& n, float* out, int cap) {
    auto v4 = [&](int i, float a, float b, float c, float d) { out[4 * i] = a; out[4 * i + 1] = b; out[4 * i + 2] = c; out[4 * i + 3] = d; };
    if (cap < 1) return 0;
    v4(0, 0, 0, 0, 0);
    int count = 1;
    auto need = [&](int extra) { count = 1 + extra; return cap >= count; };
    const std::string& t = n.type;
    if (t == "ClipOutOp") return 1;
    if (t == "Exposure") { if (!need(1)) return 0; out[0] = 1; v4(1, n.Get("stops", 0.0f), 0, 0, 0); return count; }
    if (t == "Gamma") { if (!need(1)) return 0; out[0] = 2; v4(1, n.Get("gamma", 1.0f), 0, 0, 0); return count; }
    if (t == "Invert") { if (!need(1)) return 0; out[0] = 3; v4(1, n.Get("InvertRGB", 1.0f), 0, 0, 0); return count; }
    if (t == "Grayscale") { if (!need(1)) return 0; out[0] = 4; v4(1, n.Get("RWeight", 0.3f), n.Get("GWeight", 0.59f), n.Get("BWeight", 0.11f), 0); return count; }
    if (t == "BitDepth" || t == "Interlace" || t == "Deinterlace") return 1;      // passed through (head only: kind 0 copies)
    if (t == "DifferenceExtract" || t == "CompExtract") {      // the alpha from how the pictures differ, or from one colour component, through the graph
        const bool diff = t == "DifferenceExtract";
        const std::vector<float>* c = CurveOf(n, diff ? "DifferenceGraph" : "CompGraph");
        if (!need(2 + (c ? 16 : 0))) return 0;
        out[0] = diff ? 23.0f : 24.0f;
        v4(1, n.Get(diff ? "DifferenceType" : "Component", diff ? 0.0f : 2.0f), n.Get("PreMultiplyRGB", 0.0f) != 0.0f ? 1.0f : 0.0f, c ? 1.0f : 0.0f, n.Get("Gain", 1.0f));
        if (c) std::memcpy(out + 4 * 3, c->data(), 64 * sizeof(float));
        return count;
    }
    if (t == "ColorPaste") { if (!need(1)) return 0; out[0] = 25; v4(1, n.Get("R", 1.0f), n.Get("G", 1.0f), n.Get("B", 1.0f), n.Get("Opacity", 1.0f)); return count; }
    if (t == "Noise" || t == "NewGrain") {       // grain added (or multiplied) in blocks of a window size; the three colours have their own strength and size
        if (!need(2)) return 0;
        out[0] = 26;
        if (t == "Noise") {
            const float k = n.Get("NoiseScale", 0.0f), sz = n.Get("NoiseSize", 1.0f);
            v4(1, n.Get("NoiseType", 0.0f), k * n.Get("NoiseRedScale", 1.0f), k * n.Get("NoiseGreenScale", 1.0f), k * n.Get("NoiseBlueScale", 1.0f));
            v4(2, sz, sz, sz, 0);
        } else {
            v4(1, 0.0f, n.Get("RScale", 0.02f), n.Get("GScale", 0.05f), n.Get("BScale", 0.12f));
            v4(2, n.Get("RWindowSize", 1.0f), n.Get("GWindowSize", 3.0f), n.Get("BWindowSize", 5.0f), 0);
        }
        return count;
    }
    if (t == "Grad") {       // up to 16 colour stops (a stop with a position below 0 is unused), sorted by position
        if (!need(24)) return 0;
        out[0] = 28;
        struct Stop { float pos, c[4]; } stops[16];
        int cnt = 0;
        for (int i = 0; i < 16; ++i) {
            const std::string sfx = i == 0 ? "" : "#" + std::to_string(i);
            const float pos = n.Get(("Pos" + std::to_string(i)).c_str(), i == 0 ? 0.0f : i == 1 ? 1.0f : -1.0f);
            if (pos < 0.0f) continue;
            const float dflt = i == 1 ? 1.0f : 0.0f;
            stops[cnt++] = {pos, {n.Get(("R" + sfx).c_str(), dflt), n.Get(("G" + sfx).c_str(), dflt), n.Get(("B" + sfx).c_str(), dflt), n.Get(("A" + sfx).c_str(), 1.0f)}};
        }
        if (cnt == 0) { stops[0] = {0.0f, {0, 0, 0, 1}}; cnt = 1; }
        if (cnt == 1) { stops[1] = stops[0]; stops[1].pos = 1.0f; cnt = 2; }
        std::stable_sort(stops, stops + cnt, [](const Stop& a, const Stop& b) { return a.pos < b.pos; });
        v4(1, float(cnt), n.Get("InterpType", 1.0f), n.Get("GradType", 0.0f), (n.Get("Repeat", 0.0f) != 0.0f ? 1.0f : 0.0f) + 2.0f * n.Get("PixelType", 1.0f));
        v4(2, n.Get("posx", 0.0f), n.Get("posy", 0.0f), n.Get("posx#1", 359.5f), n.Get("posy#1", 287.5f));
        v4(3, n.Get("Amount", 0.0f), n.Get("Octaves", 3.0f), n.Get("SizeControl", 100.0f), 0.0f);
        v4(4, n.Get("sclx", 10.0f), n.Get("scly", 10.0f), n.Get("posx#2", 0.0f), n.Get("posy#2", 0.0f));
        for (int i = 0; i < 16; ++i) v4(5 + i, i < cnt ? stops[i].c[0] : 0.0f, i < cnt ? stops[i].c[1] : 0.0f, i < cnt ? stops[i].c[2] : 0.0f, i < cnt ? stops[i].c[3] : 1.0f);
        for (int i = 0; i < 16; ++i) out[4 * 21 + i] = i < cnt ? stops[i].pos : 2.0f;
        return count;
    }
    if (t == "ConvolutionFilter" || t == "Convolution") {       // an 11 x 11 matrix, only the MatrixSize x MatrixSize part about the centre is used
        if (!need(32)) return 0;
        out[0] = 29;
        const int size = (std::min)((std::max)(int(n.Get("MatrixSize", 3.0f) + 0.5f), 1), 11);
        float sum = 0.0f;
        for (int r = 0; r < 11; ++r) for (int c = 0; c < 11; ++c) {
            const bool inside = std::abs(r - 5) <= size / 2 && std::abs(c - 5) <= size / 2;
            const float w = inside ? n.Get(("Matrix" + std::to_string(r) + "_" + std::to_string(c)).c_str(), r == 5 && c == 5 ? 1.0f : 0.0f) : 0.0f;
            out[4 * 2 + r * 11 + c] = w;
            sum += w;
        }
        const bool normalise = n.Get("Normalise", 1.0f) != 0.0f;
        v4(1, float(size), normalise && std::fabs(sum) > 1e-6f ? 1.0f / sum : 1.0f, 0.0f, 0.0f);
        return count;
    }
    if (t == "FlareRing") {
        if (!need(2)) return 0;
        out[0] = 27;
        v4(1, n.Get("Brightness", 1.0f), n.Get("Radius", 0.5f), n.Get("Width", 0.1f), n.Get("CompMode", 0.0f));
        v4(2, n.Get("CenterX", 0.5f), n.Get("CenterY", 0.5f), n.Get("Jitter", 0.1f), n.Get("Seed", 171.0f));
        return count;
    }
    if (t == "MathComposite") { if (!need(1)) return 0; out[0] = 22; v4(1, n.Get("MathOp", 3.0f), n.Get("MixLevel", 1.0f), 0, 0); return count; }
    if (t == "Dissolve") { if (!need(1)) return 0; out[0] = 14; v4(1, n.Get("DissolveInOut", 0.0f) != 0.0f ? 1.0f - (std::min)((std::max)(Level(n.Get("DissolveLevel", 0.0f)), 0.0f), 1.0f) : (std::min)((std::max)(Level(n.Get("DissolveLevel", 0.0f)), 0.0f), 1.0f), 0, 0, 0); return count; }
    if (t == "Wipe") {       // WipeTrans 0..1 (or percent) moves an edge across the picture at Angle degrees (Direction flips it); Softness in pixels of 1080
        if (!need(1)) return 0;
        out[0] = 15;
        static const float kDirAngle[4] = {180.0f, 0.0f, 90.0f, -90.0f};      // Direction: 0 right to left, 1 left to right, 2 up, 3 down, 4 use the Angle
        const int dirType = int(n.Get("Direction", 0.0f) + 0.5f);
        const float a = (dirType >= 0 && dirType < 4 ? kDirAngle[dirType] : n.Get("Angle", 30.0f)) * 3.14159265f / 180.0f;
        v4(1, (std::min)((std::max)(Level(n.Get("WipeTrans", 0.0f)), 0.0f), 1.0f), n.Get("Softness", 10.0f) / 1080.0f, std::cos(a), std::sin(a));
        return count;
    }
    if (t == "Over" || t == "Composite") {
        if (!need(2)) return 0;
        out[0] = 5;
        v4(1, n.Get("Opacity", 1.0f), n.Get("FGType", 1.0f), 0, 0);
        v4(2, n.Get("R", 0.0f), n.Get("G", 0.0f), n.Get("B", 0.0f), 0);
        return count;
    }
    if (t == "LensFlare") {      // the preset picture (.pic) is not read: a procedural flare (core, ghosts, glow, star) stands in; see fx_pixel.frag
        if (!need(10)) return 0;
        out[0] = 13;
        const float kW = 1920.0f, kH = 1080.0f, kRad = 3.14159265f / 180.0f;
        const bool on = n.Get("Flare", 1.0f) != 0.0f;
        v4(1, on ? n.Get("Intensity", 1.0f) : 0.0f, n.Get("FlareScale", 1.0f), n.Get("FlareAspect", 1.0f), n.Get("CompMode", 1.0f));
        v4(2, n.Get("Star", 0.0f), n.Get("StarRays", 4.0f), n.Get("StarRaysLen", 0.4f), n.Get("StarRaysThick", 0.1f));
        v4(3, n.Get("StarRot", 0.0f) * kRad, n.Get("StarBri", 1.0f), n.Get("Glow", 0.0f), n.Get("GlowSize", 0.5f));
        int mask = 0;
        const char* sfx[3] = {"", "#1", "#2"};
        for (int i = 0; i < 3; ++i) {
            const std::string k = std::string(sfx[i]);
            if (n.Get(("Light" + std::to_string(i + 1)).c_str(), i == 0 ? 1.0f : 0.0f) != 0.0f) mask |= 1 << i;
            static const float dr[3][5] = {{1, 1, 1, 480, 324}, {1, 1, 0.8f, 240, 162}, {0.8f, 0.8f, 1, 360, 243}};
            v4(5 + 2 * i, n.Get(("R" + k).c_str(), dr[i][0]), n.Get(("G" + k).c_str(), dr[i][1]), n.Get(("B" + k).c_str(), dr[i][2]), 0);
            v4(6 + 2 * i, n.Get(("posx" + k).c_str(), dr[i][3]) / kW, n.Get(("posy" + k).c_str(), dr[i][4]) / kH, 0, 0);
        }
        v4(4, n.Get("GlowBri", 1.0f), n.Get("GlowFallOff", 1.0f), float(mask), 0);
        return count;
    }
    if (t == "SwapComponent") {
        if (!need(1)) return 0;
        out[0] = 16;
        v4(1, float(ChannelOf(n.Get("Red", 1.0f))), float(ChannelOf(n.Get("Green", 2.0f))), float(ChannelOf(n.Get("Blue", 4.0f))), float(ChannelOf(n.Get("Alpha", 8.0f))));
        return count;
    }
    if (t == "Log2Lin" || t == "Lin2Log") {
        if (!need(2)) return 0;
        out[0] = t == "Log2Lin" ? 17.0f : 18.0f;
        v4(1, n.Get("Gamma", 1.7f), n.Get("FilmGamma", 0.6f), n.Get("refblack", 95.0f), n.Get("refwhite", 685.0f));
        v4(2, CineonOffset(n), 0, 0, 0);
        return count;
    }
    if (t == "LumaExtract" || t == "ChromaExtract" || t == "ColorExtract" || t == "HueExtract") {      // the alpha from the luminance, the chroma, the likeness to a colour or to its hue, through the graph
        const char* graph = t == "LumaExtract" ? "LumaGraph" : t == "ChromaExtract" ? "ChromaGraph" : "Graph";
        const std::vector<float>* c = CurveOf(n, graph);
        if (!need(2 + (c ? 16 : 0))) return 0;
        out[0] = 19;
        v4(1, t == "LumaExtract" ? 0.0f : t == "ChromaExtract" ? 1.0f : t == "ColorExtract" ? 2.0f : 3.0f, n.Get("PreMultiplyRGB", 0.0f) != 0.0f ? 1.0f : 0.0f, c ? 1.0f : 0.0f, 0);
        v4(2, n.Get("R", 0.0f), n.Get("G", 0.0f), n.Get("B", 1.0f), 0);
        if (c) std::memcpy(out + 4 * 3, c->data(), 64 * sizeof(float));
        return count;
    }
    if (t == "Cutout") { if (!need(1)) return 0; out[0] = 20; v4(1, n.Get("PreMultiplyRGB", 0.0f) != 0.0f ? 1.0f : 0.0f, 0, 0, 0); return count; }
    if (t == "PreMultiply") { if (!need(1)) return 0; out[0] = 21; v4(1, n.Get("Operation", 0.0f), 0, 0, 0); return count; }
    if (t == "FadeColor") { if (!need(1)) return 0; out[0] = 12; v4(1, n.Get("R", 0.0f), n.Get("G", 0.0f), n.Get("B", 0.0f), n.Get("FadeUpDown", 0.0f) != 0.0f ? 1.0f - n.Get("FadeLevel", 0.0f) : n.Get("FadeLevel", 0.0f)); return count; }      // FadeUpDown: 0 up, 1 down (the level runs the other way: a model)
    if (t == "Tint") { if (!need(1)) return 0; out[0] = 6; v4(1, n.Get("R", 1.0f), n.Get("G", 0.0f), n.Get("B", 0.0f), n.Get("MixLevel", 1.0f)); return count; }
    // a curve is 16 vec4s (64 floats); the curves of an operator follow its other settings, in the order of the bits of a mask vec4
    auto curves = [&](const char* const* names, int count, int maskAt, int firstAt, float* outMask) -> int {
        int mask = 0, at = firstAt;
        for (int i = 0; i < count; ++i) {
            const std::vector<float>* c = CurveOf(n, names[i]);
            if (!c) continue;
            mask |= 1 << i;
            if (cap >= at + 16) std::memcpy(out + 4 * at, c->data(), 64 * sizeof(float));
            at += 16;
        }
        v4(maskAt, float(mask), 0, 0, 0);
        (void)outMask;
        return at;
    };
    static const char* const hsvNames[6] = {"RGraph", "GGraph", "BGraph", "LGraph", "HueGraph", "SaturationGraph"};
    static const char* const rgbNames[3] = {"RedGraph", "GreenGraph", "BlueGraph"};
    static const char* const lumaNames[1] = {"LumaGraph"};
    static const char* const cmyNames[3] = {"CyanGraph", "MagentaGraph", "YellowGraph"};
    if (t == "HSVAdjust") {
        int used = 0;
        for (int i = 0; i < 6; ++i) if (CurveOf(n, hsvNames[i])) ++used;
        if (!need(4 + 16 * used)) return 0;
        out[0] = 7;
        v4(1, n.Get("RGamma", 1.0f), n.Get("GGamma", 1.0f), n.Get("BGamma", 1.0f), 0);
        v4(2, n.Get("RGain", 1.0f), n.Get("GGain", 1.0f), n.Get("BGain", 1.0f), 0);
        v4(3, n.Get("ROffset", 0.0f), n.Get("GOffset", 0.0f), n.Get("BOffset", 0.0f), 0);
        curves(hsvNames, 6, 4, 5, nullptr);
        return count;
    }
    struct Simple { const char* type; int kind; const char* const* names; int n; };
    for (const Simple& sm : {Simple{"RGBAdjust", 9, rgbNames, 3}, Simple{"LumaAdjust", 10, lumaNames, 1}, Simple{"CMYAdjust", 11, cmyNames, 3}}) {
        if (t != sm.type) continue;
        int used = 0;
        for (int i = 0; i < sm.n; ++i) if (CurveOf(n, sm.names[i])) ++used;
        if (!need(1 + 16 * used)) return 0;
        out[0] = float(sm.kind);
        curves(sm.names, sm.n, 1, 2, nullptr);
        return count;
    }
    if (t == "ColorCorrect") {
        float sets[4][48];
        int mask = 0, size = 2;
        std::vector<int> curveCount(4, 0);
        for (int i = 0; i < 4; ++i) if (PackCcSet(n, i, sets[i])) {
            mask |= 1 << i;
            const std::vector<float>* c[4];
            CcCurves(n, i, c);
            for (int k = 0; k < 4; ++k) if (c[k]) ++curveCount[i];
            size += 13 + 16 * curveCount[i];
        }
        const std::vector<float>* region[3];
        const bool regions = (mask & 14) != 0 && CcRegions(n, region);
        if (regions) size += 48;
        if (!need(size - 1)) return 0;
        out[0] = 8;
        v4(1, float(mask), regions ? 1.0f : 0.0f, 0, 0);
        int at = 2;
        for (int i = 0; i < 4; ++i) {
            if (!(mask & (1 << i))) continue;
            std::memcpy(out + 4 * at, sets[i], sizeof sets[i]);
            at += 12;
            const std::vector<float>* c[4];
            CcCurves(n, i, c);
            int cm = 0, ca = at + 1;
            for (int k = 0; k < 4; ++k) if (c[k]) { cm |= 1 << k; std::memcpy(out + 4 * ca, c[k]->data(), 64 * sizeof(float)); ca += 16; }
            v4(at, float(cm), 0, 0, 0);
            at = ca;
        }
        if (regions) for (int k = 0; k < 3; ++k) { std::memcpy(out + 4 * at, region[k]->data(), 64 * sizeof(float)); at += 16; }
        return count;
    }
    return 0;
}

// ---- compiling ------------------------------------------------------------------------------------------------------------------

Plan Compile(const Graph& g, const PlanLimits& limits) {
    Plan p;
    const int n = int(g.nodes.size());
    if (g.output < 0) return p;                                   // nothing to show: black
    if (g.output >= n) { p.error = "the output node does not exist"; return p; }

    std::set<int> reported;
    // Follows nodes that are bypassed (inactive, or not an operator the viewport knows) to the one whose picture is really used.
    auto resolve = [&](int id, int& out) -> bool {
        int steps = 0;
        while (id >= 0) {
            if (id >= n) { p.error = "a link points at a node that does not exist"; return false; }
            const Node& nd = g.nodes[id];
            const OpDef* d = FindOp(nd.type);
            const bool known = d && (!d->supported || d->supported(nd));
            if (nd.active && known) break;
            if (nd.active && !known && reported.insert(id).second) p.skipped.push_back(nd.type);
            id = nd.inputs.empty() ? -1 : nd.inputs[0];
            if (++steps > n) { p.error = "the graph has a loop"; return false; }
        }
        out = id;
        return true;
    };

    std::vector<int> state(n, 0), order;
    std::set<int> noted;
    std::function<bool(int)> visit = [&](int id) -> bool {
        if (state[id] == 2) return true;
        if (state[id] == 1) { p.error = "the graph has a loop"; return false; }
        state[id] = 1;
        const Node& nd = g.nodes[id];
        const OpDef* d = FindOp(nd.type);
        for (int port = 0; port < d->inputs; ++port) {
            int r = -1;
            if (!resolve(port < int(nd.inputs.size()) ? nd.inputs[port] : -1, r)) return false;
            if (r >= 0 && !visit(r)) return false;
        }
        for (int port = d->inputs; port < int(nd.inputs.size()); ++port) {
            if (port == 1 && nd.type == "DepthOfField") continue;      // its Z Depth input: the viewport has its own depth
            if (port == d->inputs && d->kind == Kind::Pixel && nd.inputs[port] >= 0) {     // "Obey Matte" of a per-pixel operator: applied (the effect only where the matte is)
                int r = -1;
                if (!resolve(nd.inputs[port], r)) return false;
                if (r >= 0 && !visit(r)) return false;
                continue;
            }
            if (nd.inputs[port] >= 0 && noted.insert(id).second) p.notes.push_back(nd.type + ": the matte input is not applied");
        }
        state[id] = 2;
        order.push_back(id);
        return true;
    };

    int result = -1;
    if (!resolve(g.output, result)) return p;
    if (result >= 0 && !visit(result)) return p;
    p.result = result;

    // runs of Pixel nodes become one operation each (as Blender's pixel compile unit); anything else stands alone
    Operation cur;
    std::set<int> inRun;
    auto flush = [&]() {
        if (!cur.nodes.empty()) p.operations.push_back(cur);
        cur = Operation();
        inRun.clear();
    };
    auto outside = [&](const std::vector<int>& ins) {          // how many of these would be new inputs of the current run
        std::set<int> fresh;
        for (int u : ins) if (!inRun.count(u) && std::find(cur.inputs.begin(), cur.inputs.end(), u) == cur.inputs.end()) fresh.insert(u);
        return int(fresh.size());
    };
    for (int id : order) {
        const Node& nd = g.nodes[id];
        const OpDef* d = FindOp(nd.type);
        if (d->kind == Kind::Source) continue;
        std::vector<int> ins;
        for (int port = 0; port < d->inputs; ++port) {
            int r = -1;
            resolve(port < int(nd.inputs.size()) ? nd.inputs[port] : -1, r);
            ins.push_back(r);
        }
        if (d->kind == Kind::Pixel && int(nd.inputs.size()) > d->inputs && nd.inputs[d->inputs] >= 0) {      // the Obey Matte input, after the picture inputs
            int r = -1;
            resolve(nd.inputs[d->inputs], r);
            if (r >= 0) ins.push_back(r);
        }
        if (d->kind != Kind::Pixel) flush();
        else if (!cur.nodes.empty() && (int(cur.inputs.size()) + outside(ins) > limits.maxRunInputs || int(cur.nodes.size()) >= limits.maxRunNodes)) flush();
        cur.nodes.push_back(id);
        cur.nodeInputs.push_back(ins);
        for (int u : ins) if (!inRun.count(u) && std::find(cur.inputs.begin(), cur.inputs.end(), u) == cur.inputs.end()) cur.inputs.push_back(u);
        inRun.insert(id);
        if (d->kind != Kind::Pixel) flush();
    }
    flush();

    // outputs: the nodes whose pictures leave their run
    std::vector<int> opOf(n, -1);
    for (size_t i = 0; i < p.operations.size(); ++i) for (int id : p.operations[i].nodes) opOf[id] = int(i);
    std::vector<char> used(n, 0);
    for (size_t i = 0; i < p.operations.size(); ++i)
        for (const std::vector<int>& ins : p.operations[i].nodeInputs)
            for (int u : ins) if (u >= 0 && opOf[u] >= 0 && opOf[u] != int(i)) used[u] = 1;
    if (result >= 0) used[result] = 1;
    for (Operation& op : p.operations) for (int id : op.nodes) if (used[id]) op.outputs.push_back(id);
    return p;
}

void EvalPixel(const Graph& g, const Operation& op, const float* const* in, float* const* out) {
    static const float black[4] = {0, 0, 0, 0};
    std::vector<std::pair<int, std::array<float, 4>>> local;
    auto fetch = [&](int u) -> const float* {
        if (u < 0) return black;
        for (auto& l : local) if (l.first == u) return l.second.data();
        for (size_t i = 0; i < op.inputs.size(); ++i) if (op.inputs[i] == u) return in[i];
        return black;
    };
    for (size_t k = 0; k < op.nodes.size(); ++k) {
        const Node& nd = g.nodes[op.nodes[k]];
        const OpDef* d = FindOp(nd.type);
        const float* ptrs[4] = {black, black, black, black};
        for (int port = 0; port < d->inputs && port < 4; ++port) ptrs[port] = fetch(op.nodeInputs[k][port]);
        std::array<float, 4> r{};
        d->eval(ptrs, nd, r.data());
        local.emplace_back(op.nodes[k], r);
    }
    for (size_t i = 0; i < op.outputs.size(); ++i) {
        const float* v = fetch(op.outputs[i]);
        for (int c = 0; c < 4; ++c) out[i][c] = v[c];
    }
}

// ---- running --------------------------------------------------------------------------------------------------------------------

Evaluator::~Evaluator() { Trim(); }

int Evaluator::Acquire(int w, int h) {
    std::vector<int>& list = free_[{w, h}];
    int image;
    if (!list.empty()) {
        image = list.back();
        list.pop_back();
        ++stats_.reused;
    } else {
        image = backend_.Create(w, h);
        size_[image] = {w, h};
        ++stats_.created;
    }
    ++live_;
    stats_.peakLive = (std::max)(stats_.peakLive, live_);
    return image;
}

void Evaluator::Give(int image) {
    auto it = size_.find(image);
    if (it == size_.end()) return;
    free_[it->second].push_back(image);
    --live_;
}

void Evaluator::Trim() {
    for (auto& f : free_) for (int image : f.second) { backend_.Destroy(image); size_.erase(image); }
    free_.clear();
}

int Evaluator::pooled() const {
    int c = 0;
    for (const auto& f : free_) c += int(f.second.size());
    return c;
}

void Evaluator::Release(const Result& r) {
    if (r.owned && r.image >= 0) Give(r.image);
}

Result Evaluator::Run(const Graph& g, const Plan& plan, const std::map<int, int>& sources, int w, int h) {
    if (!plan.error.empty()) return Result();
    std::map<int, int> image, refs;
    for (const Operation& op : plan.operations) for (int u : op.inputs) if (u >= 0) ++refs[u];
    int black = -1;
    auto blackImage = [&]() {
        if (black < 0) {
            black = Acquire(w, h);
            const float zero[4] = {0, 0, 0, 0};
            backend_.Clear(black, zero);
        }
        return black;
    };
    for (const Operation& op : plan.operations) {
        std::vector<int> ins, outs;
        for (int u : op.inputs) {
            if (u < 0) ins.push_back(blackImage());
            else {
                auto s = sources.find(u);
                ins.push_back(s != sources.end() ? s->second : image.at(u));
            }
        }
        for (int o : op.outputs) {
            const int img = Acquire(w, h);
            image[o] = img;
            outs.push_back(img);
        }
        backend_.Run(g, op, ins, outs);
        ++stats_.operations;
        for (int u : op.inputs) {
            if (u < 0 || sources.count(u) || u == plan.result) continue;
            if (--refs[u] == 0) { Give(image.at(u)); image.erase(u); }
        }
    }
    if (black >= 0) Give(black);
    Result r;
    if (plan.result < 0) {
        r.image = Acquire(w, h);
        const float zero[4] = {0, 0, 0, 0};
        backend_.Clear(r.image, zero);
        r.owned = true;
    } else if (sources.count(plan.result)) {
        r.image = sources.at(plan.result);
    } else {
        r.image = image.at(plan.result);
        r.owned = true;
    }
    return r;
}

// ---- the text of a read FX Tree (fx_tree.cpp has the script that makes it) ---------------------------------------------------------

static std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t from = 0;
    for (;;) {
        const size_t at = s.find(sep, from);
        if (at == std::string::npos) { out.push_back(s.substr(from)); break; }
        out.push_back(s.substr(from, at - from));
        from = at + 1;
    }
    return out;
}

static std::string Lower(std::string s) { for (char& c : s) c = char(std::tolower((unsigned char)c)); return s; }

bool ParseTreeText(const std::string& text, const std::string& output, fx::Graph& graph, std::string& error, const std::string& preferred) {
    graph = fx::Graph();
    std::vector<std::vector<int>> links;
    std::vector<std::string> names;
    for (const std::string& line : Split(text, '\n')) {
        if (line.empty()) continue;
        const std::vector<std::string> f = Split(line, '\t');
        if (f.size() < 6 || f[0] != "N") { error = "unexpected line in the FX tree text"; return false; }
        const size_t index = size_t(std::atoi(f[1].c_str()));
        if (index != graph.nodes.size()) { error = "operators out of order in the FX tree text"; return false; }
        fx::Node node;
        node.type = f[2];
        const std::string lname = Lower(f[3]);
        if ((node.type == "ClipInOp" || node.type == "FileInputOp") && lname.find("viewport") != std::string::npos) node.type = "Viewport";
        std::vector<int> in;
        if (!f[4].empty()) for (const std::string& k : Split(f[4], ',')) in.push_back(std::atoi(k.c_str()));
        node.inputs = in;
        for (const std::string& kv : Split(f[5], ';')) {
            const size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            if (kv.compare(0, eq, "@note") == 0) continue;
            if (kv.compare(0, eq, "@file") == 0) {       // an image clip's file: ';' and '%' are escaped as %3B and %25
                std::string v = kv.substr(eq + 1), r;
                for (size_t i = 0; i < v.size(); ++i) {
                    if (v[i] == '%' && i + 2 < v.size() + 0 && v.compare(i, 3, "%3B") == 0) { r += ';'; i += 2; }
                    else if (v[i] == '%' && v.compare(i, 3, "%25") == 0) { r += '%'; i += 2; }
                    else r += v[i];
                }
                node.file = r;
                continue;
            }
            if (kv[eq + 1] == '@') {         // a curve: "id" (the default) or 64 samples
                if (kv.compare(eq + 2, 2, "id") == 0) continue;
                std::vector<float> samples;
                for (const std::string& v : Split(kv.substr(eq + 2), ',')) samples.push_back(float(std::atof(v.c_str())));
                if (samples.size() == 64) node.curves[kv.substr(0, eq)] = samples;
                continue;
            }
            node.params[kv.substr(0, eq)] = float(std::atof(kv.c_str() + eq + 1));
        }
        auto a = node.params.find("Active");
        node.active = a == node.params.end() || a->second != 0.0f;
        names.push_back(f[3]);
        graph.nodes.push_back(std::move(node));
    }
    // no input operator is named for the viewport: the tree's first input operator (its picture) stands for it
    {
        bool any = false;
        for (const fx::Node& n : graph.nodes) if (n.type == "Viewport") any = true;
        // an input without a picture file of its own (a pass that is not rendered, a clip) stands for the viewport; a pass input first
        if (!any) for (fx::Node& n : graph.nodes) if (n.type == "FileInputOp" && n.file.empty()) { n.type = "Viewport"; any = true; break; }
        if (!any) for (fx::Node& n : graph.nodes) if (n.type == "ClipInOp" && n.file.empty()) { n.type = "Viewport"; any = true; break; }
        if (!any) for (fx::Node& n : graph.nodes) if (n.type == "FileInputOp" || n.type == "ClipInOp") { n.type = "Viewport"; break; }
        for (fx::Node& n : graph.nodes) if ((n.type == "ClipInOp" || n.type == "FileInputOp") && !n.file.empty()) n.type = "ImageInput";      // the others are pictures of their own
    }
    // a node that appears only as a viewport source has no inputs to follow; the output is the named operator or the last unused one
    int out = -1;
    if (!output.empty()) {
        for (size_t i = 0; i < names.size(); ++i) if (names[i] == output) out = int(i);
        if (out < 0) { error = "no operator named " + output + " in the tree"; return false; }
    } else {
        // how many operators lie between a node and the viewport picture (-1: it is not connected to it); loops count as not connected
        const int n = int(graph.nodes.size());
        std::vector<int> depth(n, -2);
        std::function<int(int)> dist = [&](int i) -> int {
            if (i < 0 || i >= n) return -1;
            if (depth[i] == -3) return -1;
            if (depth[i] != -2) return depth[i];
            depth[i] = -3;
            int best = -1;
            if (graph.nodes[i].type == "Viewport") best = 0;
            else for (int u : graph.nodes[i].inputs) { const int d = dist(u); if (d >= 0) best = (std::max)(best, d + 1); }
            return depth[i] = best;
        };
        std::vector<char> used(n, 0);
        for (const fx::Node& nd : graph.nodes) for (int u : nd.inputs) if (u >= 0 && u < n) used[u] = 1;
        if (!preferred.empty()) {          // the clicked operator, when its picture comes from the viewport
            for (int i = 0; i < n; ++i) if (names[i] == preferred && dist(i) >= 0) out = i;
        }
        auto joins = [&](int i) { int c = 0; for (int u : graph.nodes[i].inputs) if (u >= 0) ++c; return c; };     // an operator that joins two pictures beats the clip's own output
        int bestDepth = 0;
        const bool chosen = out >= 0;
        for (int i = 0; i < n && !chosen; ++i) {       // the end of the longest chain that starts at the viewport; on a tie the tree's own output operator, else the later one
            if (used[i]) continue;
            const int d = dist(i);
            if (d <= 0) continue;
            const bool tie = d == bestDepth && out >= 0;
            if (d > bestDepth || (tie && !(graph.nodes[out].type == "ClipOutOp" && graph.nodes[i].type != "ClipOutOp" && joins(i) < 2))) { bestDepth = d; out = i; }
        }
        if (out < 0) {                      // nothing is connected to the viewport: the old rule
            for (int i = 0; i < n && out < 0; ++i) if (graph.nodes[i].type == "ClipOutOp") out = i;
            for (int i = 0; i < n && out < 0; ++i) if (!used[i]) out = i;
            for (int i = n - 1; i >= 0 && out < 0; --i) if (!used[i]) out = i;
        }
    }
    graph.output = out;
    return true;
}

}  // namespace fx
