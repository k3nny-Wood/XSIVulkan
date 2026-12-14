#include "xsi_textures.h"
#include <algorithm>
#include <cmath>
#include <future>
#include <thread>

namespace {

constexpr float kPi = 3.14159265358979f;

float Clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
float Fraction(float v) { return v - std::floor(v); }
float Mix(float a, float b, float t) { return a + (b - a) * t; }
float Smooth(float a, float b, float v) {
    if (b <= a) return v < a ? 0.0f : 1.0f;
    const float t = Clamp01((v - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

float Number(const XsiValues& values, const char* name, float without) {
    const auto found = values.find(name);
    return found != values.end() && !found->second.empty() ? found->second[0] : without;
}

struct Rgb { float c[3]; };
Rgb Colour(const XsiValues& values, const char* name, float r, float g, float b) {
    const auto found = values.find(name);
    if (found == values.end() || found->second.size() < 3) return {{r, g, b}};
    return {{found->second[0], found->second[1], found->second[2]}};
}
Rgb Mix(const Rgb& a, const Rgb& b, float t) { return {{Mix(a.c[0], b.c[0], t), Mix(a.c[1], b.c[1], t), Mix(a.c[2], b.c[2], t)}}; }

// ---- noise of our own ----

uint32_t Hash(int x, int y, int z, int seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + uint32_t(z) * 2147483647u + uint32_t(seed) * 1274126177u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
float Random(int x, int y, int z, int seed) { return float(Hash(x, y, z, seed) & 0xFFFFFF) / float(0xFFFFFF); }

// smooth noise, -1..1, one feature to a unit
float Noise(float x, float y, float z) {
    const float fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
    const int ix = int(fx), iy = int(fy), iz = int(fz);
    x -= fx; y -= fy; z -= fz;
    auto slope = [&](int dx, int dy, int dz) {
        static const float directions[12][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0}, {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1}, {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}};
        const float* g = directions[Hash(ix + dx, iy + dy, iz + dz, 0) % 12];
        return g[0] * (x - dx) + g[1] * (y - dy) + g[2] * (z - dz);
    };
    auto ease = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const float u = ease(x), v = ease(y), w = ease(z);
    return Mix(Mix(Mix(slope(0, 0, 0), slope(1, 0, 0), u), Mix(slope(0, 1, 0), slope(1, 1, 0), u), v),
               Mix(Mix(slope(0, 0, 1), slope(1, 0, 1), u), Mix(slope(0, 1, 1), slope(1, 1, 1), u), v), w);
}

// octaves of it, -1..1
float Layers(const float p[3], int octaves, float step, float decay, bool absolute) {
    float sum = 0.0f, most = 0.0f, weight = 1.0f, frequency = 1.0f;
    for (int i = 0; i < octaves; ++i) {
        const float n = Noise(p[0] * frequency + i * 19.19f, p[1] * frequency + i * 7.73f, p[2] * frequency + 0.37f);
        sum += weight * (absolute ? std::fabs(n) * 2.0f - 0.6f : n);
        most += weight;
        weight *= decay; frequency *= step;
    }
    return most > 0.0f ? sum / most : 0.0f;
}

// cells around scattered points: the distances to the nearest two, and a number of the nearest one's own
struct Cells { float first, second, own; };
Cells CellsAt(float x, float y, float z, int seed) {
    const int ix = int(std::floor(x)), iy = int(std::floor(y)), iz = int(std::floor(z));
    Cells found{1e9f, 1e9f, 0.0f};
    float nearest[3] = {0, 0, 0};
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const int cx = ix + dx, cy = iy + dy;
            const float px = cx + Random(cx, cy, iz, seed), py = cy + Random(cx, cy, iz, seed + 1);
            const float d = std::sqrt((px - x) * (px - x) + (py - y) * (py - y));
            if (d < found.first) { found.second = found.first; found.first = d; found.own = Random(cx, cy, iz, seed + 2); nearest[0] = px; nearest[1] = py; }
            else if (d < found.second) found.second = d;
        }
    return found;
}

// ---- the exact ones ----

Rgb Checker(const XsiValues& v, const float t[3]) {
    const char* sizes[3] = {"xsize", "ysize", "zsize"};
    int under = 0;
    for (int k = 0; k < 3; ++k) under += t[k] < Number(v, sizes[k], 0.5f) ? 1 : 0;
    return under % 2 ? Colour(v, "color1", 0, 0, 0) : Colour(v, "color2", 1, 1, 1);
}

Rgb Grid(const XsiValues& v, const float t[3]) {
    const Rgb line = Colour(v, "line_color", 1, 0.8f, 0.6f), fill = Colour(v, "fill_color", 0.1f, 0.3f, 0.6f);
    const float widths[2] = {Number(v, "u_width", 0.2f), Number(v, "v_width", 0.2f)};
    float away[2];   // how far into the fill along u and v, 0 on a line
    for (int k = 0; k < 2; ++k) {
        const float g = Fraction(t[k]), half = widths[k] * 0.5f;
        away[k] = (std::max)((std::min)(g - half, 1.0f - half - g), 0.0f);
    }
    const float diffusion = Number(v, "diffusion", 0.1f), both = away[0] * away[1];   // (the soft edge goes by the two together)
    const float amount = diffusion > 0.0f ? std::exp(-4.0f * both / diffusion) : both <= 0.0f ? 1.0f : 0.0f;
    const float contrast = Number(v, "contrast", 1.0f);
    Rgb out;
    for (int k = 0; k < 3; ++k) {
        const float middle = (line.c[k] + fill.c[k]) * 0.5f;
        out.c[k] = middle + (Mix(fill.c[k], line.c[k], amount) - middle) * contrast;
    }
    return out;
}

Rgb Gradient(const XsiValues& v, const float t[3]) {
    const float x = t[0] - 0.5f, y = t[1] - 0.5f;
    float at = t[1];
    switch (int(Number(v, "gradient_type", 0) + 0.5f)) {
    case 1: at = t[0]; break;
    case 2: at = std::sqrt(x * x + y * y) / 0.70710678f; break;
    case 3: { const float r = std::sqrt(x * x + y * y); at = r > 1e-6f ? std::acos((std::max)(-1.0f, (std::min)(1.0f, -y / r))) / kPi : 0.0f; } break;
    case 4: at = (t[0] + t[1]) * 0.5f; break;
    case 5: at = (t[0] + 1.0f - t[1]) * 0.5f; break;
    default: break;
    }
    if (Number(v, "invert", 0) > 0.5f) at = 1.0f - at;
    const float low = Number(v, "range_min", 0.0f), high = Number(v, "range_max", 1.0f);
    at = high != low ? (at - low) / (high - low) : at < low ? 0.0f : 1.0f;
    struct Stop { float at, middle; Rgb colour; };
    std::vector<Stop> stops;
    for (int i = 1; i <= 8; ++i) {
        const std::string n = std::to_string(i);
        const float position = Number(v, ("pos_color" + n).c_str(), -1.0f);
        if (position >= 0.0f) stops.push_back({position, Number(v, ("mid_color" + n).c_str(), 0.5f), Colour(v, ("color" + n).c_str(), 0, 0, 0)});
    }
    if (stops.empty()) return {{0, 0, 0}};
    std::sort(stops.begin(), stops.end(), [](const Stop& a, const Stop& b) { return a.at < b.at; });
    if (Number(v, "clip", 0) > 0.5f && (at < stops.front().at || at > stops.back().at)) return {{0, 0, 0}};
    if (at <= stops.front().at) return stops.front().colour;
    if (at >= stops.back().at) return stops.back().colour;
    size_t i = 0;
    while (i + 2 < stops.size() && at > stops[i + 1].at) ++i;
    const float span = stops[i + 1].at - stops[i].at;
    float share = span > 0.0f ? (at - stops[i].at) / span : 1.0f;
    const float middle = (std::min)((std::max)(stops[i].middle, 0.01f), 0.99f);   // where half way falls (near enough)
    share = share < middle ? 0.5f * share / middle : 0.5f + 0.5f * (share - middle) / (1.0f - middle);
    if (int(Number(v, "rgba_interpolation", 1) + 0.5f) == 1) share = (1.0f - std::cos(kPi * share)) * 0.5f;
    return Mix(stops[i].colour, stops[i + 1].colour, share);
}

// ---- look-alikes: the shader's colours and settings, the feature size its renders have ----

Rgb Rock(const XsiValues& v, const float t[3]) {
    const float grain = (std::max)(Number(v, "grain_size", 0.15f), 0.001f), diffusion = Number(v, "diffusion", 0.08f);
    const float p[3] = {t[0] * 0.55f / grain, t[1] * 0.55f / grain, t[2] * 0.55f / grain};
    const float n = 0.5f + Layers(p, 2, 2.0f, 0.4f, false) * 0.9f, edge = 1.0f - Number(v, "mix_ratio", 0.5f), soft = 0.34f + diffusion;
    return Mix(Colour(v, "color2", 0, 0, 0), Colour(v, "color1", 1, 1, 1), Smooth(edge - soft, edge + soft, n));
}

Rgb Fractal(const XsiValues& v, const float t[3]) {
    const float p[3] = {t[0] * 1.4f, t[1] * 1.4f, t[2] * 1.4f + Number(v, "time", 0.0f)};
    const float n = Layers(p, (std::max)(1, (std::min)(int(Number(v, "iterations", 2)), 8)), Number(v, "freq_mul", 2.0f), Number(v, "level_decay", 0.707f), Number(v, "absolute", 0) > 0.5f);
    const float low = Number(v, "threshold", 0.0f), high = Number(v, "upper_bound", 1.0f);
    const float level = Clamp01(0.5f + n * 0.8f);
    const float share = high > low ? Clamp01((level - low) / (high - low)) : level > low ? 1.0f : 0.0f;
    return Mix(Colour(v, "color2", 0, 0, 0), Colour(v, "color1", 1, 1, 1), share);
}

Rgb Cloud(const XsiValues& v, const float t[3]) {
    const float p[3] = {t[0] * 1.6f, t[1] * 1.6f, t[2] * 1.6f + Number(v, "time", 1.0f) * 3.1f};
    const float n = Layers(p, (std::max)(1, (std::min)(int(Number(v, "iter_max", 4)), 8)), Number(v, "freq_mul", 2.0f), Number(v, "level_decay", 0.9f), false);
    return Mix(Colour(v, "color2", 0.531f, 0.529f, 0.55f), Colour(v, "color1", 0.65f, 0.65f, 0.65f), Clamp01(0.68f + n * 1.2f * Number(v, "contrast", 1.0f)));
}

Rgb Marble(const XsiValues& v, const float t[3]) {
    float frequency[3] = {0.33f, 0.28f, 0.41f};
    const auto set = v.find("frequencies");
    if (set != v.end() && set->second.size() >= 3) std::copy(set->second.begin(), set->second.begin() + 3, frequency);
    const float p[3] = {t[0] * 1.3f, t[1] * 1.3f, t[2] * 1.3f};
    const float turbulence = Layers(p, (std::max)(1, (std::min)(int(Number(v, "complexity", 7.34f)), 8)), 2.0f, Number(v, "ratio", 0.78f), false);
    const float wave = std::sin((t[0] * frequency[0] + t[1] * frequency[1] + t[2] * frequency[2]) * 2.0f * kPi + turbulence * Number(v, "amplitude", 2.8f) * 2.0f);
    const float width = Number(v, "vein_width", 0.165f), diffusion = Number(v, "diffusion", 0.3f) + 0.02f;
    const float vein = 1.0f - Smooth(width * 0.3f, width + diffusion * 1.5f, std::fabs(wave));
    const Rgb colour = Mix(Colour(v, "vein_col2", 0.7f, 0.7f, 0.7f), Colour(v, "vein_col1", 0.03f, 0.4f, 0.04f), Clamp01(0.5f + Noise(t[0] * 9.0f, t[1] * 9.0f, t[2] * 9.0f + 4.2f) * 1.2f));
    Rgb out = Mix(Colour(v, "filler_col", 0.8f, 0.8f, 0.8f), colour, vein * 0.45f);
    const float spot = Random(int(std::floor(t[0] * 200.0f)), int(std::floor(t[1] * 200.0f)), 0, 11);
    if (spot < Number(v, "spot_bias", 0.013f)) out = Mix(out, Colour(v, "spot_color", 1, 1, 1), Number(v, "spot_scale", 0.75f));
    return out;
}

Rgb Wood(const XsiValues& v, const float t[3]) {
    const float x = t[0] - Number(v, "center_u", 0.0f), y = t[1] - Number(v, "center_v", 0.0f);
    const float p[3] = {t[0] * 2.3f, t[1] * 2.3f, t[2] * 2.3f};
    const float wobble = Layers(p, 2, 2.0f, 0.5f, false) * Number(v, "randomness", 0.8f) * 0.25f;
    const float radius = std::sqrt(x * x + y * y) + wobble * Number(v, "vamplitude", 1.2f);
    const float ring = Fraction(radius * Number(v, "age", 50.0f) * 0.4f / (std::max)(Number(v, "layer_size", 1.0f), 0.01f));
    const float spread = (std::max)(Number(v, "vein_spread", 0.382f), 0.02f);
    const float vein = ring < spread ? 1.0f - ring / spread : Smooth(0.92f, 1.0f, ring);   // a dark ring, fading outwards
    Rgb out = Mix(Colour(v, "filler_col", 0.616f, 0.443f, 0.165f), Colour(v, "vein_col", 0.259f, 0.141f, 0.0f), vein);
    const float grain = Number(v, "grain_density", 0.0f);
    if (grain > 0.0f && Random(int(std::floor(t[0] * 300.0f)), int(std::floor(t[1] * 80.0f)), 0, 5) < grain) out = Colour(v, "grain_col", 0.288f, 0.208f, 0.08f);
    return out;
}

Rgb Cell(const XsiValues& v, const float t[3]) {
    const Cells cells = CellsAt(t[0] * 1.45f, t[1] * 1.45f, t[2] * 1.45f, int(Number(v, "seed", 0.0f)) + 20);
    return Mix(Colour(v, "color1", 1, 1, 1), Colour(v, "color2", 0, 0, 0), Clamp01(cells.first * 1.15f));
}

Rgb Vein(const XsiValues& v, const float t[3]) {
    const float p[3] = {t[0] * 1.5f, t[1] * 1.5f, t[2] * 1.5f + Number(v, "time", 0.0f)};
    // one smooth layer with a little of a finer one: the veins run where it crosses nought
    const float n = Noise(p[0], p[1], p[2] + 0.5f) + (Number(v, "complexity", 2.0f) > 1.0f ? Noise(p[0] * 2.3f + 5.0f, p[1] * 2.3f, p[2]) * 0.3f * Number(v, "falloff", 0.5f) : 0.0f);
    const float width = Number(v, "thickness", 0.5f) * 0.16f, soft = 0.01f + (1.0f - Number(v, "sharpness", 0.5f)) * 0.05f;
    const float body = Clamp01((0.8f + Noise(p[0] * 2.0f + 11.0f, p[1] * 2.0f, p[2]) * 0.9f) * Number(v, "intensity", 1.0f));
    return Mix(Colour(v, "color2", 0, 0, 0), Colour(v, "color1", 1, 1, 1), body * Smooth(width - soft, width + soft, std::fabs(n)));
}

Rgb Flagstone(const XsiValues& v, const float t[3]) {
    const float x = t[0] * 1.3f, y = t[1] * 1.3f;
    const Cells cells = CellsAt(x, y, t[2], int(Number(v, "seed", 0.0f)) + 40);
    const Rgb light = Colour(v, "color1", 1, 1, 1);
    if (cells.second - cells.first < Number(v, "mortar_width", 0.05f) * 2.2f) return light;   // the mortar between the stones
    return Mix(Colour(v, "color2", 0, 0, 0), light, cells.own);
}

uint8_t Byte(float v) { return uint8_t(Clamp01(v) * 255.0f + 0.5f); }

// The part of [0,1) a place `p` (in tiles) of a baked period reads: `alternate` turns the first of the two over.
float Within(float p, bool alternate) {
    const float tile = std::floor(p), f = p - tile;
    return alternate && (int(tile) & 1) == 0 ? 1.0f - f : f;
}

// the rows of a picture, shared among the processor's threads
template <class Row> void ForRows(int rows, const Row& row) {
    const int workers = (std::max)(1, (std::min)(int(std::thread::hardware_concurrency()), 8));
    std::vector<std::future<void>> jobs;
    for (int w = 0; w < workers; ++w)
        jobs.push_back(std::async(std::launch::async, [&row, rows, w, workers] { for (int y = w; y < rows; y += workers) row(y); }));
    for (std::future<void>& job : jobs) job.get();
}

// the source picture at s (0..1 is the picture), between texels; black and clear outside it
void Sample(const std::vector<uint8_t>& source, int width, int height, float u, float v, uint8_t out[4]) {
    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) { out[0] = out[1] = out[2] = out[3] = 0; return; }
    const float x = u * width - 0.5f, y = v * height - 0.5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - x0, fy = y - y0;
    auto texel = [&](int i, int j, int k) {
        i = (std::min)((std::max)(i, 0), width - 1); j = (std::min)((std::max)(j, 0), height - 1);
        return float(source[(size_t(j) * width + i) * 4 + k]);
    };
    for (int k = 0; k < 4; ++k)
        out[k] = uint8_t(Mix(Mix(texel(x0, y0, k), texel(x0 + 1, y0, k), fx), Mix(texel(x0, y0 + 1, k), texel(x0 + 1, y0 + 1, k), fx), fy) + 0.5f);
}

} // namespace

bool XsiTiling::Cropped() const { return min[0] != 0.0f || min[1] != 0.0f || max[0] != 1.0f || max[1] != 1.0f; }
bool XsiTiling::Plain() const { return !Cropped() && repeats[0] == 1.0f && repeats[1] == 1.0f && !alternate[0] && !alternate[1]; }

XsiProcedural XsiProceduralOf(const std::string& program) {
    std::string p = program;
    for (char& c : p) c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    const struct { const char* part; XsiProcedural kind; } known[] = {
        {"txt3d-checkerboard", kXsiChecker}, {"txt2d-grid", kXsiGrid}, {"txt2d-gradient", kXsiGradient}, {"txt3d-rock", kXsiRock},
        {"txt3d-fractal", kXsiFractal}, {"txt3d-cloud", kXsiCloud}, {"txt3d-marble", kXsiMarble}, {"txt3d-wood", kXsiWood},
        {"txt3d-cellular", kXsiCell}, {"txt3d-vein", kXsiVein}, {"txt3d-flagstone", kXsiFlagstone}};
    for (const auto& k : known) if (p.find(k.part) != std::string::npos) return k.kind;
    return kXsiNone;
}

bool XsiExact(XsiProcedural kind) { return kind == kXsiChecker || kind == kXsiGrid || kind == kXsiGradient; }

void XsiColourAt(XsiProcedural kind, const XsiValues& values, const float t[3], float rgb[3]) {
    Rgb c{{0, 0, 0}};
    switch (kind) {
    case kXsiChecker: c = Checker(values, t); break;
    case kXsiGrid: c = Grid(values, t); break;
    case kXsiGradient: c = Gradient(values, t); break;
    case kXsiRock: c = Rock(values, t); break;
    case kXsiFractal: c = Fractal(values, t); break;
    case kXsiCloud: c = Cloud(values, t); break;
    case kXsiMarble: c = Marble(values, t); break;
    case kXsiWood: c = Wood(values, t); break;
    case kXsiCell: c = Cell(values, t); break;
    case kXsiVein: c = Vein(values, t); break;
    case kXsiFlagstone: c = Flagstone(values, t); break;
    default: break;
    }
    for (int k = 0; k < 3; ++k) rgb[k] = c.c[k];
}

void XsiBakeProcedural(XsiProcedural kind, const XsiValues& values, const XsiTiling& tiling, int size, std::vector<uint8_t>& rgba, int& width, int& height, float tile[2]) {
    width = size * (tiling.alternate[0] ? 2 : 1); height = size * (tiling.alternate[1] ? 2 : 1);
    for (int k = 0; k < 2; ++k) tile[k] = tiling.repeats[k] / (tiling.alternate[k] ? 2.0f : 1.0f);
    rgba.assign(size_t(width) * height * 4, 255);
    const int w = width;
    ForRows(height, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const float s[2] = {Within((x + 0.5f) / size, tiling.alternate[0]), Within((y + 0.5f) / size, tiling.alternate[1])};
            const float t[3] = {tiling.min[0] + s[0] * (tiling.max[0] - tiling.min[0]), tiling.min[1] + s[1] * (tiling.max[1] - tiling.min[1]), tiling.min[2]};
            float rgb[3];
            XsiColourAt(kind, values, t, rgb);
            uint8_t* to = &rgba[(size_t(y) * w + x) * 4];
            for (int k = 0; k < 3; ++k) to[k] = Byte(rgb[k]);
        }
    });
}

namespace {
void Draw(const std::vector<uint8_t>& source, int sourceWidth, int sourceHeight, const XsiTiling& tiling, int width, int height, float tilesAcross, float tilesUp, std::vector<uint8_t>& rgba) {
    rgba.assign(size_t(width) * height * 4, 0);
    ForRows(height, [&](int y) {
        const float sv = Within((y + 0.5f) / height * tilesUp, tiling.alternate[1]);
        for (int x = 0; x < width; ++x) {
            const float su = Within((x + 0.5f) / width * tilesAcross, tiling.alternate[0]);
            Sample(source, sourceWidth, sourceHeight, tiling.min[0] + su * (tiling.max[0] - tiling.min[0]), tiling.min[1] + sv * (tiling.max[1] - tiling.min[1]),
                   &rgba[(size_t(y) * width + x) * 4]);
        }
    });
}
int Side(float texels, int most) { return (std::min)((std::max)(int(texels + 0.5f), 1), most); }
}

void XsiBakePicture(const std::vector<uint8_t>& source, int sourceWidth, int sourceHeight, const XsiTiling& tiling, std::vector<uint8_t>& rgba, int& width, int& height, float tile[2]) {
    const int tiles[2] = {tiling.alternate[0] ? 2 : 1, tiling.alternate[1] ? 2 : 1};
    width = Side(sourceWidth * std::fabs(tiling.max[0] - tiling.min[0]), 4096 / tiles[0]) * tiles[0];
    height = Side(sourceHeight * std::fabs(tiling.max[1] - tiling.min[1]), 4096 / tiles[1]) * tiles[1];
    for (int k = 0; k < 2; ++k) tile[k] = tiling.repeats[k] / float(tiles[k]);
    Draw(source, sourceWidth, sourceHeight, tiling, width, height, float(tiles[0]), float(tiles[1]), rgba);
}

void XsiSpread(const std::vector<uint8_t>& source, int sourceWidth, int sourceHeight, const XsiTiling& tiling, int most, std::vector<uint8_t>& rgba, int& width, int& height) {
    width = Side(sourceWidth * std::fabs((tiling.max[0] - tiling.min[0]) * tiling.repeats[0]), most);
    height = Side(sourceHeight * std::fabs((tiling.max[1] - tiling.min[1]) * tiling.repeats[1]), most);
    Draw(source, sourceWidth, sourceHeight, tiling, width, height, tiling.repeats[0], tiling.repeats[1], rgba);
}
