#include "volume_graph.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>

namespace volgraph {
namespace {

// ---- Cycles' noise (kernel/svm/noise.h, util/hash.h, fractal_noise.h, noisetex.h), 3D ----
inline uint32_t Rot(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }
inline void Final(uint32_t& a, uint32_t& b, uint32_t& c) {
    c ^= b; c -= Rot(b, 14); a ^= c; a -= Rot(c, 11); b ^= a; b -= Rot(a, 25); c ^= b; c -= Rot(b, 16);
    a ^= c; a -= Rot(c, 4); b ^= a; b -= Rot(a, 14); c ^= b; c -= Rot(b, 24);
}
inline uint32_t Hash2(uint32_t kx, uint32_t ky) {
    uint32_t a, b, c;
    a = b = c = 0xdeadbeefu + (2u << 2) + 13u;
    b += ky; a += kx;
    Final(a, b, c);
    return c;
}
inline uint32_t Hash3(uint32_t kx, uint32_t ky, uint32_t kz) {
    uint32_t a, b, c;
    a = b = c = 0xdeadbeefu + (3u << 2) + 13u;
    c += kz; b += ky; a += kx;
    Final(a, b, c);
    return c;
}
inline float Hash2ToFloat(float x, float y) {
    uint32_t ux, uy;
    std::memcpy(&ux, &x, 4); std::memcpy(&uy, &y, 4);
    return float(Hash2(ux, uy)) * (1.0f / 4294967295.0f);
}
inline float Fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
inline float Negate(float v, int c) { return c ? -v : v; }
inline float Grad3(int hash, float x, float y, float z) {
    const int h = hash & 15;
    const float u = h < 8 ? x : y;
    const float vt = (h == 12 || h == 14) ? x : z;
    const float v = h < 4 ? y : vt;
    return Negate(u, h & 1) + Negate(v, h & 2);
}
inline float TriMix(float v0, float v1, float v2, float v3, float v4, float v5, float v6, float v7, float x, float y, float z) {
    const float x1 = 1.0f - x, y1 = 1.0f - y, z1 = 1.0f - z;
    return z1 * (y1 * (v0 * x1 + v1 * x) + y * (v2 * x1 + v3 * x)) + z * (y1 * (v4 * x1 + v5 * x) + y * (v6 * x1 + v7 * x));
}
float Perlin3(float x, float y, float z) {
    const float fxl = std::floor(x), fyl = std::floor(y), fzl = std::floor(z);
    const int X = int(fxl), Y = int(fyl), Z = int(fzl);
    const float fx = x - fxl, fy = y - fyl, fz = z - fzl;
    const float u = Fade(fx), v = Fade(fy), w = Fade(fz);
    const uint32_t ux = uint32_t(X), uy = uint32_t(Y), uz = uint32_t(Z);
    return TriMix(Grad3(int(Hash3(ux, uy, uz)), fx, fy, fz),
                  Grad3(int(Hash3(ux + 1, uy, uz)), fx - 1.0f, fy, fz),
                  Grad3(int(Hash3(ux, uy + 1, uz)), fx, fy - 1.0f, fz),
                  Grad3(int(Hash3(ux + 1, uy + 1, uz)), fx - 1.0f, fy - 1.0f, fz),
                  Grad3(int(Hash3(ux, uy, uz + 1)), fx, fy, fz - 1.0f),
                  Grad3(int(Hash3(ux + 1, uy, uz + 1)), fx - 1.0f, fy, fz - 1.0f),
                  Grad3(int(Hash3(ux, uy + 1, uz + 1)), fx, fy - 1.0f, fz - 1.0f),
                  Grad3(int(Hash3(ux + 1, uy + 1, uz + 1)), fx - 1.0f, fy - 1.0f, fz - 1.0f), u, v, w);
}
// signed noise (-1..1): Cycles repeats it every 100000 units and scales it
float SNoise3(Vec p) {
    const float cx = std::fabs(p.x) >= 1000000.0f ? 0.5f : 0.0f, cy = std::fabs(p.y) >= 1000000.0f ? 0.5f : 0.0f, cz = std::fabs(p.z) >= 1000000.0f ? 0.5f : 0.0f;
    p.x = std::fmod(p.x, 100000.0f) + cx; p.y = std::fmod(p.y, 100000.0f) + cy; p.z = std::fmod(p.z, 100000.0f) + cz;
    return 0.9820f * Perlin3(p.x, p.y, p.z);
}
inline Vec Scaled(Vec p, float s) { return {p.x * s, p.y * s, p.z * s}; }
inline Vec Plus(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline float Mixf(float a, float b, float t) { return a + (b - a) * t; }

float Fbm(Vec p, float detail, float roughness, float lacunarity, bool normalize) {
    float scale = 1.0f, amp = 1.0f, maxamp = 0.0f, sum = 0.0f;
    for (int i = 0; i <= int(detail); ++i) {
        sum += SNoise3(Scaled(p, scale)) * amp;
        maxamp += amp; amp *= roughness; scale *= lacunarity;
    }
    const float rmd = detail - std::floor(detail);
    if (rmd != 0.0f) {
        const float sum2 = sum + SNoise3(Scaled(p, scale)) * amp;
        return normalize ? Mixf(0.5f * sum / maxamp + 0.5f, 0.5f * sum2 / (maxamp + amp) + 0.5f, rmd) : Mixf(sum, sum2, rmd);
    }
    return normalize ? 0.5f * sum / maxamp + 0.5f : sum;
}
float MultiFractal(Vec p, float detail, float roughness, float lacunarity) {
    float value = 1.0f, pwr = 1.0f, scale = 1.0f;
    for (int i = 0; i <= int(detail); ++i) {
        value *= pwr * SNoise3(Scaled(p, scale)) + 1.0f;
        pwr *= roughness; scale *= lacunarity;
    }
    const float rmd = detail - std::floor(detail);
    if (rmd != 0.0f) value *= rmd * pwr * SNoise3(Scaled(p, scale)) + 1.0f;
    return value;
}
float Ridged(Vec p, float detail, float roughness, float lacunarity, float offset, float gain) {
    float pwr = roughness;
    float signal = offset - std::fabs(SNoise3(p));
    signal *= signal;
    float value = signal;
    for (int i = 1; i <= int(detail); ++i) {
        p = Scaled(p, lacunarity);
        const float weight = std::clamp(signal * gain, 0.0f, 1.0f);
        signal = offset - std::fabs(SNoise3(p));
        signal *= signal; signal *= weight;
        value += signal * pwr;
        pwr *= roughness;
    }
    return value;
}
float NoiseSelect(const std::string& type, Vec p, float detail, float roughness, float lacunarity, float offset, float gain, bool normalize) {
    if (type == "multifractal") return MultiFractal(p, detail, roughness, lacunarity);
    if (type == "ridged_multifractal") return Ridged(p, detail, roughness, lacunarity, offset, gain);
    return Fbm(p, detail, roughness, lacunarity, normalize);   // fbm (and the rest, as fbm)
}
Vec Offset3(float seed) { return {100.0f + Hash2ToFloat(seed, 0.0f) * 100.0f, 100.0f + Hash2ToFloat(seed, 1.0f) * 100.0f, 100.0f + Hash2ToFloat(seed, 2.0f) * 100.0f}; }


// ---- Voronoi, 3D (kernel/svm/voronoi.h) ----
struct I3 { int32_t x, y, z; };
inline I3 Pcg3(I3 v) {   // hash_pcg3d_i, with wrapping arithmetic
    uint32_t x = uint32_t(v.x) * 1664525u + 1013904223u, y = uint32_t(v.y) * 1664525u + 1013904223u, z = uint32_t(v.z) * 1664525u + 1013904223u;
    x += y * z; y += z * x; z += x * y;
    x ^= uint32_t(int32_t(x) >> 16); y ^= uint32_t(int32_t(y) >> 16); z ^= uint32_t(int32_t(z) >> 16);
    x += y * z; y += z * x; z += x * y;
    return {int32_t(x & 0x7FFFFFFFu), int32_t(y & 0x7FFFFFFFu), int32_t(z & 0x7FFFFFFFu)};
}
inline Vec HashCell(int x, int y, int z) {
    const I3 h = Pcg3({x, y, z});
    const float k = 1.0f / 2147483647.0f;
    return {float(h.x) * k, float(h.y) * k, float(h.z) * k};
}
struct VoronoiParams { float scale, detail, roughness, lacunarity, smoothness, exponent, randomness, maxDistance; bool normalize; int feature, metric; };
struct VoronoiOut { float distance = 0; Vec colour, position; };
inline Vec Sub(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float VDistance(Vec a, Vec b, const VoronoiParams& p) {
    const Vec d = Sub(a, b);
    const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
    if (p.metric == 1) return ax + ay + az;
    if (p.metric == 2) return (std::max)(ax, (std::max)(ay, az));
    if (p.metric == 3) return std::pow(std::pow(ax, p.exponent) + std::pow(ay, p.exponent) + std::pow(az, p.exponent), 1.0f / p.exponent);
    return std::sqrt(Dot(d, d));
}
float VBound(Vec a, Vec b, const VoronoiParams& p) {
    const Vec d = Sub(a, b);
    const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
    if (p.metric == 1) return ax + ay + az;
    if (p.metric == 2) return (std::max)(ax, (std::max)(ay, az));
    if (p.metric == 3) return std::pow(ax, p.exponent) + std::pow(ay, p.exponent) + std::pow(az, p.exponent);
    return Dot(d, d);
}
Vec CellPoint(int i, int j, int k, int cx, int cy, int cz, float randomness) {
    const Vec h = HashCell(cx + i, cy + j, cz + k);
    return {float(i) + h.x * randomness, float(j) + h.y * randomness, float(k) + h.z * randomness};
}
VoronoiOut VoronoiF1(const VoronoiParams& p, Vec coord) {
    const Vec cell = {std::floor(coord.x), std::floor(coord.y), std::floor(coord.z)};
    const Vec local = Sub(coord, cell);
    const int cx = int(cell.x), cy = int(cell.y), cz = int(cell.z);
    float minDistance = 3.4e38f;
    int ti = 0, tj = 0, tk = 0;
    Vec target;
    for (int k = -1; k <= 1; ++k) for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        const Vec point = CellPoint(i, j, k, cx, cy, cz, p.randomness);
        const float d = VBound(point, local, p);
        if (d < minDistance) { ti = i; tj = j; tk = k; minDistance = d; target = point; }
    }
    VoronoiOut o;
    o.distance = VDistance(target, local, p);
    o.colour = HashCell(cx + ti, cy + tj, cz + tk);
    o.position = {target.x + cell.x, target.y + cell.y, target.z + cell.z};
    return o;
}
float SmoothStep01(float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
VoronoiOut VoronoiSmoothF1(const VoronoiParams& p, Vec coord) {
    const Vec cell = {std::floor(coord.x), std::floor(coord.y), std::floor(coord.z)};
    const Vec local = Sub(coord, cell);
    const int cx = int(cell.x), cy = int(cell.y), cz = int(cell.z);
    float smoothDistance = 0.0f, h = -1.0f;
    Vec smoothColour, smoothPosition;
    for (int k = -2; k <= 2; ++k) for (int j = -2; j <= 2; ++j) for (int i = -2; i <= 2; ++i) {
        const Vec point = CellPoint(i, j, k, cx, cy, cz, p.randomness);
        const float d = VDistance(point, local, p);
        h = h == -1.0f ? 1.0f : SmoothStep01(0.5f + 0.5f * (smoothDistance - d) / p.smoothness);
        float correction = p.smoothness * h * (1.0f - h);
        smoothDistance = Mixf(smoothDistance, d, h) - correction;
        correction /= 1.0f + 3.0f * p.smoothness;
        const Vec colour = HashCell(cx + i, cy + j, cz + k);
        smoothColour = {Mixf(smoothColour.x, colour.x, h) - correction, Mixf(smoothColour.y, colour.y, h) - correction, Mixf(smoothColour.z, colour.z, h) - correction};
        smoothPosition = {Mixf(smoothPosition.x, point.x, h) - correction, Mixf(smoothPosition.y, point.y, h) - correction, Mixf(smoothPosition.z, point.z, h) - correction};
    }
    VoronoiOut o;
    o.distance = smoothDistance; o.colour = smoothColour;
    o.position = {cell.x + smoothPosition.x, cell.y + smoothPosition.y, cell.z + smoothPosition.z};
    return o;
}
VoronoiOut VoronoiF2(const VoronoiParams& p, Vec coord) {
    const Vec cell = {std::floor(coord.x), std::floor(coord.y), std::floor(coord.z)};
    const Vec local = Sub(coord, cell);
    const int cx = int(cell.x), cy = int(cell.y), cz = int(cell.z);
    float d1 = 3.4e38f, d2 = 3.4e38f;
    int o2i = 0, o2j = 0, o2k = 0, o1i = 0, o1j = 0, o1k = 0;
    Vec p1, p2;
    for (int k = -1; k <= 1; ++k) for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        const Vec point = CellPoint(i, j, k, cx, cy, cz, p.randomness);
        const float d = VDistance(point, local, p);
        if (d < d1) { d2 = d1; d1 = d; o2i = o1i; o2j = o1j; o2k = o1k; o1i = i; o1j = j; o1k = k; p2 = p1; p1 = point; }
        else if (d < d2) { d2 = d; o2i = i; o2j = j; o2k = k; p2 = point; }
    }
    VoronoiOut o;
    o.distance = d2; o.colour = HashCell(cx + o2i, cy + o2j, cz + o2k);
    o.position = {p2.x + cell.x, p2.y + cell.y, p2.z + cell.z};
    return o;
}
Vec NormalizedVec(Vec v) { const float l = std::sqrt(Dot(v, v)); return l > 0.0f ? Vec{v.x / l, v.y / l, v.z / l} : v; }
float VoronoiEdge(const VoronoiParams& p, Vec coord) {
    const Vec cell = {std::floor(coord.x), std::floor(coord.y), std::floor(coord.z)};
    const Vec local = Sub(coord, cell);
    const int cx = int(cell.x), cy = int(cell.y), cz = int(cell.z);
    Vec toClosest;
    float minDistance = 3.4e38f;
    for (int k = -1; k <= 1; ++k) for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        const Vec v = Sub(CellPoint(i, j, k, cx, cy, cz, p.randomness), local);
        const float d = Dot(v, v);
        if (d < minDistance) { minDistance = d; toClosest = v; }
    }
    minDistance = 3.4e38f;
    for (int k = -1; k <= 1; ++k) for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        const Vec v = Sub(CellPoint(i, j, k, cx, cy, cz, p.randomness), local);
        const Vec perpendicular = Sub(v, toClosest);
        if (Dot(perpendicular, perpendicular) > 0.0001f) {
            const Vec mid = {(toClosest.x + v.x) * 0.5f, (toClosest.y + v.y) * 0.5f, (toClosest.z + v.z) * 0.5f};
            minDistance = (std::min)(minDistance, Dot(mid, NormalizedVec(perpendicular)));
        }
    }
    return minDistance;
}
float VoronoiRadius(const VoronoiParams& p, Vec coord) {
    const Vec cell = {std::floor(coord.x), std::floor(coord.y), std::floor(coord.z)};
    const Vec local = Sub(coord, cell);
    const int cx = int(cell.x), cy = int(cell.y), cz = int(cell.z);
    Vec closest;
    int oi = 0, oj = 0, ok = 0;
    float minSq = 3.4e38f;
    for (int k = -1; k <= 1; ++k) for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        const Vec point = CellPoint(i, j, k, cx, cy, cz, p.randomness);
        const Vec d = Sub(point, local);
        if (Dot(d, d) < minSq) { minSq = Dot(d, d); closest = point; oi = i; oj = j; ok = k; }
    }
    minSq = 3.4e38f;
    Vec second;
    for (int k = -1; k <= 1; ++k) for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        if (!i && !j && !k) continue;
        const Vec point = CellPoint(oi + i, oj + j, ok + k, cx, cy, cz, p.randomness);
        const Vec d = Sub(closest, point);
        if (Dot(d, d) < minSq) { minSq = Dot(d, d); second = point; }
    }
    const Vec d = Sub(second, closest);
    return std::sqrt(Dot(d, d)) * 0.5f;
}
float VoronoiEdgeFractal(const VoronoiParams& p, Vec coord) {
    float amplitude = 1.0f, maxAmplitude = p.maxDistance, scale = 1.0f, distance = 8.0f;
    const bool zero = p.detail == 0.0f || p.roughness == 0.0f;
    for (int i = 0; i <= int(std::ceil(p.detail)); ++i) {
        const float octave = VoronoiEdge(p, Scaled(coord, scale));
        if (zero) { distance = octave; break; }
        if (float(i) <= p.detail) {
            maxAmplitude = Mixf(maxAmplitude, p.maxDistance / scale, amplitude);
            distance = Mixf(distance, (std::min)(distance, octave / scale), amplitude);
            scale *= p.lacunarity; amplitude *= p.roughness;
        } else {
            const float remainder = p.detail - std::floor(p.detail);
            if (remainder != 0.0f) {
                const float lerpAmplitude = Mixf(maxAmplitude, p.maxDistance / scale, amplitude);
                maxAmplitude = Mixf(maxAmplitude, lerpAmplitude, remainder);
                const float lerpDistance = Mixf(distance, (std::min)(distance, octave / scale), amplitude);
                distance = Mixf(distance, (std::min)(distance, lerpDistance), remainder);
            }
        }
    }
    if (p.normalize) distance /= maxAmplitude;
    return distance;
}
VoronoiOut VoronoiFractal(const VoronoiParams& p, Vec coord) {
    float amplitude = 1.0f, maxAmplitude = 0.0f, scale = 1.0f;
    VoronoiOut out;
    const bool zero = p.detail == 0.0f || p.roughness == 0.0f;
    for (int i = 0; i <= int(std::ceil(p.detail)); ++i) {
        const Vec at = Scaled(coord, scale);
        const VoronoiOut octave = p.feature == 1 ? VoronoiF2(p, at) : (p.feature == 2 && p.smoothness != 0.0f) ? VoronoiSmoothF1(p, at) : VoronoiF1(p, at);
        if (zero) { maxAmplitude = 1.0f; out = octave; break; }
        if (float(i) <= p.detail) {
            maxAmplitude += amplitude;
            out.distance += octave.distance * amplitude;
            out.colour = Plus(out.colour, Scaled(octave.colour, amplitude));
            const Vec scaledPosition = Scaled(octave.position, 1.0f / scale);
            out.position = {Mixf(out.position.x, scaledPosition.x, amplitude), Mixf(out.position.y, scaledPosition.y, amplitude), Mixf(out.position.z, scaledPosition.z, amplitude)};
            scale *= p.lacunarity; amplitude *= p.roughness;
        } else {
            const float remainder = p.detail - std::floor(p.detail);
            if (remainder != 0.0f) {
                maxAmplitude = Mixf(maxAmplitude, maxAmplitude + amplitude, remainder);
                out.distance = Mixf(out.distance, out.distance + octave.distance * amplitude, remainder);
                out.colour = {Mixf(out.colour.x, out.colour.x + octave.colour.x * amplitude, remainder), Mixf(out.colour.y, out.colour.y + octave.colour.y * amplitude, remainder), Mixf(out.colour.z, out.colour.z + octave.colour.z * amplitude, remainder)};
                const Vec scaledPosition = Scaled(octave.position, 1.0f / scale);
                const Vec blended = {Mixf(out.position.x, scaledPosition.x, amplitude), Mixf(out.position.y, scaledPosition.y, amplitude), Mixf(out.position.z, scaledPosition.z, amplitude)};
                out.position = {Mixf(out.position.x, blended.x, remainder), Mixf(out.position.y, blended.y, remainder), Mixf(out.position.z, blended.z, remainder)};
            }
        }
    }
    if (p.normalize) { out.distance /= maxAmplitude * p.maxDistance; out.colour = Scaled(out.colour, 1.0f / maxAmplitude); }
    out.position = p.scale != 0.0f ? Scaled(out.position, 1.0f / p.scale) : Vec{};
    return out;
}

// ---- evaluation ----
struct Ctx { const Graph* graph; Vec g, o; };
Vec Eval(const Ctx& c, const Input& in, int depth);

// a colour wired to a number becomes its luminance, as in Cycles
float F(const Ctx& c, const Input& in, int depth) {
    const Vec v = Eval(c, in, depth);
    if (in.node >= 0 && in.output == "color") return 0.2126f * v.x + 0.7152f * v.y + 0.0722f * v.z;
    return v.x;
}

enum MathOp { Add = 1, Subtract, Multiply, Divide, MultiplyAdd, Power, Logarithm, Sqrt, InverseSqrt, Absolute, Exponent, Minimum, Maximum, LessThan, GreaterThan, Sign, Compare,
              Round, Floor, Ceil, Truncate, Fraction, Modulo, Wrap, Snap, PingPong, Sine, Cosine, Tangent, ArcSine, ArcCosine, ArcTangent, ArcTan2, Sinh, Cosh, Tanh, Radians, Degrees, SmoothMin, SmoothMax };
const struct { const char* name; int op; } kMath[] = {
    {"add", Add}, {"subtract", Subtract}, {"multiply", Multiply}, {"divide", Divide}, {"multiply_add", MultiplyAdd}, {"power", Power}, {"logarithm", Logarithm}, {"sqrt", Sqrt},
    {"inverse_sqrt", InverseSqrt}, {"absolute", Absolute}, {"exponent", Exponent}, {"minimum", Minimum}, {"maximum", Maximum}, {"less_than", LessThan}, {"greater_than", GreaterThan},
    {"sign", Sign}, {"compare", Compare}, {"round", Round}, {"floor", Floor}, {"ceil", Ceil}, {"trunc", Truncate}, {"fraction", Fraction}, {"modulo", Modulo}, {"wrap", Wrap},
    {"snap", Snap}, {"pingpong", PingPong}, {"sine", Sine}, {"cosine", Cosine}, {"tangent", Tangent}, {"arcsine", ArcSine}, {"arccosine", ArcCosine}, {"arctangent", ArcTangent},
    {"arctan2", ArcTan2}, {"sinh", Sinh}, {"cosh", Cosh}, {"tanh", Tanh}, {"radians", Radians}, {"degrees", Degrees}, {"smooth_min", SmoothMin}, {"smooth_max", SmoothMax}};

float WrapValue(float v, float a, float b) { const float range = b - a; return range != 0.0f ? v - range * std::floor((v - a) / range) : a; }

float MathValue(int op, float a, float b, float c) {
    switch (op) {
    case Add: return a + b;
    case Subtract: return a - b;
    case Multiply: return a * b;
    case Divide: return b != 0.0f ? a / b : 0.0f;
    case MultiplyAdd: return a * b + c;
    case Power: return (a >= 0.0f || b == std::floor(b)) ? std::pow(a, b) : 0.0f;
    case Logarithm: return a > 0.0f && b > 0.0f ? std::log(a) / std::log(b) : 0.0f;
    case Sqrt: return a > 0.0f ? std::sqrt(a) : 0.0f;
    case InverseSqrt: return a > 0.0f ? 1.0f / std::sqrt(a) : 0.0f;
    case Absolute: return std::fabs(a);
    case Exponent: return std::exp(a);
    case Minimum: return (std::min)(a, b);
    case Maximum: return (std::max)(a, b);
    case LessThan: return a < b ? 1.0f : 0.0f;
    case GreaterThan: return a > b ? 1.0f : 0.0f;
    case Sign: return a > 0.0f ? 1.0f : a < 0.0f ? -1.0f : 0.0f;
    case Compare: return std::fabs(a - b) <= (std::max)(c, 1e-5f) ? 1.0f : 0.0f;
    case Round: return std::floor(a + 0.5f);
    case Floor: return std::floor(a);
    case Ceil: return std::ceil(a);
    case Truncate: return std::trunc(a);
    case Fraction: return a - std::floor(a);
    case Modulo: return b != 0.0f ? std::fmod(a, b) : 0.0f;
    case Wrap: return WrapValue(a, b, c);
    case Snap: return b != 0.0f ? std::floor(a / b) * b : 0.0f;
    case PingPong: return b != 0.0f ? std::fabs(WrapValue(a - b, 0.0f, b * 2.0f) - b) : 0.0f;
    case Sine: return std::sin(a);
    case Cosine: return std::cos(a);
    case Tangent: return std::tan(a);
    case ArcSine: return a <= 1.0f && a >= -1.0f ? std::asin(a) : 0.0f;
    case ArcCosine: return a <= 1.0f && a >= -1.0f ? std::acos(a) : 0.0f;
    case ArcTangent: return std::atan(a);
    case ArcTan2: return std::atan2(a, b);
    case Sinh: return std::sinh(a);
    case Cosh: return std::cosh(a);
    case Tanh: return std::tanh(a);
    case Radians: return a * 0.017453292519943295f;
    case Degrees: return a * 57.29577951308232f;
    case SmoothMin: { if (c == 0.0f) return (std::min)(a, b); const float h = (std::max)(c - std::fabs(a - b), 0.0f) / c; return (std::min)(a, b) - h * h * h * c * (1.0f / 6.0f); }
    case SmoothMax: { if (c == 0.0f) return (std::max)(a, b); const float h = (std::max)(c - std::fabs(a - b), 0.0f) / c; return (std::max)(a, b) + h * h * h * c * (1.0f / 6.0f); }
    }
    return 0.0f;
}

bool Is(const std::string& s, const char* what) { return s == what; }

Vec Eval(const Ctx& c, const Input& in, int depth) {
    if (in.node < 0 || in.node >= int(c.graph->nodes.size()) || depth > 32) return in.value;
    const Node& n = c.graph->nodes[size_t(in.node)];
    const int d = depth + 1;
    switch (n.kind) {
    case Constant: return n.in[0].value;
    case Coordinates: return in.output == "object" ? c.o : c.g;   // Generated (the default) or Object
    case Noise: {
        Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : c.o;
        p = Scaled(p, F(c, n.in[1], d));
        const float detail = std::clamp(F(c, n.in[2], d), 0.0f, 15.0f), roughness = std::clamp(F(c, n.in[3], d), 0.0f, 1.0f), lacunarity = F(c, n.in[4], d);
        const float distortion = F(c, n.in[5], d), offset = F(c, n.in[6], d), gain = F(c, n.in[7], d);
        const bool normalize = n.p[0] > 0.5f;
        if (distortion != 0.0f) {
            const Vec a = Offset3(0.0f), b = Offset3(1.0f), e = Offset3(2.0f);
            p = Plus(p, {SNoise3(Plus(p, a)) * distortion, SNoise3(Plus(p, b)) * distortion, SNoise3(Plus(p, e)) * distortion});
        }
        const float value = NoiseSelect(n.mode, p, detail, roughness, lacunarity, offset, gain, normalize);
        if (in.output == "color") {
            return {value, NoiseSelect(n.mode, Plus(p, Offset3(3.0f)), detail, roughness, lacunarity, offset, gain, normalize),
                    NoiseSelect(n.mode, Plus(p, Offset3(4.0f)), detail, roughness, lacunarity, offset, gain, normalize)};
        }
        return {value, value, value};
    }
    case Gradient: {
        const Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : c.o;
        float r = 0.0f;
        switch (n.op) {
        case 1: { const float x = (std::max)(p.x, 0.0f); r = x * x; break; }                              // quadratic
        case 2: { const float x = std::clamp(p.x, 0.0f, 1.0f); r = x * x * (3.0f - 2.0f * x); break; }    // easing
        case 3: r = (p.x + p.y) * 0.5f; break;                                                           // diagonal
        case 4: r = std::atan2(p.y, p.x) / (2.0f * 3.14159265f) + 0.5f; break;                            // radial
        case 5: { const float s = (std::max)(1.0f - std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), 0.0f); r = s * s; break; }   // quadratic sphere
        case 6: r = (std::max)(1.0f - std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), 0.0f); break;         // spherical
        default: r = p.x; break;                                                                         // linear
        }
        r = std::clamp(r, 0.0f, 1.0f);
        return {r, r, r};
    }
    case Math: {
        float v = MathValue(n.op, F(c, n.in[0], d), F(c, n.in[1], d), F(c, n.in[2], d));
        if (n.p[0] > 0.5f) v = std::clamp(v, 0.0f, 1.0f);
        return {v, v, v};
    }
    case MapRange: {
        const float value = F(c, n.in[0], d), fromMin = F(c, n.in[1], d), fromMax = F(c, n.in[2], d), toMin = F(c, n.in[3], d), toMax = F(c, n.in[4], d), steps = F(c, n.in[5], d);
        float r = 0.0f;
        if (fromMax != fromMin) {
            float f = (value - fromMin) / (fromMax - fromMin);
            if (n.op == 1) f = steps > 0.0f ? std::floor(f * (steps + 1.0f)) / steps : 0.0f;
            else if (n.op == 2) { f = std::clamp(f, 0.0f, 1.0f); f = f * f * (3.0f - 2.0f * f); }
            else if (n.op == 3) { f = std::clamp(f, 0.0f, 1.0f); f = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f); }
            r = toMin + f * (toMax - toMin);
        }
        if (n.p[0] > 0.5f) r = toMin > toMax ? std::clamp(r, toMax, toMin) : std::clamp(r, toMin, toMax);
        return {r, r, r};
    }
    case Clamp: {
        const float v = F(c, n.in[0], d), a = F(c, n.in[1], d), b = F(c, n.in[2], d);
        const float r = n.op == 1 ? std::clamp(v, (std::min)(a, b), (std::max)(a, b)) : (std::min)((std::max)(v, a), b);
        return {r, r, r};
    }
    case MixFloat: {
        float f = F(c, n.in[0], d);
        if (n.p[0] > 0.5f) f = std::clamp(f, 0.0f, 1.0f);
        const float r = Mixf(F(c, n.in[1], d), F(c, n.in[2], d), f);
        return {r, r, r};
    }
    case Mapping: {
        Vec v = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : c.o;
        const Vec t = Eval(c, n.in[1], d), r = Eval(c, n.in[2], d), s = Eval(c, n.in[3], d);
        const float rx = r.x * 0.017453292f, ry = r.y * 0.017453292f, rz = r.z * 0.017453292f;
        const float cx = std::cos(rx), sx = std::sin(rx), cy = std::cos(ry), sy = std::sin(ry), cz = std::cos(rz), sz = std::sin(rz);
        // R = Rz * Ry * Rx
        const float m[3][3] = {{cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx}, {sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx}, {-sy, cy * sx, cy * cx}};
        auto rotate = [&](Vec a) { return Vec{m[0][0] * a.x + m[0][1] * a.y + m[0][2] * a.z, m[1][0] * a.x + m[1][1] * a.y + m[1][2] * a.z, m[2][0] * a.x + m[2][1] * a.y + m[2][2] * a.z}; };
        if (n.mode == "Texture") {   // the other way round: take the location off, turn back, divide by the scale
            v = {v.x - t.x, v.y - t.y, v.z - t.z};
            v = {m[0][0] * v.x + m[1][0] * v.y + m[2][0] * v.z, m[0][1] * v.x + m[1][1] * v.y + m[2][1] * v.z, m[0][2] * v.x + m[1][2] * v.y + m[2][2] * v.z};
            return {s.x != 0.0f ? v.x / s.x : 0.0f, s.y != 0.0f ? v.y / s.y : 0.0f, s.z != 0.0f ? v.z / s.z : 0.0f};
        }
        v = rotate({v.x * s.x, v.y * s.y, v.z * s.z});
        if (n.mode == "Point") v = {v.x + t.x, v.y + t.y, v.z + t.z};
        return v;
    }
    case SeparateXYZ: {
        const Vec v = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : c.o;
        const float r = in.output == "y" ? v.y : in.output == "z" ? v.z : v.x;
        return {r, r, r};
    }
    case RgbToBw: { const Vec v = Eval(c, n.in[0], d); const float r = 0.2126f * v.x + 0.7152f * v.y + 0.0722f * v.z; return {r, r, r}; }
    case Invert: {
        const float f = F(c, n.in[0], d);
        const Vec v = Eval(c, n.in[1], d);
        return {Mixf(v.x, 1.0f - v.x, f), Mixf(v.y, 1.0f - v.y, f), Mixf(v.z, 1.0f - v.z, f)};
    }
    case Voronoi: {
        Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : c.o;
        VoronoiParams params;
        params.scale = F(c, n.in[1], d);
        params.detail = std::clamp(F(c, n.in[2], d), 0.0f, 15.0f);
        params.roughness = std::clamp(F(c, n.in[3], d), 0.0f, 1.0f);
        params.lacunarity = F(c, n.in[4], d);
        params.smoothness = std::clamp(F(c, n.in[5], d) / 2.0f, 0.0f, 0.5f);
        params.exponent = F(c, n.in[6], d);
        params.randomness = std::clamp(F(c, n.in[7], d), 0.0f, 1.0f);
        params.normalize = n.p[0] > 0.5f;
        params.metric = int(n.p[1] + 0.5f);
        params.feature = n.op;   // 0 f1, 1 f2, 2 smooth f1, 3 distance to edge, 4 n-sphere radius
        params.maxDistance = 0.0f;
        p = Scaled(p, params.scale);
        if (params.feature == 3) {
            params.maxDistance = 0.5f + 0.5f * params.randomness;
            const float e = VoronoiEdgeFractal(params, p);
            return {e, e, e};
        }
        if (params.feature == 4) { const float r = VoronoiRadius(params, p); return {r, r, r}; }
        const float half = 0.5f + 0.5f * params.randomness;
        params.maxDistance = VDistance({0, 0, 0}, {half, half, half}, params) * (params.feature == 1 ? 2.0f : 1.0f);
        const VoronoiOut o = VoronoiFractal(params, p);
        if (in.output == "color") return o.colour;
        if (in.output == "position") return o.position;
        return {o.distance, o.distance, o.distance};
    }
    case Image: {
        const Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : c.g;
        const int w = n.imageWidth, h = n.imageHeight;
        if (!n.image || w < 1 || h < 1) return {0, 0, 0};
        float u = p.x, v = p.y;
        const std::string& ext = n.mode;
        if (ext == "clip" && (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)) return {0, 0, 0};
        auto wrap = [&](float x) {
            if (ext == "repeat") return x - std::floor(x);
            if (ext == "mirror") { const float f = x - 2.0f * std::floor(x * 0.5f); return f > 1.0f ? 2.0f - f : f; }
            return std::clamp(x, 0.0f, 1.0f);
        };
        auto texel = [&](int x, int y, float out[4]) {
            if (ext == "repeat" || ext == "mirror") { x = ((x % w) + w) % w; y = ((y % h) + h) % h; }
            else { x = std::clamp(x, 0, w - 1); y = std::clamp(y, 0, h - 1); }
            const uint8_t* q = n.image->data() + (size_t(y) * size_t(w) + size_t(x)) * 4;
            for (int i = 0; i < 4; ++i) out[i] = float(q[i]) * (1.0f / 255.0f);
        };
        u = wrap(u); v = wrap(v);
        float rgba[4];
        if (n.p[0] > 0.5f) texel(int(std::floor(u * float(w))), int(std::floor(v * float(h))), rgba);
        else {
            const float fx = u * float(w) - 0.5f, fy = v * float(h) - 0.5f;
            const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
            const float tx = fx - float(x0), ty = fy - float(y0);
            float a[4], b[4], cc[4], e[4];
            texel(x0, y0, a); texel(x0 + 1, y0, b); texel(x0, y0 + 1, cc); texel(x0 + 1, y0 + 1, e);
            for (int i = 0; i < 4; ++i) rgba[i] = Mixf(Mixf(a[i], b[i], tx), Mixf(cc[i], e[i], tx), ty);
        }
        if (n.p[1] > 0.5f)   // sRGB pictures to linear
            for (int i = 0; i < 3; ++i) rgba[i] = rgba[i] <= 0.04045f ? rgba[i] / 12.92f : std::pow((rgba[i] + 0.055f) / 1.055f, 2.4f);
        if (in.output == "alpha") return {rgba[3], rgba[3], rgba[3]};
        return {rgba[0], rgba[1], rgba[2]};
    }
    case Ramp: {   // colour stops: position, r, g, b, a
        const float f = F(c, n.in[0], d);
        const std::vector<float>& s = n.ramp;
        const size_t count = s.size() / 5;
        if (!count) return {f, f, f};
        size_t k = 0;
        while (k < count && s[k * 5] < f) ++k;
        float rgba[4];
        if (n.mode == "constant" && k > 0 && k < count) for (int i = 0; i < 4; ++i) rgba[i] = s[(k - 1) * 5 + 1 + i];
        else if (k == 0) for (int i = 0; i < 4; ++i) rgba[i] = s[1 + i];
        else if (k == count) for (int i = 0; i < 4; ++i) rgba[i] = s[(count - 1) * 5 + 1 + i];
        else {
            const float a = s[(k - 1) * 5], b = s[k * 5], t = b > a ? (f - a) / (b - a) : 0.0f;
            for (int i = 0; i < 4; ++i) rgba[i] = Mixf(s[(k - 1) * 5 + 1 + i], s[k * 5 + 1 + i], t);
        }
        if (in.output == "alpha") return {rgba[3], rgba[3], rgba[3]};
        return {rgba[0], rgba[1], rgba[2]};
    }
    }
    return in.value;
}

}  // namespace

float PerlinNoise(float x, float y, float z) { return SNoise3({x, y, z}); }

void Graph::Prepare() {
    for (Node& n : nodes) {
        n.op = 0;
        if (n.kind == Math) {
            for (const auto& m : kMath) if (n.mode == m.name) n.op = m.op;
            if (!n.op) { notes.push_back("Math: '" + n.mode + "' is not worked out (taken as 0)"); }
        } else if (n.kind == Gradient) {
            static const char* names[] = {"Linear", "Quadratic", "Easing", "Diagonal", "Radial", "Quadratic Sphere", "Spherical"};
            for (int i = 0; i < 7; ++i) if (n.mode == names[i]) n.op = i;
        } else if (n.kind == MapRange) {
            n.op = n.mode == "stepped" ? 1 : n.mode == "smooth_step" ? 2 : n.mode == "smoother_step" ? 3 : 0;
        } else if (n.kind == Clamp) {
            n.op = n.mode == "range" ? 1 : 0;
        } else if (n.kind == Voronoi) {
            n.op = n.mode == "f2" ? 1 : n.mode == "smooth_f1" ? 2 : n.mode == "distance_to_edge" ? 3 : n.mode == "n_sphere_radius" ? 4 : 0;
        }
    }
}

float Density(const Graph& graph, const float g[3], const float o[3]) {
    Ctx c{&graph, {g[0], g[1], g[2]}, {o[0], o[1], o[2]}};
    return F(c, graph.root, 0);
}

void Bake(const Graph& graph, const float low[3], const float size[3], int nx, int ny, int nz, std::vector<float>& out,
          std::vector<float>* colour, std::vector<float>* emission) {
    const size_t cells = size_t(nx) * size_t(ny) * size_t(nz);
    out.assign(cells, 0.0f);
    if (colour) colour->assign(cells * 3, 1.0f);
    if (emission) emission->assign(cells * 3, 0.0f);
    auto slices = [&](int from, int to) {
        Ctx c{&graph, {}, {}};
        for (int z = from; z < to; ++z)
            for (int y = 0; y < ny; ++y)
                for (int x = 0; x < nx; ++x) {
                    c.g = {(float(x) + 0.5f) / float(nx), (float(y) + 0.5f) / float(ny), (float(z) + 0.5f) / float(nz)};
                    c.o = {low[0] + c.g.x * size[0], low[1] + c.g.y * size[1], low[2] + c.g.z * size[2]};
                    const size_t at = (size_t(z) * size_t(ny) + size_t(y)) * size_t(nx) + size_t(x);
                    const float v = F(c, graph.root, 0);
                    out[at] = v > 0.0f ? v : 0.0f;
                    if (colour) { const Vec k = Eval(c, graph.colour, 0); (*colour)[at * 3] = k.x; (*colour)[at * 3 + 1] = k.y; (*colour)[at * 3 + 2] = k.z; }
                    if (emission) {
                        const Vec k = Eval(c, graph.emission, 0);
                        const float s = F(c, graph.strength, 0);
                        (*emission)[at * 3] = k.x * s; (*emission)[at * 3 + 1] = k.y * s; (*emission)[at * 3 + 2] = k.z * s;
                    }
                }
    };
    const int threads = (std::min)((std::max)(int(std::thread::hardware_concurrency()), 1), (std::min)(nz, 16));
    if (threads <= 1) { slices(0, nz); return; }
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t) pool.emplace_back(slices, nz * t / threads, nz * (t + 1) / threads);
    for (std::thread& t : pool) t.join();
}

}  // namespace volgraph
