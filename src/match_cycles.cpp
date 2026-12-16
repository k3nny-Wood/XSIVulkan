#include "match_cycles.h"
#include <cmath>

SceneLight ToViewportLight(const RenderLight& in) {
    const float pi = 3.14159265f;
    SceneLight out{};
    out.physical = 1;
    const float* m = in.matrix;
    float length = std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10]);
    if (length < 1e-12f) length = 1.0f;
    for (int k = 0; k < 3; ++k) { out.position[k] = m[12 + k]; out.direction[k] = -m[8 + k] / length; }
    out.cosHalfCone = -1.0f;
    float scale = 0.0f;   // of the colour: the viewport's lights give the irradiance / pi
    if (in.kind == kRenderSun) {
        out.type = 1;
        scale = in.power / pi;
    } else if (in.kind == kRenderArea) {
        out.type = 3;
        // the power leaves the whole surface, as a matt one gives it off: radiance P / (pi A), whatever its size
        const float shrink = in.ellipse ? std::sqrt(pi) / 2.0f : 1.0f;   // a rectangle with the ellipse's area
        for (int k = 0; k < 3; ++k) { out.axisU[k] = m[k] * in.width * 0.5f * shrink; out.axisV[k] = m[4 + k] * in.height * 0.5f * shrink; }
        const float* u = out.axisU;
        const float* v = out.axisV;
        const float c[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        out.area = 4.0f * std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
        const float half = (in.spreadDegrees < 1.0f ? 1.0f : in.spreadDegrees) * pi / 360.0f;
        if (in.spreadDegrees < 179.9f) {   // Cycles keeps the power while narrowing the beam
            out.spreadTan = std::tan(half);
            out.spreadScale = 1.0f / (out.spreadTan - half);
        }
        scale = in.power / pi;
    } else {
        out.type = in.kind == kRenderSpot ? 2 : 0;
        out.radius = in.radius;
        if (in.ies > 0) {   // the profile's angles are measured in the light's own space
            out.ies = in.ies;
            float x = 0, y = 0;
            for (int k = 0; k < 3; ++k) { x += m[k] * m[k]; y += m[4 + k] * m[4 + k]; }
            x = x > 1e-24f ? 1.0f / std::sqrt(x) : 1.0f; y = y > 1e-24f ? 1.0f / std::sqrt(y) : 1.0f;
            for (int k = 0; k < 3; ++k) { out.axisU[k] = m[k] * x; out.axisV[k] = m[4 + k] * y; }
        }
        if (out.type == 2) {
            out.cosHalfCone = std::cos(in.spotDegrees * pi / 360.0f);
            out.blend = in.spotBlend < 0.0f ? 0.0f : in.spotBlend > 1.0f ? 1.0f : in.spotBlend;
        }
        scale = in.power / (4.0f * pi * pi);   // intensity P / (4 pi), and / pi
    }
    for (int k = 0; k < 3; ++k) out.color[k] = in.colour[k] * scale;
    return out;
}
