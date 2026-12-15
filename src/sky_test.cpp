#include <cmath>
#include <cstdio>
#include "sky_texture.h"

static int failures = 0;
static void Check(bool ok, const char* what) { if (!ok) { std::printf("FAIL %s\n", what); ++failures; } }

int main() {
    const char* names[4] = {"Preetham", "Hosek-Wilkie", "single scattering", "multiple scattering"};
    for (int type = 0; type < 4; ++type) {
        skytex::Params p;
        p.type = type;
        p.sunElevation = 0.6f; p.sunRotation = 0.0f;                        // Nishita: 34 degrees up
        const float up = std::sin(0.6f), across = std::cos(0.6f);
        p.sunDirection[0] = 0; p.sunDirection[1] = 0; p.sunDirection[2] = 1;
        p.sunDirection[0] = across; p.sunDirection[2] = up;                 // the others take a direction
        const skytex::Sky sky(p);
        float zenith[3], low[3];
        const float z[3] = {0, 0, 1}, l[3] = {1, 0.4f, 0.1f};
        sky.Eval(z, zenith); sky.Eval(l, low);
        char what[100];
        std::snprintf(what, sizeof what, "%s: the zenith is blue (%.3f %.3f %.3f)", names[type], zenith[0], zenith[1], zenith[2]);
        Check(zenith[2] > zenith[0] && zenith[2] > 0.0f && std::isfinite(zenith[1]), what);
        Check(low[0] >= 0.0f && std::isfinite(low[0]) && std::isfinite(low[2]), "finite near the horizon");
    }
    skytex::Params p;   // the default: multiple scattering, sun 15 degrees up, which Nishita puts at rotation 0 along... find it by its brightness
    const skytex::Sky sky(p);
    float best[3] = {}, peak = 0;
    for (int i = 0; i < 720; ++i) {
        const float a = float(i) * 3.14159265f / 360.0f, d[3] = {std::cos(a) * 0.9659f, std::sin(a) * 0.9659f, 0.2588f};
        float c[3]; sky.Eval(d, c);
        if (c[1] > peak) { peak = c[1]; best[0] = c[0]; }
    }
    Check(peak > 50.0f, "the sun disc is far brighter than the sky");
    std::printf(failures ? "sky test FAILED\n" : "sky test OK\n");
    return failures ? 1 : 0;
}
