#include "xsi_textures.h"
#include <algorithm>
#include <cmath>
#include <cstring>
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

// ---- the ones Softimage's own shader works out ----

// Its parameters in order: f a number, i a whole number or switch, v a vector, c a colour, t a table (none: the built in one).
struct Layout { const char* function; bool coloured; const char* parameters; };
const Layout* LayoutOf(XsiProcedural kind) {
    static const Layout rock{"sib_texture_rock", false, "f:grain_size f:diffusion f:mix_ratio i:noise_type t t"};
    static const Layout cell{"sib_texture_cell", false, "i:noise_type i:seed t"};
    static const Layout flagstone{"sib_texture_flagstone", false, "f:mortar_width i:noise_type i:seed t"};
    static const Layout fractal{"sib_texture_fractal", false, "f:time i:noise_type i:absolute i:iterations f:level_min f:level_decay f:freq_mul f:threshold f:upper_bound f:diffusion t t"};
    static const Layout vein{"sib_texture_vein", false, "f:thickness i:complexity f:falloff f:sharpness f:intensity f:time t t"};
    static const Layout ripple{"sib_texture2d_ripple", false, "f:Amplitude v:Origin f:Time f:Frequency f:Decay f:Group_Velocity f:Phase_Velocity f:Spread_Start f:Spread_Rate"};
    static const Layout marble{"sib_texture_marble", true, "c:filler_col c:vein_col1 c:vein_col2 f:vein_width f:diffusion c:spot_color f:spot_bias f:spot_scale f:spot_density f:amplitude f:ratio f:complexity v:frequencies i:absolute i:noise_type t t"};
    static const Layout wood{"sib_texture_wood", true, "c:filler_col c:vein_col f:vein_spread f:layer_size f:randomness f:age c:grain_col f:grain_bias f:grain_scale f:grain_density f:center_u f:center_v i:wobbly_struct f:uamplitude f:vamplitude f:ratio f:complexity v:frequencies i:absolute i:noise_type t t"};
    static const Layout cloud{"sib_texture_cloud", true, "c:color1 c:color2 f:contrast f:trans_range f:trans_amp f:center_thresh f:edge_thresh i:noise_type i:absolute i:iter_max f:level_min f:level_decay f:freq_mul f:time i:incalpha i:edgetrans t t"};
    static const Layout snow{"sib_texture_snow", true, "c:snow_col c:surface_col f:threshold f:depth_decay f:thickness f:randomness f:rand_freq i:noise_type t t"};
    static const Layout terrain{"sib_texture2d_terrain", true, "c:snow_color c:rock_color c:grass_color f:snow_rock_boundary f:rock_grass_boundary f:boundary_ruggedness f:boundary_blend f:amplitude f:u_frequency f:v_frequency f:ratio f:iterations f:ruggedness i:noise_type t t"};
    static const Layout fabric{"sib_texture2d_fabric", true, "c:uthread_color c:vthread_color c:gap_color f:uthread_width f:vthread_width f:u_wave f:v_wave f:randomness f:width_variation f:bright_variation i:noise_type t t"};
    switch (kind) {
    case kXsiRock: return &rock;
    case kXsiCell: return &cell;
    case kXsiFlagstone: return &flagstone;
    case kXsiFractal: return &fractal;
    case kXsiVein: return &vein;
    case kXsiRipple: return &ripple;
    case kXsiMarble: return &marble;
    case kXsiWood: return &wood;
    case kXsiCloud: return &cloud;
    case kXsiSnow: return &snow;
    case kXsiTerrain: return &terrain;
    case kXsiFabric: return &fabric;
    default: return nullptr;
    }
}

// A shader's parameter block made once from the settings, with the places that something wired in fills anew each time.
struct Pattern {
    XsiProcedural kind = kXsiNone;
    const Layout* layout = nullptr;
    std::vector<float> block;                                       // after the coordinate
    std::vector<std::pair<size_t, std::pair<int, XsiGraph>>> wired; // place, words, what feeds it
    float low[4] = {0, 0, 0, 1}, high[4] = {1, 1, 1, 1};            // a scalar texture's two colours
    XsiGraph lowFrom, highFrom;

    Pattern(XsiProcedural of, const XsiValues& values, const std::map<std::string, XsiGraph>& from) : kind(of), layout(LayoutOf(of)) {
        if (!layout) return;
        for (const char* p = layout->parameters; *p;) {
            const char type = *p++;
            std::string name;
            if (*p == ':') for (++p; *p && *p != ' '; ++p) name += *p;
            while (*p == ' ') ++p;
            const int words = type == 'c' ? 4 : type == 'v' ? 3 : 1;
            float value[4] = {0, 0, 0, type == 'c' ? 1.0f : 0.0f};
            const auto set = values.find(name);
            if (set != values.end()) for (int k = 0; k < words && k < int(set->second.size()); ++k) value[k] = set->second[k];
            const auto source = from.find(name);
            if (source != from.end() && type != 'i' && type != 't') wired.push_back({block.size(), {words, source->second}});
            for (int k = 0; k < words; ++k) {
                if (type == 'i' || type == 't') { const int32_t n = type == 't' ? 0 : int32_t(value[0]); float raw; std::memcpy(&raw, &n, 4); block.push_back(raw); }
                else block.push_back(value[k]);
            }
        }
        // a preset blends two colours by the number its shader gives; the shader alone gives the number
        if (!layout->coloured) {
            const bool two = values.count("color1") && values.count("color2");
            for (int k = 0; k < 3; ++k) { low[k] = two ? values.at("color1")[k] : 0.0f; high[k] = two ? values.at("color2")[k] : 1.0f; }
            const auto a = from.find("color1"), b = from.find("color2");
            if (a != from.end()) lowFrom = a->second;
            if (b != from.end()) highFrom = b->second;
        }
    }

    bool Raw(const float t[3], const std::vector<float>& parameters, float out[8], const float* normal = nullptr) const {
        float all[128] = {t[0], t[1], t[2]};
        std::memcpy(all + 3, parameters.data(), (std::min)(parameters.size(), size_t(125)) * sizeof(float));
        return XsiCall(layout->function, all, out, normal);
    }

    void At(const float t[3], float u, float v, float rgba[4]) const {
        rgba[0] = rgba[1] = rgba[2] = 0.0f; rgba[3] = 1.0f;
        if (!layout) return;
        float out[8];
        if (wired.empty()) {
            if (!Raw(t, block, out)) return;
        } else {
            std::vector<float> filled = block;
            for (const auto& w : wired) {
                float value[4] = {0, 0, 0, 1};
                w.second.second(u, v, value);
                std::memcpy(&filled[w.first], value, w.second.first * sizeof(float));
            }
            if (!Raw(t, filled, out)) return;
        }
        if (layout->coloured) { for (int k = 0; k < 4; ++k) rgba[k] = std::isnan(out[k]) ? rgba[k] : out[k]; return; }
        float share = out[0];
        if (kind == kXsiFlagstone) {   // whether this is mortar, and otherwise the stone's own number
            int32_t mortar;
            std::memcpy(&mortar, &out[0], 4);
            share = mortar ? 0.0f : out[1];
        }
        if (std::isnan(share)) return;
        float a[4] = {low[0], low[1], low[2], 1.0f}, b[4] = {high[0], high[1], high[2], 1.0f};
        if (lowFrom) lowFrom(u, v, a);
        if (highFrom) highFrom(u, v, b);
        for (int k = 0; k < 3; ++k) rgba[k] = Mix(a[k], b[k], share);
    }
};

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
        {"txt3d-checkerboard", kXsiChecker}, {"txt2d-grid", kXsiGrid}, {"txt2d-gradient", kXsiGradient}, {"txt2d-gradiant", kXsiGradient},
        {"txt3d-rock", kXsiRock}, {"txt3d-fractal", kXsiFractal}, {"txt3d-cloud", kXsiCloud}, {"txt3d-marble", kXsiMarble}, {"txt3d-wood", kXsiWood},
        {"txt3d-cellular", kXsiCell}, {"txt3d-vein", kXsiVein}, {"txt3d-flagstone", kXsiFlagstone}, {"txt2d-ripple", kXsiRipple},
        {"txt2d-fabric", kXsiFabric}, {"txt2d-terrain", kXsiTerrain}, {"txt3d-snow", kXsiSnow},
        {"sib_texture_rock", kXsiRock}, {"sib_texture_fractal", kXsiFractal}, {"sib_texture_cloud", kXsiCloud}, {"sib_texture_marble", kXsiMarble},
        {"sib_texture_wood", kXsiWood}, {"sib_texture_cell", kXsiCell}, {"sib_texture_vein", kXsiVein}, {"sib_texture_flagstone", kXsiFlagstone},
        {"sib_texture2d_ripple", kXsiRipple}, {"sib_texture2d_fabric", kXsiFabric}, {"sib_texture2d_terrain", kXsiTerrain}, {"sib_texture_snow", kXsiSnow}};
    for (const auto& k : known) if (p.find(k.part) != std::string::npos) return k.kind;
    return kXsiNone;
}

bool XsiCanShow(XsiProcedural kind) {
    if (kind == kXsiChecker || kind == kXsiGrid || kind == kXsiGradient) return true;
    return kind != kXsiNone && XsiShadersAvailable();
}

void XsiColourAt(XsiProcedural kind, const XsiValues& values, const float t[3], float rgb[3]) {
    Rgb c{{0, 0, 0}};
    switch (kind) {
    case kXsiChecker: c = Checker(values, t); break;
    case kXsiGrid: c = Grid(values, t); break;
    case kXsiGradient: c = Gradient(values, t); break;
    default: { float rgba[4]; Pattern(kind, values, {}).At(t, t[0], t[1], rgba); for (int k = 0; k < 3; ++k) c.c[k] = rgba[k]; } break;
    }
    for (int k = 0; k < 3; ++k) rgb[k] = c.c[k];
}

float XsiSnowNoise(const XsiValues& values, const float t[3]) {
    // Asked with white snow on black, a surface facing half up and everything else at 1, the shader gives 0.5 less the noise.
    XsiValues probe = values;
    probe["snow_col"] = {1, 1, 1, 1}; probe["surface_col"] = {0, 0, 0, 1};
    probe["threshold"] = {1}; probe["depth_decay"] = {1}; probe["thickness"] = {1};
    const Pattern pattern(kXsiSnow, probe, {});
    const float half[3] = {0.0f, 0.5f, 0.0f};
    float out[8];
    return pattern.layout && pattern.Raw(t, pattern.block, out, half) && !std::isnan(out[0]) ? 0.5f - out[0] : 0.0f;
}

void XsiTileAt(const XsiTiling& tiling, float u, float v, float t[3]) {
    const float uv[2] = {u * tiling.repeats[0], v * tiling.repeats[1]};
    for (int k = 0; k < 2; ++k) t[k] = tiling.min[k] + Within(uv[k], tiling.alternate[k]) * (tiling.max[k] - tiling.min[k]);
    t[2] = tiling.min[2];
}

XsiGraph XsiValueGraph(float r, float g, float b, float a) {
    return [r, g, b, a](float, float, float rgba[4]) { rgba[0] = r; rgba[1] = g; rgba[2] = b; rgba[3] = a; };
}

XsiGraph XsiPictureGraph(std::shared_ptr<const std::vector<uint8_t>> pixels, int width, int height, const XsiTiling& tiling) {
    return [pixels, width, height, tiling](float u, float v, float rgba[4]) {
        float t[3];
        XsiTileAt(tiling, u, v, t);
        uint8_t texel[4];
        Sample(*pixels, width, height, t[0], t[1], texel);
        for (int k = 0; k < 4; ++k) rgba[k] = texel[k] / 255.0f;
    };
}

XsiGraph XsiProceduralGraph(XsiProcedural kind, const XsiValues& values, const XsiTiling& tiling, const std::map<std::string, XsiGraph>& wired) {
    if (!XsiCanShow(kind)) return {};
    if (kind == kXsiChecker || kind == kXsiGrid || kind == kXsiGradient) {
        return [kind, values, tiling, wired](float u, float v, float rgba[4]) {
            float t[3];
            XsiTileAt(tiling, u, v, t);
            if (wired.empty()) XsiColourAt(kind, values, t, rgba);
            else {
                XsiValues now = values;
                for (const auto& w : wired) {
                    float value[4] = {0, 0, 0, 1};
                    w.second(u, v, value);
                    now[w.first] = {value[0], value[1], value[2], value[3]};
                }
                XsiColourAt(kind, now, t, rgba);
            }
            rgba[3] = 1.0f;
        };
    }
    auto pattern = std::make_shared<const Pattern>(kind, values, wired);
    float once[4];
    const float origin[3] = {0, 0, 0};
    pattern->At(origin, 0.0f, 0.0f, once);   // (the shader makes its tables at the first call: not from several threads)
    return [pattern, tiling](float u, float v, float rgba[4]) {
        float t[3];
        XsiTileAt(tiling, u, v, t);
        pattern->At(t, u, v, rgba);
    };
}

void XsiBakeGraph(const XsiGraph& graph, int width, int height, std::vector<uint8_t>& rgba) {
    rgba.assign(size_t(width) * height * 4, 255);
    ForRows(height, [&](int y) {
        for (int x = 0; x < width; ++x) {
            float c[4] = {0, 0, 0, 1};
            graph((x + 0.5f) / width, (y + 0.5f) / height, c);
            uint8_t* to = &rgba[(size_t(y) * width + x) * 4];
            for (int k = 0; k < 4; ++k) to[k] = Byte(c[k]);
        }
    });
}

void XsiBakeProcedural(XsiProcedural kind, const XsiValues& values, const XsiTiling& tiling, int size, std::vector<uint8_t>& rgba, int& width, int& height, float tile[2]) {
    width = size * (tiling.alternate[0] ? 2 : 1); height = size * (tiling.alternate[1] ? 2 : 1);
    for (int k = 0; k < 2; ++k) tile[k] = tiling.repeats[k] / (tiling.alternate[k] ? 2.0f : 1.0f);
    rgba.assign(size_t(width) * height * 4, 255);
    XsiTiling one = tiling;   // one period: a repeat, or the two that alternate makes
    one.repeats[0] = tiling.alternate[0] ? 2.0f : 1.0f; one.repeats[1] = tiling.alternate[1] ? 2.0f : 1.0f;
    const XsiGraph graph = XsiProceduralGraph(kind, values, one, {});
    if (!graph) return;
    std::vector<uint8_t> drawn;
    XsiBakeGraph(graph, width, height, drawn);
    for (size_t i = 0; i < drawn.size(); i += 4) std::memcpy(&rgba[i], &drawn[i], 3);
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
