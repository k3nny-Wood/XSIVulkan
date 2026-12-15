#include "sky_texture.h"

#include <algorithm>
#include <cmath>

#include "sky_hosek.h"
#include "sky_nishita.h"

namespace skytex {
namespace {

const float kPi = 3.14159265358979f, kHalfPi = 1.57079632679490f, kTwoPi = 6.28318530717959f;

struct V { float x, y, z; };
float Length(V a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
// Cycles' direction_to_spherical (theta from +Z, phi = atan2(y, x)) and its inverse
float Theta(V d) { return std::acos((std::max)(-1.0f, (std::min)(1.0f, d.z))); }
V FromSpherical(float theta, float phi) { return {std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), std::cos(theta)}; }
float PreciseAngle(V a, V b) { return 2.0f * std::atan2(Length({a.x - b.x, a.y - b.y, a.z - b.z}), Length({a.x + b.x, a.y + b.y, a.z + b.z})); }

// to the working colour space, nothing below zero
void XyzToRgb(float x, float y, float z, float rgb[3]) {
    rgb[0] = (std::max)(0.0f, 3.2404542f * x - 1.5371385f * y - 0.4985314f * z);
    rgb[1] = (std::max)(0.0f, -0.9692660f * x + 1.8760108f * y + 0.0415560f * z);
    rgb[2] = (std::max)(0.0f, 0.0556434f * x - 0.2040259f * y + 1.0572252f * z);
}

float Perez(const float lam[6], float theta, float gamma) {
    return (1.0f + lam[0] * std::exp(lam[1] / std::cos(theta))) * (1.0f + lam[2] * std::exp(lam[3] * gamma) + lam[4] * std::cos(gamma) * std::cos(gamma));
}
float AngleBetween(float thetav, float phiv, float theta, float phi) {
    const float c = std::sin(thetav) * std::sin(theta) * std::cos(phi - phiv) + std::cos(thetav) * std::cos(theta);
    return std::acos((std::max)(-1.0f, (std::min)(1.0f, c)));
}
float HosekTerm(const float* c, float theta, float gamma) {
    const float ct = std::cos(theta), cg = std::cos(gamma);
    const float expM = std::exp(c[4] * gamma), rayM = cg * cg;
    const float mieM = (1.0f + rayM) / std::pow(1.0f + c[8] * c[8] - 2.0f * c[8] * cg, 1.5f);
    return (1.0f + c[0] * std::exp(c[1] / (ct + 0.01f))) * (c[2] + c[3] * expM + c[5] * rayM + c[6] * mieM + c[7] * std::sqrt(ct));
}

}  // namespace

Sky::Sky(const Params& params) : p_(params) {
    // the sun's place, wrapped as the node does before it is compiled
    float elevation = std::fmod(p_.sunElevation, kTwoPi), rotation = std::fmod(p_.sunRotation, kTwoPi);
    if (std::fabs(elevation) >= kPi) elevation -= std::copysign(2.0f, elevation) * kPi;
    if (elevation >= kHalfPi || elevation <= -kHalfPi) { elevation = std::copysign(kPi, elevation) - elevation; rotation += kPi; }
    if (rotation < 0.0f) rotation += kTwoPi;
    rotation = kTwoPi - rotation;
    p_.sunElevation = elevation; p_.sunRotation = rotation;

    if (p_.type == 0 || p_.type == 1) {
        V d{p_.sunDirection[0], p_.sunDirection[1], p_.sunDirection[2]};
        float theta = std::acos(d.z), phi = std::atan2(d.x, d.y);
        if (p_.type == 0) {   // Preetham
            const float t2 = theta * theta, t3 = t2 * theta, T = p_.turbidity, T2 = T * T;
            theta_ = theta; phi_ = phi;
            const float chi = (4.0f / 9.0f - T / 120.0f) * (kPi - 2.0f * theta);
            radiance_[0] = ((4.0453f * T - 4.9710f) * std::tan(chi) - 0.2155f * T + 2.4192f) * 0.06f;
            radiance_[1] = (0.00166f * t3 - 0.00375f * t2 + 0.00209f * theta) * T2 + (-0.02903f * t3 + 0.06377f * t2 - 0.03202f * theta + 0.00394f) * T + (0.11693f * t3 - 0.21196f * t2 + 0.06052f * theta + 0.25886f);
            radiance_[2] = (0.00275f * t3 - 0.00610f * t2 + 0.00317f * theta) * T2 + (-0.04214f * t3 + 0.08970f * t2 - 0.04153f * theta + 0.00516f) * T + (0.15346f * t3 - 0.26756f * t2 + 0.06670f * theta + 0.26688f);
            const float x[5] = {0.1787f * T - 1.4630f, -0.3554f * T + 0.4275f, -0.0227f * T + 5.3251f, 0.1206f * T - 2.5771f, -0.0670f * T + 0.3703f};
            const float y[5] = {-0.0193f * T - 0.2592f, -0.0665f * T + 0.0008f, -0.0004f * T + 0.2125f, -0.0641f * T - 0.8989f, -0.0033f * T + 0.0452f};
            const float z[5] = {-0.0167f * T - 0.2608f, -0.0950f * T + 0.0092f, -0.0079f * T + 0.2102f, -0.0441f * T - 1.6537f, -0.0109f * T + 0.0529f};
            for (int i = 0; i < 5; ++i) { config_[0][i] = x[i]; config_[1][i] = y[i]; config_[2][i] = z[i]; }
            for (int k = 0; k < 3; ++k) radiance_[k] /= Perez(config_[k], 0.0f, theta);
        } else {              // Hosek-Wilkie
            const float turbidity = (std::max)(0.0f, (std::min)(10.0f, p_.turbidity));
            theta = (std::max)(0.0f, (std::min)(kHalfPi, theta));
            theta_ = theta; phi_ = phi;
            SKY_ArHosekSkyModelState* state = SKY_arhosek_xyz_skymodelstate_alloc_init(double(turbidity), double(p_.groundAlbedo), double(kHalfPi - theta));
            for (int k = 0; k < 3; ++k) {
                for (int i = 0; i < 9; ++i) config_[k][i] = float(state->configs[k][i]);
                radiance_[k] = float(state->radiances[k]);
            }
            SKY_arhosekskymodelstate_free(state);
        }
        return;
    }
    // Nishita
    const bool multiple = p_.type == 3;
    const float size = (std::max)(p_.sunSize, 0.0005f);
    p_.sunSize = size;
    if (multiple) SKY_multiple_scattering_precompute_sun(elevation, size, p_.altitude, p_.air, p_.dust, p_.ozone, bottom_, top_);
    else SKY_single_scattering_precompute_sun(elevation, size, p_.altitude, p_.air, p_.dust, bottom_, top_);
    earth_ = -SKY_earth_intersection_angle(p_.altitude);
    table_.assign(size_t(512) * 256 * 3, 0.0f);
    if (multiple) SKY_multiple_scattering_precompute_texture(table_.data(), 3, 512, 256, elevation, p_.altitude, p_.air, p_.dust, p_.ozone);
    else SKY_single_scattering_precompute_texture(table_.data(), 3, 512, 256, elevation, p_.altitude, p_.air, p_.dust, p_.ozone);
}

void Sky::Eval(const float in[3], float rgb[3]) const {
    V dir{in[0], in[1], in[2]};
    const float l = Length(dir);
    if (l > 0.0f) dir = {dir.x / l, dir.y / l, dir.z / l};
    const float theta = Theta(dir);
    if (p_.type == 0 || p_.type == 1) {
        const float phi = -std::atan2(dir.y, dir.x) + kHalfPi;   // Cycles: -spherical.y + pi/2
        const float gamma = AngleBetween(theta, phi, theta_, phi_);
        const float t = (std::min)(theta, kHalfPi - 0.001f);
        if (p_.type == 0) {
            const float x = radiance_[1] * Perez(config_[1], t, gamma), y = radiance_[2] * Perez(config_[2], t, gamma), Y = radiance_[0] * Perez(config_[0], t, gamma);
            const float cy = (std::max)(y, 1e-6f);
            XyzToRgb(x / cy * Y, Y, (1.0f - x - y) / cy * Y, rgb);
        } else {
            const float x = HosekTerm(config_[0], t, gamma) * radiance_[0], y = HosekTerm(config_[1], t, gamma) * radiance_[1], z = HosekTerm(config_[2], t, gamma) * radiance_[2];
            XyzToRgb(x, y, z, rgb);
            const float scale = kTwoPi / 683.0f;
            rgb[0] *= scale; rgb[1] *= scale; rgb[2] *= scale;
        }
        return;
    }
    const float azimuth = std::atan2(dir.y, dir.x);
    const float elevation = kHalfPi - theta;
    const V sun = FromSpherical(p_.sunElevation - kHalfPi, p_.sunRotation - kHalfPi);
    const float away = PreciseAngle(dir, sun), half = p_.sunSize * 0.5f;
    float xyz[3] = {0, 0, 0};
    if (p_.sunDisc && away < half && elevation > earth_) {
        const float y = (elevation - p_.sunElevation) / p_.sunSize + 0.5f;
        const float s = away / half;
        const float limb = 1.0f - 0.6f * (1.0f - std::sqrt((std::max)(0.0f, 1.0f - s * s)));
        for (int k = 0; k < 3; ++k) xyz[k] = (bottom_[k] + (top_[k] - bottom_[k]) * y) * p_.sunIntensity * limb;
    }
    // the table: round the sky by x, from the horizon down and up by y (squeezed toward the horizon)
    float x = (-azimuth - kHalfPi + p_.sunRotation) / kTwoPi;
    x -= std::floor(x);
    const float y = std::copysign(std::sqrt(std::fabs(elevation) * 2.0f / kPi), elevation) * 0.5f + 0.5f;
    const float fx = x * 512.0f - 0.5f, fy = y * 256.0f - 0.5f;
    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
    const float ax = fx - float(x0), ay = fy - float(y0);
    auto at = [&](int i, int j, int k) { i = (std::max)(0, (std::min)(511, i)); j = (std::max)(0, (std::min)(255, j)); return table_[(size_t(j) * 512 + size_t(i)) * 3 + size_t(k)]; };
    for (int k = 0; k < 3; ++k)
        xyz[k] += (at(x0, y0, k) * (1 - ax) + at(x0 + 1, y0, k) * ax) * (1 - ay) + (at(x0, y0 + 1, k) * (1 - ax) + at(x0 + 1, y0 + 1, k) * ax) * ay;
    XyzToRgb(xyz[0], xyz[1], xyz[2], rgb);
}

}  // namespace skytex
