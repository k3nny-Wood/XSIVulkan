#include "volume_graph.h"

#include "blackbody.h"
#include "color_mix.h"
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
thread_local const RayCaster* g_caster = nullptr;
struct Ctx { const Graph* graph; Vec g, o, uv; bool surface = false; const float* attributes = nullptr; float cosine = 1.0f; };
Vec Eval(const Ctx& c, const Input& in, int depth);

// Cycles' reflectance of a dielectric, at this cosine to its normal
float Dielectric(float cosine, float eta) {
    const float c = std::fabs(cosine);
    float g = eta * eta - 1.0f + c * c;
    if (!(g > 0.0f)) return 1.0f;   // total internal reflection
    g = std::sqrt(g);
    const float a = (g - c) / (g + c), b = (c * (g + c) - 1.0f) / (c * (g - c) + 1.0f);
    return 0.5f * a * a * (1.0f + b * b);
}
// Cycles' hashes (Bob Jenkins' lookup3, util/hash.h) as numbers in 0..1
inline uint32_t Turn(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }
float Jenkins(int count, const uint32_t* k) {
    uint32_t a = 0xdeadbeefu + (uint32_t(count) << 2) + 13u, b = a, c = a;
    if (count == 4) {
        a += k[0]; b += k[1]; c += k[2];
        a -= c; a ^= Turn(c, 4); c += b; b -= a; b ^= Turn(a, 6); a += c; c -= b; c ^= Turn(b, 8); b += a;
        a -= c; a ^= Turn(c, 16); c += b; b -= a; b ^= Turn(a, 19); a += c; c -= b; c ^= Turn(b, 4); b += a;
        a += k[3];
    } else {
        if (count > 2) c += k[2];
        if (count > 1) b += k[1];
        a += k[0];
    }
    c ^= b; c -= Turn(b, 14); a ^= c; a -= Turn(c, 11); b ^= a; b -= Turn(a, 25); c ^= b; c -= Turn(b, 16);
    a ^= c; a -= Turn(c, 4); b ^= a; b -= Turn(a, 14); c ^= b; c -= Turn(b, 24);
    return float(c) * (1.0f / float(0xffffffffu));
}
// the White Noise node: hash_floatN_to_float(3) with the floats' bits (dimensions 1 takes w, 4 the vector and w)
Vec WhiteNoiseColour(int dimensions, Vec p, float w) {
    auto hash = [](std::initializer_list<float> v) {
        uint32_t k[4] = {0, 0, 0, 0};
        int n = 0;
        for (float x : v) std::memcpy(&k[n++], &x, 4);
        return Jenkins(n, k);
    };
    switch (dimensions) {
    case 1: return {hash({w}), hash({w, 1.0f}), hash({w, 2.0f})};
    case 2: return {hash({p.x, p.y}), hash({p.x, p.y, 1.0f}), hash({p.x, p.y, 2.0f})};
    case 4: return {hash({p.x, p.y, p.z, w}), hash({w, p.x, p.y, p.z}), hash({p.z, w, p.x, p.y})};
    default: return {hash({p.x, p.y, p.z}), hash({p.x, p.y, p.z, 1.0f}), hash({p.x, p.y, p.z, 2.0f})};
    }
}


// Cycles' Gabor Texture (kernel/svm/gabor.h): eight impulses in each cell of the 3x3 (or 3x3x3) neighbourhood, summed as a phasor
inline uint32_t BitsOf(float x) { uint32_t u; std::memcpy(&u, &x, 4); return u; }
float HashF(float a, float b, float c) { const uint32_t k[3] = {BitsOf(a), BitsOf(b), BitsOf(c)}; return Jenkins(3, k); }
float HashF(float a, float b, float c, float d) { const uint32_t k[4] = {BitsOf(a), BitsOf(b), BitsOf(c), BitsOf(d)}; return Jenkins(4, k); }
void GaborKernel(float distanceSquared, float angle, float out[2]) {
    const float pi = 3.14159265358979f;
    const float envelope = std::exp(-pi * distanceSquared) * (0.5f + 0.5f * std::cos(pi * distanceSquared));
    out[0] = envelope * std::cos(angle); out[1] = envelope * std::sin(angle);
}
void Gabor2D(float px, float py, float frequency, float isotropy, float base, float sum[2]) {
    const float pi = 3.14159265358979f;
    const float cx = std::floor(px), cy = std::floor(py), lx = px - cx, ly = py - cy;
    sum[0] = sum[1] = 0.0f;
    for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        const float cellx = cx + float(i), celly = cy + float(j), x = lx - float(i), y = ly - float(j);
        for (int k = 0; k < 8; ++k) {
            const float orientation = base + (HashF(cellx, celly, float(k * 3)) - 0.5f) * pi * isotropy;
            const float centreX = HashF(cellx, celly, float(k * 3 + 1)), centreY = HashF(float(k * 3 + 1), cellx, celly);
            const float dx = x - centreX, dy = y - centreY, d2 = dx * dx + dy * dy;
            if (d2 >= 1.0f) continue;
            const float weight = HashF(cellx, celly, float(k * 3 + 2)) < 0.5f ? -1.0f : 1.0f;
            const float angle = 2.0f * pi * (dx * frequency * std::cos(orientation) + dy * frequency * std::sin(orientation));
            float v[2]; GaborKernel(d2, angle, v);
            sum[0] += weight * v[0]; sum[1] += weight * v[1];
        }
    }
}
void Gabor3D(Vec p, float frequency, float isotropy, Vec base, float sum[2]) {
    const float pi = 3.14159265358979f;
    const float cx = std::floor(p.x), cy = std::floor(p.y), cz = std::floor(p.z);
    const float lx = p.x - cx, ly = p.y - cy, lz = p.z - cz;
    sum[0] = sum[1] = 0.0f;
    for (int a = -1; a <= 1; ++a) for (int b = -1; b <= 1; ++b) for (int i = -1; i <= 1; ++i) {
        const float cellx = cx + float(i), celly = cy + float(b), cellz = cz + float(a);
        const float x = lx - float(i), y = ly - float(b), z = lz - float(a);
        for (int k = 0; k < 8; ++k) {
            // the kernel's centre: hash_float4_to_float3 of (cell, k * 3 + 1)
            const float s = float(k * 3 + 1);
            const float ox = HashF(cellx, celly, cellz, s), oy = HashF(cellz, cellx, s, celly), oz = HashF(s, cellz, celly, cellx);
            const float dx = x - ox, dy = y - oy, dz = z - oz, d2 = dx * dx + dy * dy + dz * dz;
            if (d2 >= 1.0f) continue;
            Vec o = base;
            if (isotropy != 0.0f) {   // random angles in spherical coordinates
                const float t = float(k * 3);
                const float ra = HashF(cellx, celly, cellz, t) * pi, rb = HashF(cellz, cellx, t, celly) * pi;
                const float inclination = std::acos(base.z) + ra * isotropy;
                const float azimuth = (base.y < 0.0f ? -1.0f : 1.0f) * std::acos(base.x / std::sqrt(base.x * base.x + base.y * base.y)) + rb * isotropy;
                o = {std::sin(inclination) * std::cos(azimuth), std::sin(inclination) * std::sin(azimuth), std::cos(inclination)};
            }
            const float weight = HashF(cellx, celly, cellz, float(k * 3 + 2)) < 0.5f ? -1.0f : 1.0f;
            const float angle = 2.0f * pi * frequency * (dx * o.x + dy * o.y + dz * o.z);
            float v[2]; GaborKernel(d2, angle, v);
            sum[0] += weight * v[0]; sum[1] += weight * v[1];
        }
    }
}

// a colour wired to a number becomes its luminance, as in Cycles
float F(const Ctx& c, const Input& in, int depth) {
    const Vec v = Eval(c, in, depth);
    const Kind kind = in.node >= 0 && in.node < int(c.graph->nodes.size()) ? c.graph->nodes[size_t(in.node)].kind : Constant;
    const bool result = in.output == "result";   // the Mix nodes' output
    if (in.node >= 0 && (in.output == "color" || in.output == "image" || (result && kind == MixColor))) return 0.2126f * v.x + 0.7152f * v.y + 0.0722f * v.z;
    if (in.node >= 0 && (in.output == "vector" || (result && kind == MixVector))) return (v.x + v.y + v.z) / 3.0f;   // a vector wired to a number is averaged
    return v.x;
}

// what a procedural texture with nothing in its Vector is evaluated at: the point in the object's own units (the Sycles
// add-on's renderer gives it that, not Blender's 0..1 box: compared with its renders)
Vec Unwired(const Ctx& c) { return c.o; }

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

enum VectorOp { VAdd = 1, VSubtract, VMultiply, VDivide, VMultiplyAdd, VCross, VProject, VReflect, VRefract, VFaceforward, VDot, VDistance_, VLength, VScale, VNormalize,
                VSnap, VFloor, VCeil, VModulo, VFraction, VAbsolute, VMinimum, VMaximum, VWrap, VSine, VCosine, VTangent };
const struct { const char* name; int op; } kVectorMath[] = {
    {"add", VAdd}, {"subtract", VSubtract}, {"multiply", VMultiply}, {"divide", VDivide}, {"multiply_add", VMultiplyAdd}, {"cross_product", VCross}, {"project", VProject}, {"reflect", VReflect},
    {"refract", VRefract}, {"faceforward", VFaceforward}, {"dot_product", VDot}, {"distance", VDistance_}, {"length", VLength}, {"scale", VScale}, {"normalize", VNormalize}, {"snap", VSnap},
    {"floor", VFloor}, {"ceil", VCeil}, {"modulo", VModulo}, {"fraction", VFraction}, {"absolute", VAbsolute}, {"minimum", VMinimum}, {"maximum", VMaximum}, {"wrap", VWrap},
    {"sine", VSine}, {"cosine", VCosine}, {"tangent", VTangent}};

template <class F1> Vec Each(Vec a, F1 f) { return {f(a.x), f(a.y), f(a.z)}; }
template <class F2> Vec Each(Vec a, Vec b, F2 f) { return {f(a.x, b.x), f(a.y, b.y), f(a.z, b.z)}; }

// a Vector Math node; `value`: which of its two outputs is asked for
Vec VectorValue(int op, Vec a, Vec b, Vec c, float scale) {
    auto safe = [](float x, float y) { return y != 0.0f ? x / y : 0.0f; };
    switch (op) {
    case VAdd: return {a.x + b.x, a.y + b.y, a.z + b.z};
    case VSubtract: return Sub(a, b);
    case VMultiply: return {a.x * b.x, a.y * b.y, a.z * b.z};
    case VDivide: return Each(a, b, safe);
    case VMultiplyAdd: return {a.x * b.x + c.x, a.y * b.y + c.y, a.z * b.z + c.z};
    case VCross: return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    case VProject: { const float l = Dot(b, b); return l != 0.0f ? Scaled(b, Dot(a, b) / l) : Vec{}; }
    case VReflect: { const Vec n = NormalizedVec(b); return Sub(a, Scaled(n, 2.0f * Dot(n, a))); }
    case VRefract: {
        const Vec n = NormalizedVec(b);
        const float d = Dot(n, a), k = 1.0f - scale * scale * (1.0f - d * d);
        return k < 0.0f ? Vec{} : Sub(Scaled(a, scale), Scaled(n, scale * d + std::sqrt(k)));
    }
    case VFaceforward: return Dot(c, b) < 0.0f ? a : Scaled(a, -1.0f);
    case VScale: return Scaled(a, scale);
    case VNormalize: return NormalizedVec(a);
    case VSnap: return Each(a, b, [&](float x, float y) { return std::floor(safe(x, y)) * y; });
    case VFloor: return Each(a, [](float x) { return std::floor(x); });
    case VCeil: return Each(a, [](float x) { return std::ceil(x); });
    case VModulo: return Each(a, b, [](float x, float y) { return y != 0.0f ? std::fmod(x, y) : 0.0f; });
    case VFraction: return Each(a, [](float x) { return x - std::floor(x); });
    case VAbsolute: return Each(a, [](float x) { return std::fabs(x); });
    case VMinimum: return Each(a, b, [](float x, float y) { return (std::min)(x, y); });
    case VMaximum: return Each(a, b, [](float x, float y) { return (std::max)(x, y); });
    case VWrap: return {WrapValue(a.x, b.x, c.x), WrapValue(a.y, b.y, c.y), WrapValue(a.z, b.z, c.z)};
    case VSine: return Each(a, [](float x) { return std::sin(x); });
    case VCosine: return Each(a, [](float x) { return std::cos(x); });
    case VTangent: return Each(a, [](float x) { return std::tan(x); });
    }
    return {};
}

// Cycles' Hue Saturation Value node
Vec HueSaturation(Vec colour, float hue, float saturation, float value, float factor) {
    const float most = (std::max)({colour.x, colour.y, colour.z}), least = (std::min)({colour.x, colour.y, colour.z}), span = most - least;
    float h = 0.0f, s = most != 0.0f ? span / most : 0.0f, v = most;
    if (s != 0.0f) {
        const float r = (most - colour.x) / span, g = (most - colour.y) / span, b = (most - colour.z) / span;
        h = colour.x == most ? b - g : colour.y == most ? 2.0f + r - b : 4.0f + g - r;
        h /= 6.0f;
        if (h < 0.0f) h += 1.0f;
    }
    h += hue + 0.5f;
    h -= std::floor(h);
    s = std::clamp(s * saturation, 0.0f, 1.0f);
    v *= value;
    Vec rgb{v, v, v};
    if (s != 0.0f) {
        const float at = h * 6.0f, part = at - std::floor(at);
        const float p = v * (1.0f - s), q = v * (1.0f - s * part), t = v * (1.0f - s * (1.0f - part));
        switch (int(at) % 6) {
        case 0: rgb = {v, t, p}; break;
        case 1: rgb = {q, v, p}; break;
        case 2: rgb = {p, v, t}; break;
        case 3: rgb = {p, q, v}; break;
        case 4: rgb = {t, p, v}; break;
        default: rgb = {v, p, q}; break;
        }
    }
    return {(std::max)(Mixf(colour.x, rgb.x, factor), 0.0f), (std::max)(Mixf(colour.y, rgb.y, factor), 0.0f), (std::max)(Mixf(colour.z, rgb.z, factor), 0.0f)};
}

// Cycles' colour models for Separate and Combine Color (mode: 0 RGB, 1 HSV, 2 HSL)
Vec FromRgb(Vec c, int mode) {
    if (mode == 0) return c;
    const float most = (std::max)({c.x, c.y, c.z}), least = (std::min)({c.x, c.y, c.z}), span = most - least;
    const float light = (std::min)(1.0f, (most + least) / 2.0f);
    float h = 0.0f, s = 0.0f;
    if (mode == 1) s = most != 0.0f ? span / most : 0.0f;
    else if (most != least) s = light > 0.5f ? span / (2.0f - most - least) : span / (most + least);
    if (s != 0.0f && span != 0.0f) {
        h = c.x == most ? (c.y - c.z) / span + (c.y < c.z ? 6.0f : 0.0f) : c.y == most ? (c.z - c.x) / span + 2.0f : (c.x - c.y) / span + 4.0f;
        h /= 6.0f;
    }
    return {h, s, mode == 1 ? most : light};
}

Vec ToRgb(Vec c, int mode) {
    if (mode == 0) return c;
    const float at = (c.x - std::floor(c.x)) * 6.0f;
    Vec hue{std::clamp(std::fabs(at - 3.0f) - 1.0f, 0.0f, 1.0f), std::clamp(2.0f - std::fabs(at - 2.0f), 0.0f, 1.0f), std::clamp(2.0f - std::fabs(at - 4.0f), 0.0f, 1.0f)};
    if (mode == 1) return Each(hue, [&](float x) { return ((x - 1.0f) * c.y + 1.0f) * c.z; });
    const float chroma = (1.0f - std::fabs(2.0f * c.z - 1.0f)) * c.y;
    return Each(hue, [&](float x) { return (x - 0.5f) * chroma + c.z; });
}

// one number of a Map Range node; kind: 0 linear, 1 stepped, 2 smooth step, 3 smoother step
float Remap(int kind, bool clamped, float value, float fromMin, float fromMax, float toMin, float toMax, float steps) {
    float r = 0.0f;
    if (fromMax != fromMin) {
        float f = (value - fromMin) / (fromMax - fromMin);
        if (kind == 1) f = steps > 0.0f ? std::floor(f * (steps + 1.0f)) / steps : 0.0f;
        else if (kind == 2) { f = std::clamp(f, 0.0f, 1.0f); f = f * f * (3.0f - 2.0f * f); }
        else if (kind == 3) { f = std::clamp(f, 0.0f, 1.0f); f = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f); }
        r = toMin + f * (toMax - toMin);
    }
    if (clamped) r = toMin > toMax ? std::clamp(r, toMax, toMin) : std::clamp(r, toMin, toMax);
    return r;
}

Vec Eval(const Ctx& c, const Input& in, int depth) {
    if (in.node < 0 || in.node >= int(c.graph->nodes.size()) || depth > 32) return in.value;
    const Node& n = c.graph->nodes[size_t(in.node)];
    const int d = depth + 1;
    switch (n.kind) {
    case Constant: return n.in[0].value;
    case Gabor: {   // in: vector, scale, frequency, anisotropy, 2D angle, 3D direction
        const float pi = 3.14159265358979f;
        const Vec v = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : Unwired(c);
        const float scale = F(c, n.in[1], d), frequency = (std::max)(0.001f, F(c, n.in[2], d));
        const float isotropy = 1.0f - (std::min)((std::max)(F(c, n.in[3], d), 0.0f), 1.0f);
        float sum[2], deviation;
        if (n.mode == "3d") {
            Vec o = Eval(c, n.in[5], d);
            const float l = std::sqrt(o.x * o.x + o.y * o.y + o.z * o.z);
            if (l > 0.0f) o = {o.x / l, o.y / l, o.z / l};
            Gabor3D({v.x * scale, v.y * scale, v.z * scale}, frequency, isotropy, o, sum);
            deviation = std::sqrt(8.0f * 0.5f * (1.0f / (4.0f * 1.41421356f)));
        } else {
            Gabor2D(v.x * scale, v.y * scale, frequency, isotropy, F(c, n.in[4], d) * (pi / 180.0f), sum);   // Sycles' angle is in degrees
            deviation = std::sqrt(8.0f * 0.5f * 0.25f);
        }
        const float normal = 6.0f * deviation;
        float r;
        if (in.output == "phase") r = (std::atan2(sum[1], sum[0]) + pi) / (2.0f * pi);
        else if (in.output == "intensity") r = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1]) / normal;
        else r = sum[1] / normal * 0.5f + 0.5f;
        return {r, r, r};
    }
    case LightPath: { const float v = in.output == "iscameraray" ? 1.0f : 0.0f; return {v, v, v}; }
    case SceneTime: { const float v = in.output == "frame" ? n.p[1] : n.p[0]; return {v, v, v}; }
    case PassFirst: return Eval(c, n.in[0], d);
    case Raycast: {
        const Vec position = Eval(c, n.in[0], d), direction = Eval(c, n.in[1], d);
        const float length = F(c, n.in[2], d);
        const float p[3] = {position.x, position.y, position.z}, dir[3] = {direction.x, direction.y, direction.z};
        float distance = length, hit[3] = {0, 0, 0}, normal[3] = {0, 0, 0};
        const bool found = g_caster && length > 0.0f && g_caster->Cast(p, dir, length, distance, hit, normal);
        if (!found) { distance = length; hit[0] = hit[1] = hit[2] = normal[0] = normal[1] = normal[2] = 0.0f; }
        if (in.output == "ishit" || in.output == "selfhit") { const float v = found ? 1.0f : 0.0f; return {v, v, v}; }   // (only the object's own mesh is seen)
        if (in.output == "hitdistance") return {distance, distance, distance};
        if (in.output == "hitnormal") return {normal[0], normal[1], normal[2]};
        return {hit[0], hit[1], hit[2]};
    }
    case NoData: { const float v = in.output == "random" ? n.p[0] : 0.0f; return {v, v, v}; }
    case WhiteNoise: {   // the value is the colour's first number
        const int dimensions = n.mode == "1d" ? 1 : n.mode == "2d" ? 2 : n.mode == "4d" ? 4 : 3;
        const Vec colour = WhiteNoiseColour(dimensions, Eval(c, n.in[0], d), F(c, n.in[1], d));
        return in.output == "color" ? colour : Vec{colour.x, colour.x, colour.x};
    }
    case Wavelength: {   // Cycles' CIE table (5 nm steps, 380 to 780), to the working colour space, scaled as the node does
        float at = (F(c, n.in[0], d) - 380.0f) / 5.0f;
        const int i = int(at);
        if (at < 0.0f || i >= 80) return {0, 0, 0};
        at -= float(i);
        static const float table[81][3] = {
{0.0014f, 0.0000f, 0.0065f},
{0.0022f, 0.0001f, 0.0105f},
{0.0042f, 0.0001f, 0.0201f},
{0.0076f, 0.0002f, 0.0362f},
{0.0143f, 0.0004f, 0.0679f},
{0.0232f, 0.0006f, 0.1102f},
{0.0435f, 0.0012f, 0.2074f},
{0.0776f, 0.0022f, 0.3713f},
{0.1344f, 0.0040f, 0.6456f},
{0.2148f, 0.0073f, 1.0391f},
{0.2839f, 0.0116f, 1.3856f},
{0.3285f, 0.0168f, 1.6230f},
{0.3483f, 0.0230f, 1.7471f},
{0.3481f, 0.0298f, 1.7826f},
{0.3362f, 0.0380f, 1.7721f},
{0.3187f, 0.0480f, 1.7441f},
{0.2908f, 0.0600f, 1.6692f},
{0.2511f, 0.0739f, 1.5281f},
{0.1954f, 0.0910f, 1.2876f},
{0.1421f, 0.1126f, 1.0419f},
{0.0956f, 0.1390f, 0.8130f},
{0.0580f, 0.1693f, 0.6162f},
{0.0320f, 0.2080f, 0.4652f},
{0.0147f, 0.2586f, 0.3533f},
{0.0049f, 0.3230f, 0.2720f},
{0.0024f, 0.4073f, 0.2123f},
{0.0093f, 0.5030f, 0.1582f},
{0.0291f, 0.6082f, 0.1117f},
{0.0633f, 0.7100f, 0.0782f},
{0.1096f, 0.7932f, 0.0573f},
{0.1655f, 0.8620f, 0.0422f},
{0.2257f, 0.9149f, 0.0298f},
{0.2904f, 0.9540f, 0.0203f},
{0.3597f, 0.9803f, 0.0134f},
{0.4334f, 0.9950f, 0.0087f},
{0.5121f, 1.0000f, 0.0057f},
{0.5945f, 0.9950f, 0.0039f},
{0.6784f, 0.9786f, 0.0027f},
{0.7621f, 0.9520f, 0.0021f},
{0.8425f, 0.9154f, 0.0018f},
{0.9163f, 0.8700f, 0.0017f},
{0.9786f, 0.8163f, 0.0014f},
{1.0263f, 0.7570f, 0.0011f},
{1.0567f, 0.6949f, 0.0010f},
{1.0622f, 0.6310f, 0.0008f},
{1.0456f, 0.5668f, 0.0006f},
{1.0026f, 0.5030f, 0.0003f},
{0.9384f, 0.4412f, 0.0002f},
{0.8544f, 0.3810f, 0.0002f},
{0.7514f, 0.3210f, 0.0001f},
{0.6424f, 0.2650f, 0.0000f},
{0.5419f, 0.2170f, 0.0000f},
{0.4479f, 0.1750f, 0.0000f},
{0.3608f, 0.1382f, 0.0000f},
{0.2835f, 0.1070f, 0.0000f},
{0.2187f, 0.0816f, 0.0000f},
{0.1649f, 0.0610f, 0.0000f},
{0.1212f, 0.0446f, 0.0000f},
{0.0874f, 0.0320f, 0.0000f},
{0.0636f, 0.0232f, 0.0000f},
{0.0468f, 0.0170f, 0.0000f},
{0.0329f, 0.0119f, 0.0000f},
{0.0227f, 0.0082f, 0.0000f},
{0.0158f, 0.0057f, 0.0000f},
{0.0114f, 0.0041f, 0.0000f},
{0.0081f, 0.0029f, 0.0000f},
{0.0058f, 0.0021f, 0.0000f},
{0.0041f, 0.0015f, 0.0000f},
{0.0029f, 0.0010f, 0.0000f},
{0.0020f, 0.0007f, 0.0000f},
{0.0014f, 0.0005f, 0.0000f},
{0.0010f, 0.0004f, 0.0000f},
{0.0007f, 0.0002f, 0.0000f},
{0.0005f, 0.0002f, 0.0000f},
{0.0003f, 0.0001f, 0.0000f},
{0.0002f, 0.0001f, 0.0000f},
{0.0002f, 0.0001f, 0.0000f},
{0.0001f, 0.0000f, 0.0000f},
{0.0001f, 0.0000f, 0.0000f},
{0.0001f, 0.0000f, 0.0000f},
{0.0000f, 0.0000f, 0.0000f}
        };
        const float x = table[i][0] + (table[i + 1][0] - table[i][0]) * at, y = table[i][1] + (table[i + 1][1] - table[i][1]) * at, z = table[i][2] + (table[i + 1][2] - table[i][2]) * at;
        const float k = 1.0f / 2.52f;
        return {(std::max)(3.2404542f * x - 1.5371385f * y - 0.4985314f * z, 0.0f) * k, (std::max)(-0.9692660f * x + 1.8760108f * y + 0.0415560f * z, 0.0f) * k, (std::max)(0.0556434f * x - 0.2040259f * y + 1.0572252f * z, 0.0f) * k};
    }
    case AoNode: {
        const float ao = F(c, n.in[1], d);
        if (in.output == "ao") return {ao, ao, ao};
        const Vec colour = Eval(c, n.in[0], d);
        return {colour.x * ao, colour.y * ao, colour.z * ao};
    }
    case NormalNode: {
        const Vec direction = NormalizedVec(Eval(c, n.in[0], d));
        if (in.output == "dot") { const float dot = Dot(direction, NormalizedVec(Eval(c, n.in[1], d))); return {dot, dot, dot}; }
        return direction;
    }
    case VectorTransform: case TangentNode: {
        if (n.kind == VectorTransform && n.p[1] == n.p[2]) return Eval(c, n.in[0], d);   // (what Sycles renders, whatever the settings)
        Vec rows[4], inverse[4];
        for (int k = 0; k < 4; ++k) { rows[k] = Eval(c, n.in[2 + k], d); inverse[k] = Eval(c, n.in[6 + k], d); }
        auto along = [](const Vec* m, Vec v) { return Vec{v.x * m[0].x + v.y * m[1].x + v.z * m[2].x, v.x * m[0].y + v.y * m[1].y + v.z * m[2].y, v.x * m[0].z + v.y * m[1].z + v.z * m[2].z}; };
        // a normal turns by the inverse transposed: the rows of the other matrix, taken as columns
        auto across = [](const Vec* m, Vec v) { return Vec{v.x * m[0].x + v.y * m[0].y + v.z * m[0].z, v.x * m[1].x + v.y * m[1].y + v.z * m[1].z, v.x * m[2].x + v.y * m[2].y + v.z * m[2].z}; };
        auto cross = [](Vec a, Vec b) { return Vec{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
        if (n.kind == TangentNode) {
            Vec t;
            if (n.p[0] > 0.5f) t = Eval(c, n.in[1], d);
            else {
                const Vec g = c.surface ? c.o : c.g;
                t = n.p[1] < 0.5f ? Vec{0.0f, -(g.z - 0.5f), g.y - 0.5f} : n.p[1] < 1.5f ? Vec{-(g.z - 0.5f), 0.0f, g.x - 0.5f} : Vec{-(g.y - 0.5f), g.x - 0.5f, 0.0f};
            }
            const Vec normal = Eval(c, n.in[0], d);
            t = across(inverse, t);
            return cross(normal, NormalizedVec(cross(t, normal)));
        }
        Vec v = Eval(c, n.in[0], d);
        const int type = int(n.p[0]), to = int(n.p[2]);
        if (to == 1) v = type == 2 ? NormalizedVec(across(rows, v)) : type == 1 ? Plus(along(inverse, v), inverse[3]) : along(inverse, v);
        else v = type == 2 ? NormalizedVec(across(inverse, v)) : type == 1 ? Plus(along(rows, v), rows[3]) : along(rows, v);
        return v;
    }
    case ViewAngle: {
        const float cosine = (std::min)(std::fabs(c.cosine), 1.0f);
        float v = F(c, n.in[0], d);
        if (n.mode == "fresnel") v = Dielectric(cosine, (std::max)(v, 1e-5f));
        else if (in.output == "facing") {
            float power = 1.0f;
            if (v != 0.5f) { v = (std::min)((std::max)(v, 0.0f), 1.0f - 1e-5f); power = v < 0.5f ? 2.0f * v : 0.5f / (1.0f - v); }
            v = 1.0f - std::pow(cosine, power);
        } else v = Dielectric(cosine, 1.0f / (std::max)(1.0f - v, 1e-5f));
        return {v, v, v};
    }
    case Attribute: {
        if (!c.attributes) return {};
        const float* a = c.attributes + int(n.p[0]) * 4;
        if (in.output == "alpha") return {a[3], a[3], a[3]};
        if (in.output == "fac") { const float mean = (a[0] + a[1] + a[2]) / 3.0f; return {mean, mean, mean}; }
        return {a[0], a[1], a[2]};
    }
    case Coordinates: return in.output == "uv" ? c.uv : (c.surface || in.output == "object") ? c.o : c.g;   // Generated (the default), Object or UV; on a surface Sycles renders Generated as Object
    case Noise: {
        Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : Unwired(c);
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
        const Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : Unwired(c);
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
        const float r = Remap(n.op, n.p[0] > 0.5f, value, fromMin, fromMax, toMin, toMax, steps);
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
        Vec v = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : c.surface ? n.in[0].value : c.o;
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
        Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : Unwired(c);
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
        const Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : c.surface ? c.uv : c.g;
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
    case Checker: {   // in: vector, colour 1, colour 2, scale
        Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : Unwired(c);
        p = Scaled(p, F(c, n.in[3], d));
        auto cell = [](float v) { return std::abs(int(std::floor((v + 0.000001f) * 0.999999f))) % 2; };
        const bool first = (cell(p.x) == cell(p.y)) == (cell(p.z) != 0);
        if (in.output == "fac") { const float f = first ? 1.0f : 0.0f; return {f, f, f}; }
        return Eval(c, n.in[first ? 1 : 2], d);
    }
    case Brick: {   // in: vector, colour 1, colour 2, mortar, scale, mortar size, smooth, bias, width, row height; p: offset, its frequency, squash, its frequency
        Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : Unwired(c);
        p = Scaled(p, F(c, n.in[4], d));
        const float size = F(c, n.in[5], d), smooth = F(c, n.in[6], d), bias = F(c, n.in[7], d), height = F(c, n.in[9], d);
        float width = F(c, n.in[8], d), offset = 0.0f;
        const int row = height != 0.0f ? int(std::floor(p.y / height)) : 0;
        const int often = int(n.p[1]), squashed = int(n.p[3]);
        if (often && squashed) {
            width *= row % squashed ? 1.0f : n.p[2];
            offset = row % often ? 0.0f : width * n.p[0];
        }
        const int brick = width != 0.0f ? int(std::floor((p.x + offset) / width)) : 0;
        const float x = (p.x + offset) - width * float(brick), y = p.y - height * float(row);
        uint32_t seed = ((uint32_t(row) << 16) + (uint32_t(brick) & 0xffff) + 1013u) & 0x7fffffffu;
        seed = (seed >> 13) ^ seed;
        const uint32_t hashed = (seed * (seed * seed * 60493u + 19990303u) + 1376312589u) & 0x7fffffffu;
        const float tint = std::clamp(0.5f * (float(hashed) / 1073741824.0f) + bias, 0.0f, 1.0f);
        float nearest = (std::min)((std::min)(x, y), (std::min)(width - x, height - y)), mortar = 0.0f;
        if (nearest < size) {
            if (smooth == 0.0f) mortar = 1.0f;
            else { nearest = 1.0f - nearest / size; const float t = std::clamp(nearest / smooth, 0.0f, 1.0f); mortar = t * t * (3.0f - 2.0f * t); }
        }
        if (in.output == "fac") return {mortar, mortar, mortar};
        const Vec a = Eval(c, n.in[1], d), b = Eval(c, n.in[2], d), m = Eval(c, n.in[3], d);
        const Vec face = {Mixf(a.x, b.x, tint), Mixf(a.y, b.y, tint), Mixf(a.z, b.z, tint)};
        return {Mixf(face.x, m.x, mortar), Mixf(face.y, m.y, mortar), Mixf(face.z, m.z, mortar)};
    }
    case Wave: {   // in: vector, scale, distortion, detail, detail scale, detail roughness, phase; p: rings, direction (3: diagonal or spherical), profile
        Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : Unwired(c);
        p = Scaled(p, F(c, n.in[1], d));
        p = {(p.x + 0.000001f) * 0.999999f, (p.y + 0.000001f) * 0.999999f, (p.z + 0.000001f) * 0.999999f};
        const int direction = int(n.p[1]);
        float v;
        if (n.p[0] < 0.5f) v = direction == 0 ? p.x * 20.0f : direction == 1 ? p.y * 20.0f : direction == 2 ? p.z * 20.0f : (p.x + p.y + p.z) * 10.0f;
        else {
            Vec r = p;
            if (direction == 0) r.x = 0.0f; else if (direction == 1) r.y = 0.0f; else if (direction == 2) r.z = 0.0f;
            v = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z) * 20.0f;
        }
        v += F(c, n.in[6], d);
        const float distortion = F(c, n.in[2], d);
        if (distortion != 0.0f)
            v += distortion * (NoiseSelect("fbm", Scaled(p, F(c, n.in[4], d)), std::clamp(F(c, n.in[3], d), 0.0f, 15.0f), std::clamp(F(c, n.in[5], d), 0.0f, 1.0f), 2.0f, 0.0f, 1.0f, true) * 2.0f - 1.0f);
        const float turn = 6.2831853f;
        float r;
        if (n.p[2] < 0.5f) r = 0.5f + 0.5f * std::sin(v - 1.5707963f);
        else if (n.p[2] < 1.5f) { v /= turn; r = v - std::floor(v); }
        else { v /= turn; r = std::fabs(v - std::floor(v + 0.5f)) * 2.0f; }
        return {r, r, r};
    }
    case Magic: {   // in: vector, scale, distortion; p: depth
        Vec p = n.in[0].node >= 0 ? Eval(c, n.in[0], d) : Unwired(c);
        p = Scaled(p, F(c, n.in[1], d));
        const float turn = 6.2831853f;
        p = {std::fmod(p.x, turn), std::fmod(p.y, turn), std::fmod(p.z, turn)};
        float distortion = F(c, n.in[2], d);
        const int depth_ = int(n.p[0]);
        float x = std::sin((p.x + p.y + p.z) * 5.0f), y = std::cos((-p.x + p.y - p.z) * 5.0f), z = -std::cos((-p.x - p.y + p.z) * 5.0f);
        if (depth_ > 0) {
            x *= distortion; y *= distortion; z *= distortion;
            y = -std::cos(x - y + z) * distortion;
            if (depth_ > 1) x = std::cos(x - y - z) * distortion;
            if (depth_ > 2) z = std::sin(-x - y - z) * distortion;
            if (depth_ > 3) x = -std::cos(-x + y - z) * distortion;
            if (depth_ > 4) y = -std::sin(-x + y + z) * distortion;
            if (depth_ > 5) y = -std::cos(-x + y + z) * distortion;
            if (depth_ > 6) x = std::cos(x + y + z) * distortion;
            if (depth_ > 7) z = std::sin(x + y - z) * distortion;
            if (depth_ > 8) x = -std::cos(-x - y + z) * distortion;
            if (depth_ > 9) y = -std::sin(x - y + z) * distortion;
        }
        if (distortion != 0.0f) { distortion *= 2.0f; x /= distortion; y /= distortion; z /= distortion; }
        const Vec colour = {0.5f - x, 0.5f - y, 0.5f - z};
        if (in.output == "fac") { const float f = (colour.x + colour.y + colour.z) / 3.0f; return {f, f, f}; }
        return colour;
    }
    case CombineXYZ: return {F(c, n.in[0], d), F(c, n.in[1], d), F(c, n.in[2], d)};
    case VectorMath: {   // in: vector 1, vector 2, vector 3, scale
        const Vec a = Eval(c, n.in[0], d), b = Eval(c, n.in[1], d), third = Eval(c, n.in[2], d);
        if (in.output == "value") {
            const float r = n.op == VDot ? Dot(a, b) : n.op == VDistance_ ? std::sqrt(Dot(Sub(a, b), Sub(a, b))) : n.op == VLength ? std::sqrt(Dot(a, a)) : 0.0f;
            return {r, r, r};
        }
        return VectorValue(n.op, a, b, third, F(c, n.in[3], d));
    }
    case HueSat: return HueSaturation(Eval(c, n.in[4], d), F(c, n.in[0], d), F(c, n.in[1], d), F(c, n.in[2], d), F(c, n.in[3], d));   // in: hue, saturation, value, factor, colour
    case Gamma: {   // in: colour, gamma
        const float g = F(c, n.in[1], d);
        return Each(Eval(c, n.in[0], d), [g](float x) { return g == 0.0f ? 1.0f : x > 0.0f ? std::pow(x, g) : x; });
    }
    case BrightContrast: {   // in: colour, brightness, contrast
        const float bright = F(c, n.in[1], d), contrast = F(c, n.in[2], d), shift = bright - contrast * 0.5f;
        return Each(Eval(c, n.in[0], d), [=](float x) { return (std::max)((1.0f + contrast) * x + shift, 0.0f); });
    }
    case SeparateColor: {   // in: colour; mode: its outputs' letters in order; p[0]: the colour model
        const Vec v = FromRgb(Eval(c, n.in[0], d), int(n.p[0]));
        const size_t which = in.output.empty() ? 0 : n.mode.find(in.output.back());
        const float r = which == 2 ? v.z : which == 1 ? v.y : v.x;
        return {r, r, r};
    }
    case CombineColor: return ToRgb({F(c, n.in[0], d), F(c, n.in[1], d), F(c, n.in[2], d)}, int(n.p[0]));
    case VectorMapRange: {   // in: vector, from min, from max, to min, to max, steps; p[0]: clamp
        const Vec v = Eval(c, n.in[0], d), a = Eval(c, n.in[1], d), b = Eval(c, n.in[2], d), low = Eval(c, n.in[3], d), high = Eval(c, n.in[4], d), steps = Eval(c, n.in[5], d);
        const bool clamped = n.p[0] > 0.5f;
        return {Remap(n.op, clamped, v.x, a.x, b.x, low.x, high.x, steps.x), Remap(n.op, clamped, v.y, a.y, b.y, low.y, high.y, steps.y), Remap(n.op, clamped, v.z, a.z, b.z, low.z, high.z, steps.z)};
    }
    case MixVector: {   // in: factor, a, b; p[0]: clamp the factor, p[1]: a factor for each axis
        Vec f = n.p[1] > 0.5f ? Eval(c, n.in[0], d) : Vec{F(c, n.in[0], d), 0, 0};
        if (n.p[1] <= 0.5f) f.y = f.z = f.x;
        if (n.p[0] > 0.5f) f = Each(f, [](float x) { return std::clamp(x, 0.0f, 1.0f); });
        const Vec a = Eval(c, n.in[1], d), b = Eval(c, n.in[2], d);
        return {Mixf(a.x, b.x, f.x), Mixf(a.y, b.y, f.y), Mixf(a.z, b.z, f.z)};
    }
    // in: vector, centre, axis, euler angles, angle; p[0]: invert. Both in radians: Sycles hands the node's numbers on as they
    // are (Mapping's it converts from degrees), so the page's "0..360" turns by that many radians in its renders
    case VectorRotate: {
        const Vec v = Sub(Eval(c, n.in[0], d), Eval(c, n.in[1], d)), centre = Eval(c, n.in[1], d);
        Vec r;
        if (n.op == 4) {   // Euler: Rz * Ry * Rx, or its inverse
            const Vec e = Eval(c, n.in[3], d);
            const float rx = e.x, ry = e.y, rz = e.z;
            const float cx = std::cos(rx), sx = std::sin(rx), cy = std::cos(ry), sy = std::sin(ry), cz = std::cos(rz), sz = std::sin(rz);
            const float m[3][3] = {{cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx}, {sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx}, {-sy, cy * sx, cy * cx}};
            r = n.p[0] > 0.5f ? Vec{m[0][0] * v.x + m[1][0] * v.y + m[2][0] * v.z, m[0][1] * v.x + m[1][1] * v.y + m[2][1] * v.z, m[0][2] * v.x + m[1][2] * v.y + m[2][2] * v.z}
                              : Vec{m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z, m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
        } else {
            Vec axis = n.op == 1 ? Vec{1, 0, 0} : n.op == 2 ? Vec{0, 1, 0} : n.op == 3 ? Vec{0, 0, 1} : Eval(c, n.in[2], d);
            const float length = std::sqrt(Dot(axis, axis));
            if (length == 0.0f) r = v;
            else {
                axis = {axis.x / length, axis.y / length, axis.z / length};
                const float angle = F(c, n.in[4], d) * (n.p[0] > 0.5f ? -1.0f : 1.0f), cs = std::cos(angle), sn = std::sin(angle), along = Dot(axis, v) * (1.0f - cs);
                r = {v.x * cs + (axis.y * v.z - axis.z * v.y) * sn + axis.x * along, v.y * cs + (axis.z * v.x - axis.x * v.z) * sn + axis.y * along, v.z * cs + (axis.x * v.y - axis.y * v.x) * sn + axis.z * along};
            }
        }
        return Plus(r, centre);
    }
    case Blackbody: {
        float rgb[3];
        BlackbodyColour(F(c, n.in[0], d), rgb);
        return {rgb[0], rgb[1], rgb[2]};
    }
    case Curves: {   // in: factor, colour; p[0]: a Float Curve, whose value is one number
        const float f = F(c, n.in[0], d);
        Vec v = Eval(c, n.in[1], d);
        if (n.p[0] > 0.5f) { const float x = F(c, n.in[1], d); v = {x, x, x}; }
        if (!n.curves || n.curves->last <= n.curves->first) return v;
        const float from[3] = {v.x, v.y, v.z};
        float out[3];
        for (int i = 0; i < 3; ++i) out[i] = n.curves->curve[i].size() < 2 ? from[i] : Mixf(from[i], CurveAt(*n.curves, i, from[i]), f);
        return {out[0], out[1], out[2]};
    }
    case MixColor: {   // in: factor, a, b; p: the blend's number, clamp the factor, clamp the result (color_mix.h works it out)
        MixNode mix;
        mix.type = MixType(int(n.p[0]));
        mix.clampFactor = n.p[1] > 0.5f;
        mix.clampResult = n.p[2] > 0.5f;
        const float f = F(c, n.in[0], d);
        const Vec a = Eval(c, n.in[1], d), b = Eval(c, n.in[2], d);
        mix.factor.value[0] = mix.factor.value[1] = mix.factor.value[2] = f;
        mix.a.value[0] = a.x; mix.a.value[1] = a.y; mix.a.value[2] = a.z;
        mix.b.value[0] = b.x; mix.b.value[1] = b.y; mix.b.value[2] = b.z;
        MixInput input;
        input.node = std::shared_ptr<const MixNode>(&mix, [](const MixNode*) {});
        float out[3];
        MixEvaluate(input, 0.5f, 0.5f, out);
        return {out[0], out[1], out[2]};
    }
    }
    return in.value;
}

}  // namespace

float PerlinNoise(float x, float y, float z) { return SNoise3({x, y, z}); }
float HashToFloat(uint32_t kx) { return Jenkins(1, &kx); }
float Hash2ToFloat(uint32_t kx, uint32_t ky) { const uint32_t k[2] = {kx, ky}; return Jenkins(2, k); }

void SetRayCaster(const RayCaster* caster) { g_caster = caster; }

void Surface(const Graph& graph, const Input& root, const float g[3], const float o[3], const float uv[2], bool number, float out[3], const float* attributes, float cosine) {
    Ctx c{&graph, {g[0], g[1], g[2]}, {o[0], o[1], o[2]}, {uv[0], uv[1], 0.0f}, true};
    c.attributes = attributes;
    c.cosine = cosine;
    if (number) { out[0] = out[1] = out[2] = F(c, root, 0); return; }
    const Vec v = Eval(c, root, 0);
    out[0] = v.x; out[1] = v.y; out[2] = v.z;
}

// whether `test` holds for any node that `root` is made of
template <class Test> bool AnyNode(const Graph& graph, const Input& root, const Test& test) {
    std::vector<int> open{root.node};
    std::vector<bool> seen(graph.nodes.size(), false);
    while (!open.empty()) {
        const int at = open.back();
        open.pop_back();
        if (at < 0 || at >= int(graph.nodes.size()) || seen[size_t(at)]) continue;
        seen[size_t(at)] = true;
        if (test(graph.nodes[size_t(at)])) return true;
        for (const Input& in : graph.nodes[size_t(at)].in) open.push_back(in.node);
    }
    return false;
}
bool UsesView(const Graph& graph, const Input& root) { return AnyNode(graph, root, [](const Node& n) { return n.kind == ViewAngle; }); }
bool OnlyView(const Graph& graph, const Input& root) {
    return UsesView(graph, root) && !AnyNode(graph, root, [](const Node& n) {
        return n.kind == Noise || n.kind == Voronoi || n.kind == Gradient || n.kind == Checker || n.kind == Brick || n.kind == Wave || n.kind == Magic
            || n.kind == Coordinates || n.kind == Mapping || n.kind == Image || n.kind == Attribute || n.kind == WhiteNoise || n.kind == Gabor;
    });
}

bool Uses3D(const Graph& graph, const Input& root) {
    std::vector<int> open{root.node};
    std::vector<bool> seen(graph.nodes.size(), false);
    if (root.node >= 0 && root.output != "uv" && graph.nodes[size_t(root.node)].kind == Coordinates) return true;
    while (!open.empty()) {
        const int at = open.back();
        open.pop_back();
        if (at < 0 || at >= int(graph.nodes.size()) || seen[size_t(at)]) continue;
        seen[size_t(at)] = true;
        const Node& n = graph.nodes[size_t(at)];
        const bool textured = n.kind == Noise || n.kind == Voronoi || n.kind == Gradient || n.kind == Checker || n.kind == Brick || n.kind == Wave || n.kind == Magic || n.kind == Gabor;
        if (textured && n.in[0].node < 0) return true;
        if (n.kind == Attribute || n.kind == Raycast) return true;   // a mesh's own values, and rays against it
        for (const Input& in : n.in) {
            if (in.node >= 0 && in.node < int(graph.nodes.size()) && graph.nodes[size_t(in.node)].kind == Coordinates && in.output != "uv") return true;
            open.push_back(in.node);
        }
    }
    return false;
}

void Graph::Prepare() {
    for (Node& n : nodes) {
        n.op = 0;
        if (n.kind == Math) {
            for (const auto& m : kMath) if (n.mode == m.name) n.op = m.op;
            if (!n.op) { notes.push_back("Math: '" + n.mode + "' is not worked out (taken as 0)"); }
        } else if (n.kind == VectorMath) {
            for (const auto& m : kVectorMath) if (n.mode == m.name) n.op = m.op;
            if (!n.op) { notes.push_back("Vector Math: '" + n.mode + "' is not worked out (taken as 0)"); }
        } else if (n.kind == Gradient) {
            static const char* names[] = {"Linear", "Quadratic", "Easing", "Diagonal", "Radial", "Quadratic Sphere", "Spherical"};
            for (int i = 0; i < 7; ++i) if (n.mode == names[i]) n.op = i;
        } else if (n.kind == MapRange || n.kind == VectorMapRange) {
            n.op = n.mode == "stepped" ? 1 : n.mode == "smooth_step" ? 2 : n.mode == "smoother_step" ? 3 : 0;
        } else if (n.kind == VectorRotate) {
            n.op = n.mode == "x_axis" ? 1 : n.mode == "y_axis" ? 2 : n.mode == "z_axis" ? 3 : n.mode == "euler" ? 4 : 0;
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

namespace {
// what the volume shaders take from the light at the point, and what they give out
void Sum(Ctx& c, const std::vector<Closure>& closures, float scatter[3], float absorb[3], float light[3]) {
    for (int k = 0; k < 3; ++k) scatter[k] = absorb[k] = light[k] = 0.0f;
    for (const Closure& v : closures) {
        float share = 1.0f;
        for (const auto& m : v.mix) {
            const float f = (std::min)((std::max)(F(c, m.first, 0), 0.0f), 1.0f);
            share *= m.second ? 1.0f - f : f;
        }
        if (!(share > 0.0f)) continue;
        const float density = (std::max)(F(c, v.density, 0), 0.0f) * share;
        const Vec colour = Eval(c, v.colour, 0);
        const float rgb[3] = {(std::max)(colour.x, 0.0f), (std::max)(colour.y, 0.0f), (std::max)(colour.z, 0.0f)};
        for (int k = 0; k < 3; ++k) {
            const float rest = (std::max)(1.0f - rgb[k], 0.0f);
            if (v.what != Closure::Absorption) scatter[k] += density * rgb[k];
            if (v.what == Closure::Absorption) absorb[k] += density * rest;
            if (v.what == Closure::Principled) absorb[k] += density * rest * v.darkens[k];
        }
        if (v.what == Closure::Principled) {
            const Vec e = Eval(c, v.emission, 0);
            const float s = F(c, v.strength, 0), rgbE[3] = {e.x, e.y, e.z};
            for (int k = 0; k < 3; ++k) light[k] += share * (rgbE[k] * s + v.blackbody[k]);
        }
    }
}
}  // namespace

void Bake(const Graph& graph, const float low[3], const float size[3], int nx, int ny, int nz, std::vector<float>& out,
          std::vector<float>* colour, std::vector<float>* emission, std::vector<float>* extra) {
    const size_t cells = size_t(nx) * size_t(ny) * size_t(nz);
    if (extra) extra->assign(cells * 3, 0.0f);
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
                    if (!graph.closures.empty()) {
                        float scatter[3], absorb[3], light[3];
                        Sum(c, graph.closures, scatter, absorb, light);
                        const float d = (std::max)((std::max)(scatter[0] + absorb[0], scatter[1] + absorb[1]), scatter[2] + absorb[2]);
                        out[at] = d;
                        for (int k = 0; k < 3; ++k) {
                            if (colour) (*colour)[at * 3 + k] = d > 0.0f ? scatter[k] / d : 0.0f;
                            if (extra) (*extra)[at * 3 + k] = d > 0.0f ? absorb[k] / d : 0.0f;
                            if (emission) (*emission)[at * 3 + k] = light[k];
                        }
                        continue;
                    }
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
