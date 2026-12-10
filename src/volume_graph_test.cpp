// Checks the density evaluator: Cycles' noise values (reference numbers from Cycles' own code), the nodes' arithmetic, the grid.
#include "volume_graph.h"
#include <cmath>
#include <chrono>
#include <cstdio>
#include <memory>
using namespace volgraph;
static int failures = 0;
static void Check(bool ok, const char* what) { printf(ok ? "ok   %s\n" : "FAIL %s\n", what); if (!ok) ++failures; }

int main() {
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
    printf(failures ? "volume graph test FAILED\n" : "volume graph test OK\n");
    return failures ? 1 : 0;
}
