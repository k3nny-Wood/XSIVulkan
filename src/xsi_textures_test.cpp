// Checks xsi_textures against values measured in renders by Softimage 2015's renderer (flat card, constant shader).
#include "xsi_textures.h"
#include <memory>
#include <cmath>
#include <cstdio>

static int g_failed = 0;
static void Check(bool ok, const char* what) {
    if (!ok) { ++g_failed; std::printf("FAIL: %s\n", what); }
}

// the red byte at (u, v) of a baked period of one tile
static int At(XsiProcedural kind, const XsiValues& values, float u, float v) {
    float rgb[3];
    const float t[3] = {u, v, 0.0f};
    XsiColourAt(kind, values, t, rgb);
    return int(rgb[0] * 255.0f + 0.5f);
}

int main() {
    {   // checkerboard: colour 1 where an odd number of t are under their size; it does not repeat by itself
        XsiValues v{{"xsize", {0.3f}}, {"ysize", {0.2f}}, {"zsize", {0.5f}}};
        Check(At(kXsiChecker, v, 0.1f, 0.1f) == 0 && At(kXsiChecker, v, 0.1f, 0.5f) == 255 && At(kXsiChecker, v, 0.5f, 0.1f) == 255 && At(kXsiChecker, v, 0.5f, 0.5f) == 0, "checkerboard quarters");
        Check(At(kXsiChecker, v, 1.1f, 0.5f) == 0, "no repeat past one unit");
    }
    {   // grid, line 1 and fill 0, u_width 0.4 and v_width 0.2
        XsiValues v{{"line_color", {1, 1, 1}}, {"fill_color", {0, 0, 0}}, {"u_width", {0.4f}}, {"v_width", {0.2f}}, {"diffusion", {0.0f}}};
        Check(At(kXsiGrid, v, 0.1f, 0.51f) == 255 && At(kXsiGrid, v, 0.3f, 0.51f) == 0 && At(kXsiGrid, v, 1.3f, 0.51f) == 0, "grid lines, a cell to a unit");
        v["diffusion"] = {0.2f};
        Check(std::abs(At(kXsiGrid, v, 0.3375f, 0.51f) - 87) <= 3 && std::abs(At(kXsiGrid, v, 0.4875f, 0.51f) - 27) <= 3, "grid diffusion 0.2");
        v["diffusion"] = {1.0f};
        Check(std::abs(At(kXsiGrid, v, 0.4875f, 0.51f) - 162) <= 3, "grid diffusion 1");
        v["diffusion"] = {0.0f}; v["contrast"] = {0.5f};
        Check(std::abs(At(kXsiGrid, v, 0.1f, 0.51f) - 191) <= 1 && std::abs(At(kXsiGrid, v, 0.5f, 0.51f) - 64) <= 1, "grid contrast");
    }
    {   // gradient from black at 0.2 to white at 0.8, along u
        XsiValues v{{"gradient_type", {1}}, {"pos_color1", {0.2f}}, {"color1", {0, 0, 0}}, {"pos_color2", {0.8f}}, {"color2", {1, 1, 1}}, {"rgba_interpolation", {1}}};
        Check(At(kXsiGradient, v, 0.1f, 0.5f) == 0 && At(kXsiGradient, v, 0.9f, 0.5f) == 255, "gradient ends");
        Check(std::abs(At(kXsiGradient, v, 0.3125f, 0.5f) - 22) <= 3 && std::abs(At(kXsiGradient, v, 0.4875f, 0.5f) - 119) <= 3, "cosine blend");
        v["rgba_interpolation"] = {0};
        Check(std::abs(At(kXsiGradient, v, 0.4875f, 0.5f) - 122) <= 3, "linear blend");
        v["rgba_interpolation"] = {1}; v["gradient_type"] = {2};
        Check(std::abs(At(kXsiGradient, v, 0.75f, 0.75f) - 128) <= 4, "radial: 1 in the corner");
        v["gradient_type"] = {3};
        Check(At(kXsiGradient, v, 0.5f, 0.25f) == 0 && At(kXsiGradient, v, 0.5f, 0.75f) == 255 && std::abs(At(kXsiGradient, v, 0.75f, 0.75f) - 250) <= 4, "angular: from the bottom");
        v["gradient_type"] = {5};
        Check(std::abs(At(kXsiGradient, v, 0.75f, 0.5f) - 203) <= 4, "the other diagonal");
        v["gradient_type"] = {1}; v["clip"] = {1};
        Check(At(kXsiGradient, v, 0.9f, 0.5f) == 0, "clip blanks past the last stop");
    }
    {   // tiling of a picture whose red is u and green is v
        std::vector<uint8_t> source(256 * 256 * 4, 255);
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) { source[(y * 256 + x) * 4] = uint8_t(x); source[(y * 256 + x) * 4 + 1] = uint8_t(y); }
        auto red = [](const std::vector<uint8_t>& p, int w, int h, float u, float v) {
            u -= std::floor(u); v -= std::floor(v);
            return int(p[(size_t(v * h) * w + size_t(u * w)) * 4]);
        };
        std::vector<uint8_t> out;
        int w = 0, h = 0;
        float tile[2];
        XsiTiling crop;
        crop.min[0] = 0.25f; crop.max[0] = 0.75f; crop.max[1] = 0.5f;
        XsiBakePicture(source, 256, 256, crop, out, w, h, tile);
        Check(w == 128 && h == 128 && tile[0] == 1.0f, "a crop keeps the picture's texel density");
        Check(std::abs(red(out, w, h, 0.1f, 0.5f) - 77) <= 2, "min + u (max - min)");
        XsiTiling mirrored;
        mirrored.repeats[0] = 3.0f; mirrored.alternate[0] = true;
        XsiBakePicture(source, 256, 256, mirrored, out, w, h, tile);
        Check(w == 512 && tile[0] == 1.5f, "alternate bakes two tiles");
        // measured: at u 0.1 (first tile, turned over) 0.706; at u 0.45 (second) 0.345
        Check(std::abs(red(out, w, h, 0.1f * tile[0], 0.5f) - 180) <= 3 && std::abs(red(out, w, h, 0.45f * tile[0], 0.5f) - 88) <= 3, "every even tile is turned over");
        XsiTiling outside;
        outside.max[0] = 2.0f;
        XsiBakePicture(source, 256, 256, outside, out, w, h, tile);
        Check(red(out, w, h, 0.8f, 0.5f) == 0, "black past the picture's edge");
        XsiTiling twice;
        twice.repeats[0] = twice.repeats[1] = 2.0f;
        XsiSpread(source, 256, 256, twice, 4096, out, w, h);
        Check(w == 512 && h == 512 && std::abs(red(out, w, h, 0.6f, 0.5f) - 51) <= 2, "spread over the whole square");
    }
    {   // graphs: a tiled picture, a node's source and the bake; the patterns of Softimage's own shader need Softimage
        XsiTiling twice;
        twice.repeats[0] = twice.repeats[1] = 2.0f;
        auto pixels = std::make_shared<const std::vector<uint8_t>>(std::vector<uint8_t>{255, 0, 0, 255, 0, 0, 255, 255});
        std::vector<uint8_t> out;
        XsiBakeGraph(XsiPictureGraph(pixels, 2, 1, twice), 4, 1, out);
        Check(out[0] > 200 && out[4 + 2] > 200 && out[8] > 200 && out[12 + 2] > 200, "a picture repeats in a graph");
        Check(!XsiCanShow(kXsiRock) && !XsiProceduralGraph(kXsiRock, XsiValues{}, XsiTiling{}, {}), "no shader outside Softimage");
        Check(XsiCanShow(kXsiChecker), "the checker is worked out here");
    }
    Check(XsiProceduralOf("Softimage.txt3d-checkerboard.1.0") == kXsiChecker && XsiProceduralOf("Softimage.txt2d-image-explicit.1.0") == kXsiNone && XsiProceduralOf("Softimage.txt2d-ripple_v3.1.0") == kXsiRipple, "program ids");
    std::printf(g_failed ? "xsi textures test FAILED\n" : "xsi textures test OK\n");
    return g_failed ? 1 : 0;
}
