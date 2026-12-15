// Cycles' Bevel node: the normal averaged from the surfaces around a point (kernel/svm/bevel.h), worked out here against one
// mesh with a fixed set of samples instead of the render's random ones. Object space throughout.
#pragma once
#include "mesh_rays.h"
#include <cmath>

namespace bevel {

inline float Halton(unsigned i, unsigned base) {
    float f = 1.0f, r = 0.0f;
    for (; i; i /= base) { f /= float(base); r += f * float(i % base); }
    return r;
}

// the planar cubic falloff Cycles reuses from its subsurface scattering, and its sampling (a root of a quintic)
inline float CubicPdf(float radius, float r) {
    if (r >= radius) return 0.0f;
    const float f = radius - r, r5 = radius * radius * radius * radius * radius;
    return 10.0f * f * f * f / (r5 * 3.14159265f);
}
inline float CubicQuintic(float xi) {
    float x = 0.25f;
    for (int i = 0; i < 10; ++i) {
        const float x2 = x * x, x3 = x2 * x, nx = 1.0f - x;
        const float f = 10.0f * x2 - 20.0f * x3 + 15.0f * x2 * x2 - 4.0f * x2 * x3 - xi;
        const float f1 = 20.0f * (x * nx) * (nx * nx);
        if (std::fabs(f) < 1e-6f || f1 == 0.0f) break;
        x = (std::min)((std::max)(x - f / f1, 0.0f), 1.0f);
    }
    return x;
}

// P: the point, Ng: the triangle's normal there, N: the normal to give back where nothing is found (all unit, object space).
// `radius` is in object units. Returns the bevelled normal in `out`.
inline void Normal(const MeshRays& rays, const float P[3], const float Ng[3], const float N[3], float radius, int samples, float out[3]) {
    for (int k = 0; k < 3; ++k) out[k] = N[k];
    if (radius <= 0.0f || samples < 1) return;
    float helper[3] = {std::fabs(Ng[0]) < 0.9f ? 1.0f : 0.0f, std::fabs(Ng[0]) < 0.9f ? 0.0f : 1.0f, 0.0f};
    float T0[3] = {helper[1] * Ng[2] - helper[2] * Ng[1], helper[2] * Ng[0] - helper[0] * Ng[2], helper[0] * Ng[1] - helper[1] * Ng[0]};
    const float tl = std::sqrt(T0[0] * T0[0] + T0[1] * T0[1] + T0[2] * T0[2]);
    for (float& c : T0) c /= tl;
    const float B0[3] = {Ng[1] * T0[2] - Ng[2] * T0[1], Ng[2] * T0[0] - Ng[0] * T0[2], Ng[0] * T0[1] - Ng[1] * T0[0]};
    float sum[3] = {0, 0, 0};
    for (int s = 0; s < samples; ++s) {
        float u = Halton(unsigned(s) + 1, 2), v = Halton(unsigned(s) + 1, 3);
        float dn[3], dt[3], db[3];
        for (int k = 0; k < 3; ++k) { dn[k] = Ng[k]; dt[k] = T0[k]; db[k] = B0[k]; }
        float pickN, pickT, pickB;
        if (u < 0.5f) { pickN = 0.5f; pickT = 0.25f; pickB = 0.25f; u *= 2.0f; }
        else if (u < 0.75f) {
            for (int k = 0; k < 3; ++k) { dn[k] = T0[k]; dt[k] = Ng[k]; }
            pickN = 0.25f; pickT = 0.5f; pickB = 0.25f; u = (u - 0.5f) * 4.0f;
        } else {
            for (int k = 0; k < 3; ++k) { dn[k] = B0[k]; db[k] = Ng[k]; }
            pickN = 0.25f; pickT = 0.25f; pickB = 0.5f; u = (u - 0.75f) * 4.0f;
        }
        const float phi = 6.28318531f * u;
        const float diskR = CubicQuintic(v) * radius;
        const float height = std::sqrt((std::max)(radius * radius - diskR * diskR, 0.0f));
        const float diskPdf = CubicPdf(radius, diskR);
        if (diskPdf <= 0.0f || height <= 0.0f) continue;
        float o[3], d[3];
        for (int k = 0; k < 3; ++k) { o[k] = P[k] + dn[k] * height + dt[k] * (diskR * std::cos(phi)) + db[k] * (diskR * std::sin(phi)); d[k] = -dn[k]; }
        rays.Each(o, d, 2.0f * height, [&](const MeshRays::Strike& hit) {
            auto along = [&](const float a[3]) { return std::fabs(a[0] * hit.ng[0] + a[1] * hit.ng[1] + a[2] * hit.ng[2]); };
            const float pdfN = pickN * along(dn), pdfT = pickT * along(dt), pdfB = pickB * along(db);
            const float sq = pdfN * pdfN + pdfT * pdfT + pdfB * pdfB;
            if (sq <= 0.0f) return;
            const float dx = hit.p[0] - P[0], dy = hit.p[1] - P[1], dz = hit.p[2] - P[2];
            const float w = pdfN / sq * CubicPdf(radius, std::sqrt(dx * dx + dy * dy + dz * dz)) / diskPdf;
            for (int k = 0; k < 3; ++k) sum[k] += w * hit.n[k];
        });
    }
    const float length = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
    if (length > 1e-12f) for (int k = 0; k < 3; ++k) out[k] = sum[k] / length;
}

}  // namespace bevel
