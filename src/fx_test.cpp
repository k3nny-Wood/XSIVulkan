// Checks the FX graph evaluator (fx_graph.cpp) with a backend made of plain arrays: order, fusing, bypass, black inputs, loops,
// reference counting and the pool, and pixel values against formulas written out again here.   fx_test.exe
#include "fx_graph.h"
#include <cmath>
#include <cstdio>
#include <set>

static int g_failures = 0;
static void Check(bool ok, const char* what) {
    if (!ok) { ++g_failures; printf("FAIL: %s\n", what); } else printf("ok   %s\n", what);
}

struct Img { int w, h; std::vector<float> px; };

class CpuBackend : public fx::Backend {
public:
    std::vector<Img> images;
    std::vector<char> alive;
    int runs = 0, fusedRuns = 0;
    int Create(int w, int h) override {
        images.push_back({w, h, std::vector<float>(size_t(w) * h * 4, 0.0f)});
        alive.push_back(1);
        return int(images.size()) - 1;
    }
    void Destroy(int i) override { alive[i] = 0; images[i].px.clear(); }
    void Clear(int i, const float c[4]) override { for (size_t k = 0; k < images[i].px.size(); ++k) images[i].px[k] = c[k % 4]; }
    int living() const { int c = 0; for (char a : alive) c += a; return c; }
    void Run(const fx::Graph& g, const fx::Operation& op, const std::vector<int>& in, const std::vector<int>& out) override {
        ++runs;
        if (op.fused()) ++fusedRuns;
        const int w = images[out[0]].w, h = images[out[0]].h;
        if (g.nodes[op.nodes[0]].type == "GaussianBlur") {     // the test's blur: 3x3 average, edges clamped
            const Img& src = images[in[0]];
            Img& dst = images[out[0]];
            for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) for (int c = 0; c < 4; ++c) {
                float s = 0;
                for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = (std::min)((std::max)(x + dx, 0), w - 1), yy = (std::min)((std::max)(y + dy, 0), h - 1);
                    s += src.px[(size_t(yy) * w + xx) * 4 + c];
                }
                dst.px[(size_t(y) * w + x) * 4 + c] = s / 9.0f;
            }
            return;
        }
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            std::vector<const float*> ip;
            for (int i : in) ip.push_back(&images[i].px[(size_t(y) * w + x) * 4]);
            std::vector<float*> op2;
            for (int o : out) op2.push_back(&images[o].px[(size_t(y) * w + x) * 4]);
            fx::EvalPixel(g, op, ip.data(), op2.data());
        }
    }
};

static const int W = 8, H = 6;
static void Gradient(Img& im) {
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        float* p = &im.px[(size_t(y) * W + x) * 4];
        p[0] = 0.1f + x / 10.0f; p[1] = 0.05f + y / 8.0f; p[2] = 0.25f + (x + y) / 40.0f; p[3] = 1.0f;
    }
}
static bool Near(const Img& a, const std::vector<float>& want, float eps = 1e-5f) {
    if (a.px.size() != want.size()) return false;
    for (size_t i = 0; i < want.size(); ++i) if (std::fabs(a.px[i] - want[i]) > eps) return false;
    return true;
}
static std::vector<float> Map(const Img& a, float (*f)(float, int)) {
    std::vector<float> r(a.px.size());
    for (size_t i = 0; i < r.size(); ++i) r[i] = f(a.px[i], int(i % 4));
    return r;
}
static std::vector<float> Blur3(const std::vector<float>& s) {
    std::vector<float> d(s.size());
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) for (int c = 0; c < 4; ++c) {
        float t = 0;
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx)
            t += s[(size_t((std::min)((std::max)(y + dy, 0), H - 1)) * W + (std::min)((std::max)(x + dx, 0), W - 1)) * 4 + c];
        d[(size_t(y) * W + x) * 4 + c] = t / 9.0f;
    }
    return d;
}

int main() {
    // 1. a chain of per-pixel nodes is one fused operation, one output image
    {
        CpuBackend be;
        fx::Graph g;
        const int v = g.Add("Viewport");
        const int e = g.Add("Exposure", {v}, {{"stops", 1.0f}});
        const int ga = g.Add("Gamma", {e}, {{"gamma", 2.0f}});
        g.output = g.Add("Invert", {ga}, {{"InvertAlpha", 0.0f}});
        fx::Plan plan = fx::Compile(g);
        Check(plan.error.empty() && plan.operations.size() == 1 && plan.operations[0].fused(), "chain of pixel nodes: one fused operation");
        Check(plan.operations[0].inputs.size() == 1 && plan.operations[0].outputs.size() == 1, "fused run: one input, one output");
        const int src = be.Create(W, H);
        Gradient(be.images[src]);
        fx::Evaluator ev(be);
        fx::Result r = ev.Run(g, plan, {{v, src}}, W, H);
        Check(r.image >= 0 && r.owned, "result is an owned image");
        const std::vector<float> want = Map(be.images[src], [](float c, int ch) { return ch == 3 ? c : 1.0f - std::sqrt(c * 2.0f); });
        Check(Near(be.images[r.image], want), "fused chain: pixels equal the formula");
        Check(ev.stats().peakLive == 1 && ev.stats().created == 1, "fused chain: one image at most");
        ev.Release(r);
        r = ev.Run(g, plan, {{v, src}}, W, H);
        Check(ev.stats().created == 1 && ev.stats().reused == 1, "second frame: the image comes from the pool");
        ev.Release(r);
        ev.Trim();
        Check(be.living() == 1, "trimmed: only the caller's source is left");
    }
    // 2. a blur splits the chain; images are released as soon as their last user has run
    {
        CpuBackend be;
        fx::Graph g;
        const int v = g.Add("Viewport");
        const int e = g.Add("Exposure", {v}, {{"stops", -1.0f}});
        const int b = g.Add("GaussianBlur", {e}, {{"Width", 2.0f}});
        g.output = g.Add("Gamma", {b}, {{"gamma", 2.2f}});
        fx::Plan plan = fx::Compile(g);
        Check(plan.operations.size() == 3 && !plan.operations[0].fused() && !plan.operations[2].fused(), "blur between pixel nodes: three operations");
        const int src = be.Create(W, H);
        Gradient(be.images[src]);
        fx::Evaluator ev(be);
        fx::Result r = ev.Run(g, plan, {{v, src}}, W, H);
        std::vector<float> a = Map(be.images[src], [](float c, int ch) { return ch == 3 ? c : c * 0.5f; });
        a = Blur3(a);
        Img ai{W, H, a};
        const std::vector<float> want = Map(ai, [](float c, int ch) { return ch == 3 ? c : std::pow(c, 1.0f / 2.2f); });
        Check(Near(be.images[r.image], want, 1e-4f), "exposure, blur, gamma: pixels equal the formulas");
        Check(ev.stats().peakLive == 2 && ev.stats().created == 2, "three steps need two images, not three");
        ev.Release(r);
    }
    // 3. two branches of pixel nodes still fuse, and share the viewport once
    {
        CpuBackend be;
        fx::Graph g;
        const int v = g.Add("Viewport");
        const int a = g.Add("Exposure", {v}, {{"stops", 1.0f}});
        const int b = g.Add("Invert", {v}, {{"InvertAlpha", 0.0f}});
        g.output = g.Add("Over", {a, b}, {{"Opacity", 0.5f}});
        fx::Plan plan = fx::Compile(g);
        Check(plan.operations.size() == 1 && plan.operations[0].nodes.size() == 3 && plan.operations[0].inputs.size() == 1, "branches of pixel nodes: one run with one input");
        const int src = be.Create(W, H);
        Gradient(be.images[src]);
        fx::Evaluator ev(be);
        fx::Result r = ev.Run(g, plan, {{v, src}}, W, H);
        bool ok = true;
        for (int i = 0; i < W * H; ++i) {
            const float* s = &be.images[src].px[i * 4];
            const float* o = &be.images[r.image].px[i * 4];
            const float al = 1.0f * 0.5f;     // the foreground's alpha (1, inverted: stays 1) times opacity
            for (int c = 0; c < 3; ++c) {
                const float bg = s[c] * 2.0f, fg = 1.0f - s[c];
                ok = ok && std::fabs(o[c] - (fg * al + bg * (1.0f - al))) < 1e-5f;
            }
        }
        Check(ok, "over of two branches: pixels equal the formula");
        ev.Release(r);
    }
    // 4. a blur on one branch: order and image count
    {
        CpuBackend be;
        fx::Graph g;
        const int v = g.Add("Viewport");
        const int a = g.Add("Exposure", {v}, {{"stops", 1.0f}});
        const int b = g.Add("GaussianBlur", {v});
        g.output = g.Add("Over", {a, b});
        fx::Plan plan = fx::Compile(g);
        Check(plan.operations.size() == 3, "blur on one branch: three operations");
        const int src = be.Create(W, H);
        Gradient(be.images[src]);
        fx::Evaluator ev(be);
        fx::Result r = ev.Run(g, plan, {{v, src}}, W, H);
        Check(ev.stats().peakLive == 3, "branches: exposure and blur results are both alive for the over");
        ev.Release(r);
        Check(ev.pooled() == 3, "all returned to the pool");
    }
    // 5. bypass, unknown operators, missing inputs
    {
        CpuBackend be;
        fx::Graph g;
        const int v = g.Add("Viewport");
        const int off = g.Add("Exposure", {v}, {{"stops", 5.0f}});
        g.nodes[off].active = false;
        const int sw = g.Add("Swirl", {off});
        g.output = g.Add("Gamma", {sw}, {{"gamma", 1.0f}});
        fx::Plan plan = fx::Compile(g);
        Check(plan.skipped.size() == 1 && plan.skipped[0] == "Swirl", "unknown operator is reported");
        Check(plan.operations.size() == 1 && plan.operations[0].nodes.size() == 1 && plan.operations[0].inputs[0] == v, "inactive and unknown nodes are passed through");
        const int src = be.Create(W, H);
        Gradient(be.images[src]);
        fx::Evaluator ev(be);
        fx::Result r = ev.Run(g, plan, {{v, src}}, W, H);
        Check(Near(be.images[r.image], be.images[src].px, 1e-5f), "bypassed chain gives the picture back");
        ev.Release(r);

        fx::Graph m;
        const int mv = m.Add("Viewport");
        m.output = m.Add("Over", {mv, -1});
        plan = fx::Compile(m);
        r = ev.Run(m, plan, {{mv, src}}, W, H);
        Check(Near(be.images[r.image], be.images[src].px, 1e-5f), "over with no foreground: the background");
        ev.Release(r);

        fx::Graph e;
        e.output = -1;
        plan = fx::Compile(e);
        r = ev.Run(e, plan, {}, W, H);
        bool zero = r.owned;
        for (float f : be.images[r.image].px) zero = zero && f == 0.0f;
        Check(zero, "no output: black");
        ev.Release(r);

        fx::Graph d;
        const int dv = d.Add("Viewport");
        d.output = dv;
        plan = fx::Compile(d);
        r = ev.Run(d, plan, {{dv, src}}, W, H);
        Check(r.image == src && !r.owned, "output is the viewport itself: its image, not owned");
    }
    // 6. loops and bad links
    {
        fx::Graph g;
        const int a = g.Add("Invert", {1});
        g.Add("Invert", {a});
        g.output = 1;
        Check(!fx::Compile(g).error.empty(), "a loop is an error");
        fx::Graph b;
        b.Add("Invert", {7});
        b.output = 0;
        Check(!fx::Compile(b).error.empty(), "a link to a missing node is an error");
        CpuBackend be;
        fx::Evaluator ev(be);
        Check(ev.Run(g, fx::Compile(g), {}, W, H).image == -1, "running a failed plan returns nothing");
    }
    // 7. a run with too many inputs is split
    {
        CpuBackend be;
        fx::Graph g;
        const int v0 = g.Add("Viewport"), v1 = g.Add("Viewport"), v2 = g.Add("Viewport");
        const int o1 = g.Add("Over", {v0, v1});
        g.output = g.Add("Over", {o1, v2});
        fx::PlanLimits lim;
        lim.maxRunInputs = 2;
        fx::Plan plan = fx::Compile(g, lim);
        Check(plan.operations.size() == 2, "input limit: the run is split in two");
        fx::Plan whole = fx::Compile(g);
        Check(whole.operations.size() == 1 && whole.operations[0].inputs.size() == 3, "without the limit: one run, three inputs");
        const int s0 = be.Create(W, H), s1 = be.Create(W, H), s2 = be.Create(W, H);
        Gradient(be.images[s0]); Gradient(be.images[s1]); Gradient(be.images[s2]);
        fx::Evaluator ev(be);
        fx::Result a = ev.Run(g, plan, {{v0, s0}, {v1, s1}, {v2, s2}}, W, H);
        std::vector<float> keep = be.images[a.image].px;
        fx::Result b = ev.Run(g, whole, {{v0, s0}, {v1, s1}, {v2, s2}}, W, H);
        Check(Near(be.images[b.image], keep, 1e-6f), "split and whole runs give the same picture");
        ev.Release(a);
        ev.Release(b);
    }
    // 8. a matte input is reported, not applied
    {
        fx::Graph g;
        const int v = g.Add("Viewport");
        const int m = g.Add("Viewport");
        g.output = g.Add("GaussianBlur", {v, m});
        fx::Plan plan = fx::Compile(g);
        Check(plan.notes.size() == 1, "a connected matte port of a neighbourhood operator is noted");
        fx::Graph g2;
        const int v2 = g2.Add("Viewport"), m2 = g2.Add("Viewport");
        g2.output = g2.Add("Exposure", {v2, m2});
        fx::Plan plan2 = fx::Compile(g2);
        Check(plan2.notes.empty() && plan2.operations.size() == 1 && plan2.operations[0].nodeInputs[0].size() == 2, "the matte port of a per-pixel operator is an input of its run");
    }
    // 9. the text of a read FX Tree
    {
        const std::string text =
            "N\t0\tClipInOp\tFromClip_VulkanViewport_png\t\tActive=1;Cnx1Select=1;\n"
            "N\t1\tInvert\tInvert\t0,-1\tActive=1;InvertRGB=1;InvertAlpha=0;\n"
            "N\t2\tGrayscale\tGrayscale\t1\tActive=0;RWeight=0.25;GWeight=0.5;BWeight=0.25;posx=1;posx#1=2;\n"
            "N\t3\tSwirl\tSwirl\t2\tActive=1;\n";
        fx::Graph g;
        std::string err;
        Check(fx::ParseTreeText(text, "", g, err) && g.nodes.size() == 4, "tree text: four operators");
        Check(g.nodes[0].type == "Viewport" && g.nodes[1].type == "Invert", "tree text: the viewport clip becomes the Viewport source");
        Check(g.nodes[1].inputs.size() == 2 && g.nodes[1].inputs[0] == 0 && g.nodes[1].inputs[1] == -1, "tree text: input ports");
        Check(g.nodes[1].Get("InvertAlpha", 9) == 0.0f && g.nodes[2].Get("GWeight", 0) == 0.5f && g.nodes[2].Get("posx#1", 0) == 2.0f, "tree text: parameters");
        Check(!g.nodes[2].active && g.nodes[1].active, "tree text: Active");
        Check(g.output == 3, "tree text: the output is the last operator nothing uses");
        Check(fx::ParseTreeText(text, "Invert", g, err) && g.output == 1, "tree text: a named output");
        Check(!fx::ParseTreeText(text, "Nope", g, err) && !err.empty(), "tree text: an unknown output is an error");
        fx::ParseTreeText(text, "", g, err);
        fx::Plan plan = fx::Compile(g);
        Check(plan.skipped.size() == 1 && plan.skipped[0] == "Swirl" && plan.operations.size() == 1 && plan.operations[0].nodes.size() == 1, "tree text: the unknown Swirl and the inactive Grayscale are passed over");
        Check(!fx::ParseTreeText("junk\n", "", g, err), "tree text: junk is refused");
    }
    {   // the tree's output operator is the output, and the picture goes through it
        const std::string t2 =
            "N\t0\tClipInOp\tVulkanViewport\t\tActive=1;\n"
            "N\t1\tClipOutOp\tClipOut\t0\tActive=1;\n"
            "N\t2\tInvert\tInvert\t0\tActive=1;\n";
        fx::Graph g2;
        std::string e2;
        Check(fx::ParseTreeText(t2, "", g2, e2) && g2.output == 1, "tree text: the output operator is the output");
        CpuBackend be2;
        const int s2 = be2.Create(W, H);
        Gradient(be2.images[s2]);
        fx::Plan p2 = fx::Compile(g2);
        fx::Evaluator ev2(be2);
        fx::Result r2 = ev2.Run(g2, p2, {{0, s2}}, W, H);
        Check(r2.image >= 0 && Near(be2.images[r2.image], be2.images[s2].px, 1e-6f), "an unprocessed viewport through the output operator is unchanged");
        ev2.Release(r2);
    }
    {   // step 3: the colour operators
        auto one = [&](fx::Graph& g, const float rgba[4], float* out) {      // one pixel through the whole graph
            fx::Plan plan = fx::Compile(g);
            const fx::Operation& op = plan.operations[0];
            const float* in[1] = {rgba};
            float* outs[1] = {out};
            fx::EvalPixel(g, op, in, outs);
        };
        const float px[4] = {0.8f, 0.4f, 0.1f, 1.0f};
        float o[4];
        {
            fx::Graph g; const int v = g.Add("Viewport"); g.output = g.Add("ColorCorrect", {v});
            one(g, px, o);
            Check(o[0] == px[0] && o[1] == px[1] && o[2] == px[2] && o[3] == 1.0f, "Color Correct with its defaults changes nothing");
            float prog[4 * 80];
            Check(fx::GpuProgramStep(g.nodes[g.output], prog, 80) == 2, "Color Correct at its defaults is a head and the set mask");
        }
        {
            fx::Graph g; const int v = g.Add("Viewport"); g.output = g.Add("ColorCorrect", {v}, {{"MasterSatLevel", 0.0f}});
            one(g, px, o);
            const float l = 0.8f * 0.3f + 0.4f * 0.59f + 0.1f * 0.11f;
            Check(std::fabs(o[0] - l) < 1e-5f && std::fabs(o[1] - l) < 1e-5f && std::fabs(o[2] - l) < 1e-5f, "Color Correct: no saturation gives the luminance");
        }
        {
            fx::Graph g; const int v = g.Add("Viewport"); g.output = g.Add("ColorCorrect", {v}, {{"MasterRtoR", 0.0f}, {"MasterGtoR", 1.0f}, {"MasterGtoG", 0.0f}, {"MasterRtoG", 1.0f}});
            one(g, px, o);
            Check(std::fabs(o[0] - 0.4f) < 1e-5f && std::fabs(o[1] - 0.8f) < 1e-5f && std::fabs(o[2] - 0.1f) < 1e-5f, "Color Correct: the channel mix can swap red and green");
        }
        {
            fx::Graph g; const int v = g.Add("Viewport"); g.output = g.Add("ColorCorrect", {v}, {{"MasterHueShift", 120.0f}});
            one(g, px, o);
            Check(std::fabs(o[0] - 0.1f) < 1e-4f && std::fabs(o[1] - 0.8f) < 1e-4f && std::fabs(o[2] - 0.4f) < 1e-4f, "Color Correct: a hue shift of 120 degrees turns the channels around");
        }
        {
            fx::Graph g; const int v = g.Add("Viewport"); g.output = g.Add("ColorCorrect", {v}, {{"MasterGain", 1.0f}, {"ShadowOffset", 0.1f}});
            float prog[4 * 80];
            Check(fx::GpuProgramStep(g.nodes[g.output], prog, 80) == 2 + 26 && prog[4] == 3.0f, "Color Correct: two sets are 26 vec4s (12 and a curve mask each) and the mask names them");
            Check(fx::GpuProgramStep(g.nodes[g.output], prog, 20) == 0, "Color Correct: too big for the room it has gives nothing");
        }
        {
            fx::Graph g; const int v = g.Add("Viewport"); g.output = g.Add("HSVAdjust", {v}, {{"RGain", 2.0f}, {"GOffset", 0.1f}, {"BGamma", 2.0f}});
            one(g, px, o);
            Check(std::fabs(o[0] - 1.6f) < 1e-5f && std::fabs(o[1] - 0.5f) < 1e-5f && std::fabs(o[2] - std::sqrt(0.1f)) < 1e-5f, "HSV Adjust: gain, offset and gamma per channel");
        }
        {
            fx::Graph g; const int v = g.Add("Viewport"); g.output = g.Add("FadeColor", {v}, {{"R", 1.0f}, {"G", 1.0f}, {"B", 1.0f}, {"FadeLevel", 0.5f}});
            one(g, px, o);
            Check(std::fabs(o[0] - 0.9f) < 1e-5f && std::fabs(o[1] - 0.7f) < 1e-5f && std::fabs(o[2] - 0.55f) < 1e-5f, "FadeColor: halfway to white");
        }
        {
            fx::Graph g; const int v = g.Add("Viewport"); g.output = g.Add("Tint", {v}, {{"R", 0.0f}, {"G", 1.0f}, {"B", 0.0f}, {"MixLevel", 1.0f}});
            one(g, px, o);
            const float l = 0.8f * 0.3f + 0.4f * 0.59f + 0.1f * 0.11f;
            Check(o[0] == 0.0f && std::fabs(o[1] - l) < 1e-5f && o[2] == 0.0f, "Tint: the luminance in the tint colour");
            g.nodes[g.output].params["TintMode"] = 1.0f;
            fx::Plan plan = fx::Compile(g);
            Check(plan.skipped.size() == 1 && plan.skipped[0] == "Tint" && plan.operations.empty(), "Tint in another mode is passed over and reported");
        }
        {
            fx::Graph g; const int v = g.Add("Viewport"); const int w2 = g.Add("Viewport"); g.output = g.Add("Over", {v, w2}, {{"FGType", 2.0f}, {"R", 1.0f}, {"G", 0.0f}, {"B", 0.0f}, {"Opacity", 0.5f}});
            fx::Plan plan = fx::Compile(g);
            const float clear[4] = {0, 0, 0, 0};
            const float* in[2] = {px, clear};
            float* outs[1] = {o};
            fx::EvalPixel(g, plan.operations[0], in, outs);
            Check(std::fabs(o[0] - 0.9f) < 1e-5f && std::fabs(o[1] - 0.2f) < 1e-5f, "Over on the backing colour where the foreground is empty");
        }
    }
    {   // a new operator that is not connected yet does not take over as the output
        const std::string text =
            "N\t0\tClipInOp\tVulkanViewport\t\tActive=1;\n"
            "N\t1\tInvert\tInvert\t0,-1\tActive=1;\n"
            "N\t2\tGrayscale\tGrayscale\t1\tActive=1;\n"
            "N\t3\tTint\tTint\t-1,-1\tActive=1;\n";
        fx::Graph g;
        std::string err;
        Check(fx::ParseTreeText(text, "", g, err) && g.output == 2, "an unconnected new operator is not the output: the end of the chain from the viewport is");
    }
    {   // the clicked operator is the output when the viewport reaches it
        const std::string text =
            "N\t0\tClipInOp\tVulkanViewport\t\tActive=1;\n"
            "N\t1\tInvert\tInvert\t0,-1\tActive=1;\n"
            "N\t2\tGrayscale\tGrayscale\t1\tActive=1;\n"
            "N\t3\tTint\tTint\t-1,-1\tActive=1;\n";
        fx::Graph g;
        std::string err;
        Check(fx::ParseTreeText(text, "", g, err, "Invert") && g.output == 1, "the clicked operator is the output");
        Check(fx::ParseTreeText(text, "", g, err, "Tint") && g.output == 2, "a clicked operator the viewport does not reach is ignored");
        Check(fx::ParseTreeText(text, "", g, err, "Gone") && g.output == 2, "a clicked operator that is gone is ignored");
        Check(fx::ParseTreeText(text, "Grayscale", g, err, "Invert") && g.output == 2, "an output named in the settings wins over the click");
    }
    {   // curves: FCurve parameters as 64 samples
        std::string ramp, flip;
        for (int i = 0; i < 64; ++i) { ramp += std::to_string(i / 63.0f) + (i < 63 ? "," : ""); flip += std::to_string(1.0f - i / 63.0f) + (i < 63 ? "," : ""); }
        const std::string text =
            "N\t0\tClipInOp\tVulkanViewport\t\tActive=1;\n"
            "N\t1\tRGBAdjust\tRGBAdjust\t0,-1\tRedGraph=@id;GreenGraph=@" + flip + ";BlueGraph=@" + ramp + ";\n";
        fx::Graph g;
        std::string err;
        Check(fx::ParseTreeText(text, "", g, err) && g.nodes[1].curves.size() == 2 && !g.nodes[1].curves.count("RedGraph") && g.nodes[1].curves["GreenGraph"].size() == 64, "tree text: curves are read, the default one is left out");
        const float px[4] = {0.8f, 0.3f, 0.6f, 1.0f};
        const float* in[1] = {px};
        float o[4];
        float* outs[1] = {o};
        fx::Plan plan = fx::Compile(g);
        fx::EvalPixel(g, plan.operations[0], in, outs);
        Check(std::fabs(o[0] - 0.8f) < 1e-5f && std::fabs(o[1] - 0.7f) < 1e-4f && std::fabs(o[2] - 0.6f) < 1e-4f, "RGB Adjust: each channel through its own curve");
        float prog[4 * 80];
        Check(fx::GpuProgramStep(g.nodes[1], prog, 80) == 2 + 32 && prog[4] == 6.0f, "RGB Adjust: two curves are 32 vec4s and the mask names them");
        fx::Graph l;
        l.Add("Viewport");
        std::map<std::string, float> none;
        const int ln = l.Add("LumaAdjust", {0});
        std::vector<float> dbl;
        for (int i = 0; i < 64; ++i) dbl.push_back((std::min)(2.0f * i / 63.0f, 1.0f));
        l.nodes[ln].curves["LumaGraph"] = dbl;
        l.output = ln;
        const float dark[4] = {0.1f, 0.2f, 0.1f, 1.0f};
        const float* in2[1] = {dark};
        fx::Plan lp = fx::Compile(l);
        fx::EvalPixel(l, lp.operations[0], in2, outs);
        Check(std::fabs(o[1] - 0.4f) < 2e-3f && std::fabs(o[0] - 0.2f) < 2e-3f, "Luma Adjust: the luminance doubles and the colour keeps its proportions");
        fx::Graph h;
        h.Add("Viewport");
        const int hn = h.Add("HSVAdjust", {0});
        std::vector<float> zero(64, 0.0f);
        h.nodes[hn].curves["SaturationGraph"] = zero;
        h.output = hn;
        fx::Plan hp = fx::Compile(h);
        fx::EvalPixel(h, hp.operations[0], in, outs);
        Check(std::fabs(o[0] - o[1]) < 1e-4f && std::fabs(o[1] - o[2]) < 1e-4f && std::fabs(o[0] - 0.8f) < 1e-4f, "HSV Adjust: a saturation graph of zero leaves the value (grey)");
    }
    {   // an image clip other than the viewport is a picture of its own, with its file
        const std::string text =
            "N\t0\tFileInputOp\tDefault_Pass_Main\t\tActive=1;\n"
            "N\t1\tClipInOp\tFromClip_a\t\tActive=1;@file=C:\\pics\\a%3Bb.png;\n"
            "N\t2\tComposite\tComposite\t0,1,-1,-1\tActive=1;\n";
        fx::Graph g; std::string err;
        const bool ok = fx::ParseTreeText(text, "", g, err, "");
        Check(ok && g.nodes[0].type == "Viewport" && g.nodes[1].type == "ImageInput" && g.nodes[1].file == "C:\\pics\\a;b.png", "an image clip is an ImageInput with its file; the pass input is the viewport");
    }
    {   // the viewport clip's own ClipOutOp does not win over an operator that takes a second picture
        const std::string text =
            "N\t0\tClipInOp\tFromClip_viewport\t\tActive=1;\n"
            "N\t1\tClipOutOp\tClipOut\t0\tActive=1;\n"
            "N\t2\tClipInOp\tFromClip_b\t\tActive=1;@file=C:\\b.png;\n"
            "N\t3\tDissolve\tDissolve\t0,2,-1\tActive=1;\n";
        fx::Graph g; std::string err;
        Check(fx::ParseTreeText(text, "", g, err, "") && g.output == 3, "the output is the Dissolve, not the viewport clip's ClipOutOp");
    }
    {   // SwapComponent and the Cineon pair
        const float px[4] = {0.8f, 0.4f, 0.1f, 1.0f};
        float o[4];
        const fx::OpDef* swap = fx::FindOp("SwapComponent");
        fx::Node n; n.type = "SwapComponent"; n.params["Red"] = 2.0f; n.params["Green"] = 1.0f;
        const float* in[1] = {px};
        swap->eval(in, n, o);
        Check(o[0] == 0.4f && o[1] == 0.8f && o[2] == 0.1f && o[3] == 1.0f, "SwapComponent: red and green exchanged");
        fx::Node l2; l2.type = "Log2Lin";
        fx::Node l3; l3.type = "Lin2Log";
        const float mid[4] = {0.5f, 0.2f, 0.9f, 1.0f};
        const float* mi[1] = {mid};
        float lin[4], back[4];
        fx::FindOp("Log2Lin")->eval(mi, l2, lin);
        const float* li[1] = {lin};
        fx::FindOp("Lin2Log")->eval(li, l3, back);
        Check(std::fabs(back[0] - 0.5f) < 1e-3f && std::fabs(back[1] - 0.2f) < 1e-3f && std::fabs(back[2] - 0.9f) < 1e-3f && lin[0] < 0.5f, "Lin2Log undoes Log2Lin");
    }
    printf(g_failures ? "%d FAILED\n" : "fx tests: OK\n", g_failures);
    return g_failures ? 1 : 0;
}
