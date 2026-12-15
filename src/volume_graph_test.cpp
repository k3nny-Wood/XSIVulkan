// Checks the density evaluator: Cycles' noise values (reference numbers from Cycles' own code), the nodes' arithmetic, the grid.
#include "volume_graph.h"
#include <array>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <memory>
using namespace volgraph;
static int failures = 0;
static void Check(bool ok, const char* what) { printf(ok ? "ok   %s\n" : "FAIL %s\n", what); if (!ok) ++failures; }

// Cycles' hashes, against values its own renders showed (hash of "name_count" for an object's random number)
// Volume Scatter plus Volume Absorption, and a Mix of the two, as Cycles adds them up
static void Closures() {
    using namespace volgraph;
    Graph g;
    Closure scatter, absorb;
    scatter.density.value = {2, 2, 2}; scatter.colour.value = {0.5f, 0.25f, 0.0f};
    absorb.what = Closure::Absorption; absorb.density.value = {4, 4, 4}; absorb.colour.value = {1.0f, 0.5f, 0.0f};
    g.closures = {scatter, absorb};
    g.Prepare();
    const float low[3] = {0, 0, 0}, size[3] = {1, 1, 1};
    std::vector<float> d, c, e, a;
    Bake(g, low, size, 1, 1, 1, d, &c, &e, &a);
    // scattering (1, 0.5, 0), absorption (0, 2, 4)
    Check(std::fabs(d[0] - 4.0f) < 1e-5f, "summed volume: density is the largest extinction");
    Check(std::fabs(c[0] * d[0] - 1.0f) < 1e-5f && std::fabs(c[1] * d[0] - 0.5f) < 1e-5f, "summed volume: scattering");
    Check(std::fabs(a[1] * d[0] - 2.0f) < 1e-5f && std::fabs(a[2] * d[0] - 4.0f) < 1e-5f && a[0] == 0.0f, "summed volume: absorption");
    Input fac; fac.value = {0.25f, 0.25f, 0.25f};
    g.closures[0].mix = {{fac, true}};
    g.closures[1].mix = {{fac, false}};
    Bake(g, low, size, 1, 1, 1, d, &c, &e, &a);
    Check(std::fabs(c[0] * d[0] - 0.75f) < 1e-5f && std::fabs(a[2] * d[0] - 1.0f) < 1e-5f, "mixed volume: shares by the factor");
}

// Fresnel and Layer Weight against the angle of view
static void Angles() {
    using namespace volgraph;
    Graph g;
    Node fresnel, layer;
    fresnel.kind = ViewAngle; fresnel.mode = "fresnel"; fresnel.in[0].value = {1.5f, 1.5f, 1.5f};
    layer.kind = ViewAngle; layer.mode = "layer"; layer.in[0].value = {0.5f, 0.5f, 0.5f};
    g.nodes = {fresnel, layer};
    g.Prepare();
    Input a, b;
    a.node = 0; a.output = "fac"; b.node = 1; b.output = "facing";
    const float zero[3] = {0, 0, 0};
    float out[3];
    Surface(g, a, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(std::fabs(out[0] - 0.04f) < 1e-4f, "Fresnel face on");
    Surface(g, a, zero, zero, zero, true, out, nullptr, 0.0f);
    Check(std::fabs(out[0] - 1.0f) < 1e-4f, "Fresnel at grazing");
    Surface(g, b, zero, zero, zero, true, out, nullptr, 0.25f);
    Check(std::fabs(out[0] - 0.75f) < 1e-5f, "Layer Weight facing");
    Check(UsesView(g, a) && OnlyView(g, a) && !Uses3D(g, a), "Fresnel depends on the view alone");
}

// Wavelength, Vector Transform and Normal
static void PathAndTime() {
    using namespace volgraph;
    Graph g;
    g.nodes.resize(4);
    g.nodes[3].kind = NoData; g.nodes[3].p[0] = 0.5f;
    g.nodes[0].kind = LightPath;
    g.nodes[1].kind = SceneTime; g.nodes[1].p[0] = 2.0f; g.nodes[1].p[1] = 50.0f;
    g.nodes[2].kind = PassFirst; g.nodes[2].in[0].value = {7, 7, 7};
    g.Prepare();
    const float zero[3] = {0, 0, 0};
    float out[3];
    Surface(g, {0, "iscameraray", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 1.0f, "Light Path: Is Camera Ray");
    Surface(g, {0, "isshadowray", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 0.0f, "Light Path: Is Shadow Ray");
    Surface(g, {1, "frame", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 50.0f, "Scene Time: frame");
    Surface(g, {1, "seconds", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 2.0f, "Scene Time: seconds");
    Surface(g, {2, "linear", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 7.0f, "Light Falloff: strength passes");
    Surface(g, {3, "random", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 0.5f, "Particle Info: random");
    Surface(g, {3, "index", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 0.0f, "Particle Info: the rest 0");
}

// A stand-in for a mesh: a wall at x = 3, facing -x
struct Wall : volgraph::RayCaster {
    bool Cast(const float p[3], const float d[3], float length, float& distance, float hit[3], float normal[3]) const override {
        if (d[0] <= 0.0f) return false;
        const float t = (3.0f - p[0]) / d[0];
        if (t <= 0.0f || t >= length) return false;
        distance = t;
        for (int k = 0; k < 3; ++k) hit[k] = p[k] + d[k] * t;
        normal[0] = -1.0f; normal[1] = normal[2] = 0.0f;
        return true;
    }
};
static void RaycastNode() {
    using namespace volgraph;
    Graph g;
    g.nodes.resize(1);
    g.nodes[0].kind = Raycast;
    g.nodes[0].in[0].value = {0, 1, 2}; g.nodes[0].in[1].value = {1, 0, 0}; g.nodes[0].in[2].value = {5, 5, 5};
    g.Prepare();
    const float zero[3] = {0, 0, 0};
    float out[3];
    Wall wall;
    SetRayCaster(&wall);
    Surface(g, {0, "ishit", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 1.0f, "Raycast: a hit");
    Surface(g, {0, "hitdistance", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(std::fabs(out[0] - 3.0f) < 1e-5f, "Raycast: the distance");
    Surface(g, {0, "hitposition", {}}, zero, zero, zero, false, out, nullptr, 1.0f);
    Check(std::fabs(out[0] - 3.0f) < 1e-5f && std::fabs(out[1] - 1.0f) < 1e-5f && std::fabs(out[2] - 2.0f) < 1e-5f, "Raycast: the position");
    Surface(g, {0, "hitnormal", {}}, zero, zero, zero, false, out, nullptr, 1.0f);
    Check(out[0] == -1.0f, "Raycast: the normal");
    g.nodes[0].in[2].value = {2, 2, 2};   // too short
    Surface(g, {0, "ishit", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 0.0f, "Raycast: out of reach");
    Surface(g, {0, "hitdistance", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(out[0] == 2.0f, "Raycast: a miss gives the length");
    SetRayCaster(nullptr);
    Check(Uses3D(g, {0, "ishit", {}}), "Raycast depends on where on the object");
}

static void GaborNoise() {
    using namespace volgraph;
    for (const char* mode : {"2d", "3d"}) {
        Graph g;
        g.nodes.resize(2);
        g.nodes[0].kind = Coordinates;
        Node& n = g.nodes[1];
        n.kind = Gabor; n.mode = mode;
        n.in[1].value = {5, 0, 0}; n.in[2].value = {2, 0, 0}; n.in[3].value = {1, 0, 0};
        n.in[4].value = {45.0f, 0, 0}; n.in[5].value = {1, 1, 0};
        g.Prepare();
        double sum = 0, square = 0; int count = 0;
        for (int i = 0; i < 40; ++i) for (int j = 0; j < 40; ++j) {
            const float p[3] = {float(i) / 8.0f + 0.01f, float(j) / 8.0f + 0.02f, 0.3f}, zero[3] = {0, 0, 0}, uv[2] = {0, 0};
            float out[3];
            Surface(g, {1, "value", {}}, p, p, uv, true, out, nullptr, 1.0f);
            sum += out[0]; square += double(out[0]) * out[0]; ++count;
        }
        const double mean = sum / count, spread = std::sqrt(square / count - mean * mean);
        Check(mean > 0.35 && mean < 0.65 && spread > 0.03 && spread < 0.3, (std::string("Gabor ") + mode + ": centred on 0.5 with some variation").c_str());
    }
}

static void VectorNodes() {
    using namespace volgraph;
    Graph g;
    g.nodes.resize(12);
    // 0..7: the object's matrix: turned a quarter about Z, moved by (1, 2, 3), scaled by 2 along X; its inverse
    const float m[4][3] = {{0, 2, 0}, {-1, 0, 0}, {0, 0, 1}, {1, 2, 3}};
    const float inv[4][3] = {{0, -1, 0}, {0.5f, 0, 0}, {0, 0, 1}, {-1, 1, -3}};
    for (int k = 0; k < 4; ++k) {
        g.nodes[size_t(k)].kind = Constant; g.nodes[size_t(k)].in[0].value = {m[k][0], m[k][1], m[k][2]};
        g.nodes[size_t(4 + k)].kind = Constant; g.nodes[size_t(4 + k)].in[0].value = {inv[k][0], inv[k][1], inv[k][2]};
    }
    Node& t = g.nodes[8];
    t.kind = VectorTransform; t.p[0] = 1; t.p[1] = 1; t.p[2] = 0;   // a point, object to world
    t.in[0].value = {1, 0, 0};
    for (int k = 0; k < 4; ++k) { t.in[2 + k] = {k, "vector", {}}; t.in[6 + k] = {4 + k, "vector", {}}; }
    Node& back = g.nodes[9];
    back = t; back.in[0] = {8, "vector", {}}; back.p[1] = 0; back.p[2] = 1;   // and back again
    Node& n = g.nodes[10];
    n.kind = NormalNode; n.in[0].value = {0, 0, 3}; n.in[1].value = {0, 2, 2};
    Node& w = g.nodes[11];
    w.kind = Wavelength; w.in[0].value = {650, 0, 0};
    g.Prepare();
    const float zero[3] = {0, 0, 0};
    float out[3];
    Surface(g, {8, "vector", {}}, zero, zero, zero, false, out, nullptr, 1.0f);
    Check(std::fabs(out[0] - 1.0f) < 1e-5f && std::fabs(out[1] - 4.0f) < 1e-5f && std::fabs(out[2] - 3.0f) < 1e-5f, "Vector Transform: a point from object to world");
    Surface(g, {9, "vector", {}}, zero, zero, zero, false, out, nullptr, 1.0f);
    Check(std::fabs(out[0] - 1.0f) < 1e-5f && std::fabs(out[1]) < 1e-5f && std::fabs(out[2]) < 1e-5f, "Vector Transform: and back");
    Surface(g, {10, "dot", {}}, zero, zero, zero, true, out, nullptr, 1.0f);
    Check(std::fabs(out[0] - 0.70710678f) < 1e-5f, "Normal node: dot of two directions");
    Surface(g, {11, "color", {}}, zero, zero, zero, false, out, nullptr, 1.0f);
    Check(out[0] > out[1] * 5.0f && out[0] > 0.1f && out[2] < 1e-4f, "Wavelength 650 nm is red");
}

static void Hashes() {
    auto name = [](const char* text) { uint32_t h = 0; for (; *text; ++text) h = h * 37u + uint32_t(*text); return volgraph::Hash2ToFloat(h, 0); };
    Check(std::fabs(name("alpha_6") - 0.737f) < 0.002f, "object random alpha_6");
    Check(std::fabs(name("grid_3") - 0.713f) < 0.002f, "object random grid_3");
    Check(std::fabs(volgraph::HashToFloat(0) - 0.584f) < 0.002f, "island of node 0");
}

int main() {
    Closures();
    Angles();
    VectorNodes();
    GaborNoise();
    PathAndTime();
    RaycastNode();
    Hashes();
    // noise is zero on the lattice and stays within about +-1
    Check(std::fabs(PerlinNoise(0, 0, 0)) < 1e-6f && std::fabs(PerlinNoise(3, -2, 7)) < 1e-6f, "noise is zero at lattice points");
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 20000; ++i) { const float v = PerlinNoise(i * 0.0371f, i * 0.0917f + 1.3f, i * 0.0533f - 4.1f); lo = (std::min)(lo, v); hi = (std::max)(hi, v); }
    Check(lo < -0.6f && hi > 0.6f && lo > -1.2f && hi < 1.2f, "noise spans about -1..1");
    Check(PerlinNoise(0.31f, 0.52f, 0.77f) == PerlinNoise(0.31f, 0.52f, 0.77f) && PerlinNoise(0.31f, 0.52f, 0.77f) != PerlinNoise(0.32f, 0.52f, 0.77f), "noise is repeatable and varies");

    // Generated coordinates -> Separate X -> Map Range (0.25..0.75 -> 0..1) -> Math multiply by 2
    Graph g;
    g.nodes.resize(4);
    g.nodes[0].kind = Coordinates;
    g.nodes[1].kind = SeparateXYZ; g.nodes[1].in[0] = {0, "generated", {}};
    g.nodes[2].kind = MapRange; g.nodes[2].p[0] = 1;
    g.nodes[2].in[0] = {1, "x", {}}; g.nodes[2].in[1].value = {0.25f, 0, 0}; g.nodes[2].in[2].value = {0.75f, 0, 0}; g.nodes[2].in[3].value = {0, 0, 0}; g.nodes[2].in[4].value = {1, 0, 0};
    g.nodes[3].kind = Math; g.nodes[3].mode = "multiply"; g.nodes[3].in[0] = {2, "result", {}}; g.nodes[3].in[1].value = {2, 0, 0};
    g.root = {3, "value", {}};
    g.Prepare();
    const float o[3] = {0, 0, 0};
    float a[3] = {0.0f, 0.5f, 0.5f}, b[3] = {0.5f, 0.5f, 0.5f}, c[3] = {1.0f, 0.5f, 0.5f};
    Check(std::fabs(Density(g, a, o)) < 1e-6f && std::fabs(Density(g, b, o) - 1.0f) < 1e-5f && std::fabs(Density(g, c, o) - 2.0f) < 1e-5f, "a mask: coordinate -> map range -> multiply");

    // Color Ramp: black at 0, white at 1 (linear, then constant); its colour wired to a number is the luminance
    {
        Graph r;
        r.nodes.resize(3);
        r.nodes[0].kind = Coordinates;
        r.nodes[1].kind = SeparateXYZ; r.nodes[1].in[0] = {0, "generated", {}};
        r.nodes[2].kind = Ramp; r.nodes[2].in[0] = {1, "x", {}}; r.nodes[2].ramp = {0, 0, 0, 0, 1,  1, 1, 1, 1, 1};
        r.root = {2, "color", {}};
        r.Prepare();
        const float p25[3] = {0.25f, 0, 0}, p75[3] = {0.75f, 0, 0};
        Check(std::fabs(Density(r, p25, o) - 0.25f) < 1e-4f && std::fabs(Density(r, p75, o) - 0.75f) < 1e-4f, "a colour ramp blends its stops");
        r.nodes[2].mode = "constant";
        Check(std::fabs(Density(r, p25, o)) < 1e-4f && std::fabs(Density(r, p75, o)) < 1e-4f, "a constant ramp holds the stop before");
    }
    // Voronoi: F1 distance is 0..1ish, repeatable, varies; its colour output is a cell colour (same inside one cell); wired colours bake
    {
        Graph v;
        v.nodes.resize(2);
        v.nodes[0].kind = Coordinates;
        v.nodes[1].kind = Voronoi; v.nodes[1].in[0] = {0, "generated", {}}; v.nodes[1].in[1].value = {4, 4, 4}; v.nodes[1].in[7].value = {1, 1, 1}; v.nodes[1].in[4].value = {2, 2, 2}; v.nodes[1].in[3].value = {0.5f, 0.5f, 0.5f}; v.nodes[1].in[5].value = {1, 1, 1}; v.nodes[1].in[6].value = {0.5f, 0.5f, 0.5f};
        v.root = {1, "distance", {}};
        v.colour = {1, "color", {}}; v.useColour = true;
        v.Prepare();
        float lo = 1e9f, hi = -1e9f;
        for (int i = 0; i < 400; ++i) { const float q[3] = {0.013f * i, 0.37f, 0.61f}; const float d = Density(v, q, o); lo = (std::min)(lo, d); hi = (std::max)(hi, d); }
        const float q1[3] = {0.3f, 0.4f, 0.5f};
        Check(lo >= 0.0f && hi < 2.0f && hi - lo > 0.2f && Density(v, q1, o) == Density(v, q1, o), "voronoi distance varies and is repeatable");
        const float low[3] = {0, 0, 0}, size[3] = {1, 1, 1};
        std::vector<float> dens, col;
        Bake(v, low, size, 8, 8, 8, dens, &col, nullptr);
        float cmin = 1e9f, cmax = -1e9f;
        for (float c : col) { cmin = (std::min)(cmin, c); cmax = (std::max)(cmax, c); }
        Check(dens.size() == 512 && col.size() == 1536 && cmax - cmin > 0.2f, "a baked voronoi gives a colour grid with cell colours");
        for (int f = 0; f < 5; ++f) {
            static const char* modes[5] = {"f1", "f2", "smooth_f1", "distance_to_edge", "n_sphere_radius"};
            v.nodes[1].mode = modes[f]; v.Prepare();
            const float d = Density(v, q1, o);
            char what[80]; snprintf(what, sizeof what, "voronoi feature %s is finite", modes[f]);
            Check(std::isfinite(d) && d >= 0.0f, what);
        }
    }
    // Image mask: two pixels, black then white, flat over X
    {
        Graph m;
        m.nodes.resize(3);
        m.nodes[0].kind = Coordinates;
        m.nodes[1].kind = Image; m.nodes[1].mode = "extend"; m.nodes[1].p[0] = 1; m.nodes[1].in[0] = {0, "generated", {}};
        m.nodes[1].image = std::make_shared<const std::vector<uint8_t>>(std::vector<uint8_t>{0, 0, 0, 255, 255, 255, 255, 255});
        m.nodes[1].imageWidth = 2; m.nodes[1].imageHeight = 1;
        m.root = {1, "color", {}};
        m.Prepare();
        const float left[3] = {0.25f, 0.5f, 0.5f}, right[3] = {0.75f, 0.5f, 0.5f}, outside[3] = {1.5f, 0.5f, 0.5f};
        Check(Density(m, left, o) < 0.01f && Density(m, right, o) > 0.99f, "an image mask reads its pixels");
        m.nodes[1].mode = "clip"; m.nodes[1].p[0] = 0;
        Check(Density(m, outside, o) == 0.0f, "clip gives nothing outside the picture");
        m.nodes[1].mode = "extend";
        Check(Density(m, outside, o) > 0.99f, "extend holds the edge");
        const float middle[3] = {0.5f, 0.5f, 0.5f};
        Check(std::fabs(Density(m, middle, o) - 0.5f) < 0.02f, "linear sampling blends between pixels");
    }
    // a noise node: normalised fractal noise stays in 0..1 and changes with the scale
    Graph n;
    n.nodes.resize(2);
    n.nodes[0].kind = Noise; n.nodes[0].mode = "fbm"; n.nodes[0].p[0] = 1;
    n.nodes[0].in[1].value = {5, 0, 0}; n.nodes[0].in[2].value = {2, 0, 0}; n.nodes[0].in[3].value = {0.5f, 0, 0}; n.nodes[0].in[4].value = {2, 0, 0}; n.nodes[0].in[7].value = {1, 0, 0};
    n.root = {0, "fac", {}};
    n.Prepare();
    const float lowc[3] = {0, 0, 0}, size[3] = {1, 1, 1};
    std::vector<float> grid;
    Bake(n, lowc, size, 16, 16, 16, grid);
    float mn = 1e9f, mx = -1e9f, sum = 0;
    for (float v : grid) { mn = (std::min)(mn, v); mx = (std::max)(mx, v); sum += v; }
    printf("noise grid: min %.3f max %.3f mean %.3f\n", mn, mx, sum / grid.size());
    Check(grid.size() == 4096 && mn >= 0.0f && mx <= 1.0f && mx - mn > 0.3f, "a baked noise grid has contrast and stays in range");
    {
        std::vector<float> big;
        const auto t0 = std::chrono::steady_clock::now();
        Bake(n, lowc, size, 64, 64, 64, big);
        printf("bake 64^3 noise: %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    {   // Vector Math, Hue Saturation and Gamma, as surfaces are painted
        auto value = [](Node node, const char* output) {
            Graph q;
            q.nodes.push_back(node);
            q.root = {0, output, {}};
            q.Prepare();
            const float at[3] = {0, 0, 0}, uv[2] = {0, 0};
            std::array<float, 3> out{};
            Surface(q, q.root, at, at, uv, false, out.data());
            return out;
        };
        auto is = [](const std::array<float, 3>& v, float r, float g, float b) { return std::fabs(v[0] - r) < 1e-4f && std::fabs(v[1] - g) < 1e-4f && std::fabs(v[2] - b) < 1e-4f; };
        Node v;
        v.kind = VectorMath; v.mode = "cross_product"; v.in[0].value = {1, 0, 0}; v.in[1].value = {0, 1, 0}; v.in[3].value = {2, 2, 2};
        Check(is(value(v, "vector"), 0, 0, 1), "vector cross product");
        v.mode = "scale";
        Check(is(value(v, "vector"), 2, 0, 0), "vector scale");
        v.mode = "distance";
        Check(std::fabs(value(v, "value")[0] - std::sqrt(2.0f)) < 1e-4f, "vector distance");
        Node hsv;
        hsv.kind = HueSat; hsv.in[0].value = {0.5f, 0, 0}; hsv.in[1].value = {1, 0, 0}; hsv.in[2].value = {1, 0, 0}; hsv.in[3].value = {1, 0, 0}; hsv.in[4].value = {0.8f, 0.2f, 0.1f};
        Check(is(value(hsv, "color"), 0.8f, 0.2f, 0.1f), "a hue of one half changes nothing");
        hsv.in[0].value = {0.5f + 1.0f / 3.0f, 0, 0};
        Check(is(value(hsv, "color"), 0.1f, 0.8f, 0.2f), "a third of a turn takes red to green");
        hsv.in[0].value = {0.5f, 0, 0}; hsv.in[1].value = {0, 0, 0}; hsv.in[2].value = {0.5f, 0, 0};
        Check(is(value(hsv, "color"), 0.4f, 0.4f, 0.4f), "no saturation and half the value");
        Node gamma;
        gamma.kind = Gamma; gamma.in[0].value = {0.5f, 1.0f, 0.0f}; gamma.in[1].value = {2, 0, 0};
        Check(is(value(gamma, "color"), 0.25f, 1.0f, 0.0f), "gamma");
        Graph q;
        Node named;
        named.kind = Attribute; named.p[0] = 1;   // the second of the two sets read
        q.nodes.push_back(named);
        q.attributes = {"one", "two"};
        q.root = {0, "color", {}};
        q.Prepare();
        const float at[3] = {0, 0, 0}, uv[2] = {0, 0}, sets[8] = {0, 0, 0, 0, 0.6f, 0.3f, 0.0f, 0.25f};
        std::array<float, 3> out{};
        Surface(q, q.root, at, at, uv, false, out.data(), sets);
        Check(is(out, 0.6f, 0.3f, 0.0f), "a vertex colour");
        q.root.output = "alpha";
        Surface(q, q.root, at, at, uv, true, out.data(), sets);
        Check(is(out, 0.25f, 0.25f, 0.25f), "its alpha");
        q.root.output = "fac";
        Surface(q, q.root, at, at, uv, true, out.data(), sets);
        Check(is(out, 0.3f, 0.3f, 0.3f), "its factor is the mean");
        Check(Uses3D(q, q.root), "vertex colours are a mesh's own");
        for (int model = 1; model <= 2; ++model) {   // through HSV and HSL and back
            Graph back;
            Node split, join;
            split.kind = SeparateColor; split.mode = "abc"; split.p[0] = float(model); split.in[0].value = {0.7f, 0.2f, 0.4f};
            join.kind = CombineColor; join.p[0] = float(model);
            join.in[0] = {0, "a", {}}; join.in[1] = {0, "b", {}}; join.in[2] = {0, "c", {}};
            back.nodes = {split, join};
            back.root = {1, "color", {}};
            back.Prepare();
            Surface(back, back.root, at, at, uv, false, out.data());
            Check(is(out, 0.7f, 0.2f, 0.4f), model == 1 ? "HSV and back" : "HSL and back");
        }
        Node turn;
        turn.kind = VectorRotate; turn.mode = "z_axis"; turn.in[0].value = {2, 1, 0}; turn.in[1].value = {1, 1, 0}; turn.in[4].value = {1.5707963f, 1.5707963f, 1.5707963f};
        Check(is(value(turn, "vector"), 1, 2, 0), "a quarter turn about Z through a centre");
        Node range;
        range.kind = VectorMapRange; range.mode = "linear"; range.in[0].value = {0.5f, 2.0f, 0.25f}; range.in[1].value = {0, 0, 0}; range.in[2].value = {1, 4, 1};
        range.in[3].value = {0, 1, 1}; range.in[4].value = {10, 3, 0};
        Check(is(value(range, "vector"), 5, 2, 0.75f), "map range for each axis");
        Node mix;
        mix.kind = MixVector; mix.in[0].value = {0.25f, 0.25f, 0.25f}; mix.in[1].value = {0, 4, 8}; mix.in[2].value = {4, 0, 8};
        Check(is(value(mix, "result"), 1, 3, 8), "mix vector");
    }
    printf(failures ? "volume graph test FAILED\n" : "volume graph test OK\n");
    return failures ? 1 : 0;
}
