// The Bevel node's sampler against a box: flat in the middle of a face, leaning half way to the next face on the edge.
#include "bevel.h"
#include <cstdio>
#include <vector>

static int g_fails = 0;
static void Check(bool ok, const char* what) { if (!ok) { std::printf("FAIL: %s\n", what); ++g_fails; } }

int main() {
    // a cube from -1 to 1, six faces of their own corners (flat shading)
    const float faces[6][4][3] = {
        {{1, -1, -1}, {1, 1, -1}, {1, 1, 1}, {1, -1, 1}}, {{-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1}, {-1, -1, -1}},
        {{-1, 1, -1}, {-1, 1, 1}, {1, 1, 1}, {1, 1, -1}}, {{-1, -1, 1}, {-1, -1, -1}, {1, -1, -1}, {1, -1, 1}},
        {{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}, {{1, -1, -1}, {-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}}};
    const float normals[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    std::vector<float> data;
    std::vector<uint32_t> indices;
    for (int f = 0; f < 6; ++f) {
        const uint32_t first = uint32_t(data.size() / 8);
        for (int c = 0; c < 4; ++c) { for (int k = 0; k < 3; ++k) data.push_back(faces[f][c][k]); for (int k = 0; k < 3; ++k) data.push_back(normals[f][k]); data.push_back(0.0f); data.push_back(0.0f); }
        for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) indices.push_back(first + i);
    }
    MeshRays rays;
    rays.Build(data, indices);
    const float up[3] = {0, 0, 1};
    float out[3];
    const float middle[3] = {0.0f, 0.0f, 1.0f};
    bevel::Normal(rays, middle, up, up, 0.2f, 64, out);
    Check(out[2] > 0.999f, "the middle of a face stays flat");
    const float far[3] = {0.7f, 0.0f, 1.0f};   // 0.3 from the edge, farther than the radius
    bevel::Normal(rays, far, up, up, 0.2f, 64, out);
    Check(out[2] > 0.999f, "beyond the radius it stays flat");
    const float edge[3] = {1.0f, 0.0f, 1.0f};
    bevel::Normal(rays, edge, up, up, 0.2f, 256, out);
    std::printf("on the edge: %.3f %.3f %.3f\n", out[0], out[1], out[2]);
    Check(out[0] > 0.45f && out[0] < 0.9f && out[2] > 0.45f && out[2] < 0.9f && std::fabs(out[1]) < 0.05f, "on the edge it leans towards the side face");
    const float near[3] = {0.9f, 0.0f, 1.0f};
    bevel::Normal(rays, near, up, up, 0.2f, 256, out);
    std::printf("near the edge: %.3f %.3f %.3f\n", out[0], out[1], out[2]);
    Check(out[0] > 0.02f && out[0] < 0.6f && out[2] > out[0], "near the edge it leans less");
    std::printf(g_fails ? "bevel test FAILED\n" : "bevel test OK\n");
    return g_fails ? 1 : 0;
}
