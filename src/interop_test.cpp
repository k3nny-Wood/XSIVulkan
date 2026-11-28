// Standalone check of spikes 2 and 3 outside Softimage, in the same kind of context its viewer creates
// (legacy wglCreateContext). Renders into a GL framebuffer object and verifies pixels.
//   interop_test.exe [--frames N]
#include "gl_api.h"
#include "interop.h"
#include "environment.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

typedef void(APIENTRY* GenFn)(GLsizei, GLuint*);
typedef void(APIENTRY* BindFn)(GLenum, GLuint);
typedef void(APIENTRY* StorageFn)(GLenum, GLenum, GLsizei, GLsizei);
typedef void(APIENTRY* AttachFn)(GLenum, GLenum, GLenum, GLuint);
typedef GLenum(APIENTRY* StatusFn)(GLenum);
template <class T> static T Get(const char* n) { return reinterpret_cast<T>(wglGetProcAddress(n)); }

static int g_failures = 0;
static void Check(bool ok, const char* what) { if (!ok) { ++g_failures; printf("FAIL: %s\n", what); } }

struct Px { unsigned char c[4]; };
static Px Read(int x, int y) { Px p{}; glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p.c); return p; }
static bool Near(const Px& p, int r, int g, int b) { return abs(p.c[0] - r) <= 1 && abs(p.c[1] - g) <= 1 && abs(p.c[2] - b) <= 1; }

static void Quad(float x0, float y0, float x1, float y1, float windowDepth) {
    const float z = windowDepth * 2.0f - 1.0f;
    glBegin(GL_QUADS); glVertex3f(x0, y0, z); glVertex3f(x1, y0, z); glVertex3f(x1, y1, z); glVertex3f(x0, y1, z); glEnd();
}

static void Identity(float m[16]) { for (int i = 0; i < 16; ++i) m[i] = (i % 5) ? 0.0f : 1.0f; }

// one triangle at depth z (object space), all normals the same
static bool Triangle(uint32_t id, float ax, float ay, float bx, float by, float cx, float cy, float z, float nx, float nz, std::string& err) {
    const float v[24] = {ax, ay, z, nx, 0, nz, 0, 0, bx, by, z, nx, 0, nz, 0, 0, cx, cy, z, nx, 0, nz, 0, 0};
    const uint32_t i[3] = {0, 1, 2};
    return InteropSetMesh(id, v, 3, i, 3, err);
}

static DrawItem Item(uint32_t mesh, int r, int g, int b) {
    DrawItem d{}; d.mesh = mesh; Identity(d.model);
    d.color[0] = r / 255.0f; d.color[1] = g / 255.0f; d.color[2] = b / 255.0f; d.color[3] = 1.0f;
    return d;
}

// Depth test between meshes, lighting from the normal, the model matrix, vertex updates and removal.
static void MeshChecks(unsigned fbo, BindFn bindF) {
    const int w = 640, h = 360;
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h;
    std::string err;
    auto at = [&](float x, float y) { return Read(int((x * 0.5f + 0.5f) * w), int((y * 0.5f + 0.5f) * h)); };
    auto draw = [&](const std::vector<DrawItem>& items) {
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, items, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "mesh frame renders");
    };
    Check(Triangle(10, -0.9f, -0.9f, 0.9f, -0.9f, -0.9f, 0.9f, -0.5f, 0.0f, 1.0f, err), "near mesh uploads");
    Check(Triangle(11, -0.9f, -0.9f, 0.9f, -0.9f, -0.9f, 0.9f, 0.5f, 0.8660254f, 0.5f, err), "far mesh uploads");
    draw({Item(10, 200, 0, 0), Item(11, 0, 200, 0)});
    Check(Near(at(-0.5f, -0.5f), 200, 0, 0), "the nearer mesh wins when it is drawn first");
    draw({Item(11, 0, 200, 0), Item(10, 200, 0, 0)});
    Check(Near(at(-0.5f, -0.5f), 200, 0, 0), "the nearer mesh wins when it is drawn last");
    draw({Item(11, 0, 200, 0)});
    Check(Near(at(-0.5f, -0.5f), 0, 125, 0), "a tilted normal is lit by 0.25 + 0.75 * 0.5");
    DrawItem moved = Item(10, 200, 0, 0); moved.model[12] = 1.0f;   // one unit to the right
    draw({moved});
    Check(Near(at(-0.5f, -0.5f), 51, 77, 102) && Near(at(0.5f, -0.5f), 200, 0, 0), "the model matrix moves the mesh");
    const float upper[24] = {-0.9f, 0.9f, 0, 0, 0, 1, 0, 0, 0.9f, 0.9f, 0, 0, 0, 1, 0, 0, 0.9f, -0.9f, 0, 0, 0, 1, 0, 0};
    Check(InteropSetMesh(10, upper, 3, nullptr, 0, err), "vertices update without new triangles");
    draw({Item(10, 200, 0, 0)});
    Check(Near(at(0.5f, 0.5f), 200, 0, 0) && Near(at(-0.5f, -0.5f), 51, 77, 102), "the updated vertices are drawn");
    const uint32_t bad[3] = {0, 1, 7};
    Check(!InteropSetMesh(12, upper, 3, bad, 3, err), "an out-of-range index is refused");
    InteropRemoveMesh(10);
    draw({Item(10, 200, 0, 0)});
    Check(Near(at(0.5f, 0.5f), 51, 77, 102), "a removed mesh is no longer drawn");

    // a full-view quad, split in two index ranges, with a 2x2 picture: bottom row red, green; top row blue, white
    const float quad[32] = {-1, -1, 0, 0.866025f, 0, 0.5f, 0, 0,  1, -1, 0, 0.866025f, 0, 0.5f, 1, 0,  1, 1, 0, 0.866025f, 0, 0.5f, 1, 1,  -1, 1, 0, 0.866025f, 0, 0.5f, 0, 1};
    const uint32_t two[6] = {0, 1, 2, 0, 2, 3};
    const uint8_t picture[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    Check(InteropSetMesh(20, quad, 4, two, 6, err), "textured quad uploads");
    Check(InteropSetTexture(7, picture, 2, 2, err), "texture uploads");
    DrawItem tex = Item(20, 255, 255, 255); tex.texture = 7; tex.color[3] = 0.0f;   // constant: no lighting
    draw({tex});
    Check(Near(at(-0.5f, -0.5f), 255, 0, 0) && Near(at(0.5f, -0.5f), 0, 255, 0), "the first row of the image is at v = 0");
    Check(Near(at(-0.5f, 0.5f), 0, 0, 255) && Near(at(0.5f, 0.5f), 255, 255, 255), "the image is the right way round");
    tex.color[3] = 1.0f; tex.color[0] = 200 / 255.0f;
    draw({tex});
    Check(Near(at(-0.5f, -0.5f), 125, 0, 0), "texture, colour and lighting multiply");
    DrawItem half = Item(20, 200, 0, 0); half.color[3] = 0.0f; half.firstIndex = 0; half.indexCount = 3;   // lower right triangle
    DrawItem other = Item(20, 0, 200, 0); other.color[3] = 0.0f; other.firstIndex = 3; other.indexCount = 3;
    draw({half, other});
    Check(Near(at(0.5f, -0.5f), 200, 0, 0) && Near(at(-0.5f, 0.5f), 0, 200, 0), "each index range gets its own colour");
    DrawItem missing = Item(20, 200, 0, 0); missing.color[3] = 0.0f; missing.texture = 99;
    draw({missing});
    Check(Near(at(-0.5f, -0.5f), 200, 0, 0), "an unknown texture draws plain colour");
    DrawItem past = Item(20, 200, 0, 0); past.firstIndex = 3; past.indexCount = 6;
    draw({past});
    Check(Near(at(0.5f, 0.5f), 51, 77, 102), "a range past the end draws nothing");
    InteropClearTextures();
    draw({tex});
    Check(Near(at(-0.5f, -0.5f), 125, 159, 159), "cleared textures fall back to plain colour");
    // scene lights on a quad facing the camera (identity view and projection: an orthographic view)
    const float flat[32] = {-1, -1, 0, 0, 0, 1, 0, 0,  1, -1, 0, 0, 0, 1, 0, 0,  1, 1, 0, 0, 0, 1, 0, 0,  -1, 1, 0, 0, 0, 1, 0, 0};
    Check(InteropSetMesh(30, flat, 4, two, 6, err), "lit quad uploads");
    auto lit = [&](int type, float px, float py, float pz, float dx, float dy, float dz, float cone) {
        f.lightCount = 1;
        f.lights[0] = SceneLight{type, {0.5f, 0.5f, 0.5f}, {px, py, pz}, {dx, dy, dz}, cone};
        draw({Item(30, 200, 200, 200)});
        return at(-0.5f, -0.5f);
    };
    Check(Near(lit(1, 0, 0, 0, 0, 0, -1, 0), 130, 130, 130), "an infinite light facing the surface");
    Check(Near(lit(1, 0, 0, 0, 0, 0, 1, 0), 30, 30, 30), "a light from behind leaves only the ambient");
    Check(Near(lit(0, -0.5f, -0.5f, 10, 0, 0, -1, 0), 130, 130, 130), "a point light above the pixel");
    Check(Near(lit(0, -0.5f, -0.5f, -10, 0, 0, -1, 0), 30, 30, 30), "a point light behind the surface");
    Check(Near(lit(2, -0.5f, -0.5f, 10, 0, 0, -1, 0.99f), 130, 130, 130), "inside a spot's cone");
    Check(Near(lit(2, 5, 5, 10, 0, 0, -1, 0.99f), 30, 30, 30), "outside a spot's cone");
    f.view[14] = -0.25f;   // the camera moves: lights follow the view matrix
    Check(Near(lit(0, -0.5f, -0.5f, 10, 0, 0, -1, 0), 130, 130, 130), "lights are moved into view space");
    f.view[14] = 0.0f; f.lightCount = 0;
    // normal maps: a quad facing the camera with UVs along x and y, one-pixel maps tilting the normal
    const float mappedQuad[32] = {-1, -1, 0, 0, 0, 1, 0, 0,  1, -1, 0, 0, 0, 1, 1, 0,  1, 1, 0, 0, 0, 1, 1, 1,  -1, 1, 0, 0, 0, 1, 0, 1};
    float mirrored[32]; std::memcpy(mirrored, mappedQuad, sizeof mirrored); for (int i = 0; i < 4; ++i) mirrored[i * 8 + 6] = 1.0f - mirrored[i * 8 + 6];
    const uint8_t tiltU[4] = {238, 128, 191, 255}, tiltV[4] = {128, 238, 191, 255};   // about 60 degrees towards +u, +v
    Check(InteropSetMesh(31, mappedQuad, 4, two, 6, err) && InteropSetMesh(32, mirrored, 4, two, 6, err), "normal-mapped quads upload");
    Check(InteropSetTexture(8, tiltU, 1, 1, err) && InteropSetTexture(9, tiltV, 1, 1, err), "normal maps upload");
    auto bump = [&](uint32_t mesh, uint32_t map, float dx, float dy, float dz, int invert) {
        f.lightCount = 1; f.invertNormalY = invert;
        f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {dx, dy, dz}, 0};
        DrawItem d = Item(mesh, 200, 200, 200); d.normalMap = map;
        draw({d});
        return at(-0.5f, -0.5f);
    };
    Check(Near(bump(31, 0, 0, 0, -1, 0), 130, 130, 130), "without a map the surface is lit face on");
    Check(Near(bump(31, 8, 0, 0, -1, 0), 80, 80, 80), "a tilted normal catches less light from the front");
    Check(Near(bump(31, 8, -1, 0, 0, 0), 117, 117, 117), "and more from the side it leans to (+u)");
    Check(Near(bump(32, 8, -1, 0, 0, 0), 30, 30, 30), "mirrored UVs lean the other way");
    Check(Near(bump(31, 9, 0, -1, 0, 0), 117, 117, 117), "green points along +v");
    Check(Near(bump(31, 9, 0, -1, 0, 1), 30, 30, 30), "inverting green turns it over");
    f.lightCount = 0; f.invertNormalY = 0;
    InteropClearTextures();
    // highlights, on the same kind of quad facing the camera
    Check(InteropSetMesh(33, mappedQuad, 4, two, 6, err), "specular quad uploads");
    const uint8_t black[4] = {0, 0, 0, 255}, grey[4] = {128, 128, 128, 255};
    Check(InteropSetTexture(10, black, 1, 1, err) && InteropSetTexture(11, grey, 1, 1, err), "specular maps upload");
    auto shine = [&](float dx, float dz, float exponent, uint32_t map) {
        f.lightCount = 1;
        f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {dx, 0, dz}, 0};
        DrawItem d = Item(33, 200, 200, 200); d.specular[0] = 0.2f; d.shininess = exponent; d.specularMap = map;
        draw({d});
        return at(-0.5f, -0.5f);
    };
    Check(Near(shine(0, -1, 50, 0), 156, 130, 130), "a highlight in the specular colour, face on");
    Check(Near(shine(0, -1, 1000, 0), 156, 130, 130), "the largest exponent");
    Check(Near(shine(0, -1, 50, 10), 130, 130, 130), "a black specular map removes it");
    Check(Near(shine(0, -1, 50, 11), 143, 130, 130), "a grey specular map halves it");
    Check(Near(shine(-0.8660254f, -0.5f, 2, 0), 86, 80, 80), "a wide highlight seen off its centre");
    Check(Near(shine(-0.8660254f, -0.5f, 50, 0), 80, 80, 80), "a tight one is gone there");
    DrawItem unlit = Item(33, 200, 200, 200); unlit.color[3] = 0.0f; unlit.specular[0] = 1.0f; unlit.shininess = 50;
    draw({unlit});
    Check(Near(at(-0.5f, -0.5f), 200, 200, 200), "constant materials have no highlight");
    f.lightCount = 0;
    InteropClearTextures();
    InteropClearMeshes();
    printf("mesh checks done\n");
}

// The .hdr reader and the preparation of environment light, checked without the GPU; leaves a constant environment of
// radiance (0.5, 0.25, 0.125) in `data`.
static void EnvironmentChecks(EnvironmentData& data) {
    char dir[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, dir);
    const std::string path = std::string(dir) + "xsivk_test.hdr";
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) { Check(false, "a temporary .hdr can be written"); return; }
    fputs("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 16\n", f);
    for (int y = 0; y < 8; ++y) {   // run-length encoded: every pixel (0.5, 0.25, 0.125)
        const unsigned char head[4] = {2, 2, 0, 16};
        fwrite(head, 1, 4, f);
        for (int value : {128, 64, 32, 128}) { fputc(128 + 16, f); fputc(value, f); }
    }
    fclose(f);
    EnvironmentLevel image;
    std::string err;
    const bool ok = LoadHdr(std::wstring(path.begin(), path.end()), image, err);
    Check(ok, "the .hdr file loads");
    Check(ok && image.width == 16 && image.height == 8 && fabsf(image.rgb[0] - 0.5f) < 1e-5f && fabsf(image.rgb[image.rgb.size() - 1] - 0.125f) < 1e-5f, "its pixels are decoded");
    Check(!LoadHdr(L"no such file.hdr", image, err) && !err.empty(), "a missing file is reported");
    DeleteFileA(path.c_str());
    EnvironmentLevel flat{64, 32, std::vector<float>(64 * 32 * 3)};
    for (size_t i = 0; i < flat.rgb.size(); i += 3) { flat.rgb[i] = 0.5f; flat.rgb[i + 1] = 0.25f; flat.rgb[i + 2] = 0.125f; }
    PrepareEnvironment(flat, data);
    Check(fabsf(data.diffuse[0][0] * 0.282095f - 0.5f) < 0.005f && fabsf(data.diffuse[4][0]) < 0.005f && fabsf(data.diffuse[6][0]) < 0.005f, "an even sky gives even diffuse light");
    bool even = data.specular.size() == 6;
    for (const EnvironmentLevel& l : data.specular) for (size_t i = 0; i < l.rgb.size(); i += 3) even = even && fabsf(l.rgb[i] - 0.5f) < 0.01f;
    Check(even, "and the blurred levels keep its brightness");
    // a sky above, dark below
    for (int y = 16; y < 32; ++y) for (int x = 0; x < 64; ++x) for (int k = 0; k < 3; ++k) flat.rgb[(y * 64 + x) * 3 + k] = 0.0f;
    EnvironmentData half;
    PrepareEnvironment(flat, half);
    auto up = [&](float sign) { return half.diffuse[0][0] * 0.282095f + sign * half.diffuse[1][0] * 0.488603f; };
    Check(up(1.0f) > 0.4f && up(-1.0f) < 0.1f, "surfaces facing the bright sky get its light");
}

// PBR materials, the environment and faked depth.
static void PbrChecks(unsigned fbo, BindFn bindF, const EnvironmentData& data) {
    const int w = 640, h = 360;
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h; f.environmentIntensity = 1.0f;
    std::string err;
    auto at = [&](float x, float y) { return Read(int((x * 0.5f + 0.5f) * w), int((y * 0.5f + 0.5f) * h)); };
    auto draw = [&](const DrawItem& item) {
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, {item}, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "PBR frame renders");
        return at(-0.5f, -0.5f);
    };
    const float quad[32] = {-1, -1, 0, 0, 0, 1, 0, 0,  1, -1, 0, 0, 0, 1, 1, 0,  1, 1, 0, 0, 0, 1, 1, 1,  -1, 1, 0, 0, 0, 1, 0, 1};
    const uint32_t two[6] = {0, 1, 2, 0, 2, 3};
    Check(InteropSetMesh(40, quad, 4, two, 6, err), "PBR quad uploads");
    DrawItem m = Item(40, 255, 255, 255); m.pbr = 1; m.roughness = 1.0f; m.metallic = 0.0f;
    const Px head = draw(m);
    Check(head.c[0] > 150 && head.c[0] == head.c[1], "without lights or environment a headlight shows the surface");
    f.lightCount = 1; f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0};
    const Px matt = draw(m);
    m.roughness = 0.1f;
    const Px glossy = draw(m);
    Check(glossy.c[0] > matt.c[0], "a smooth surface shows a brighter highlight");
    DrawItem red = Item(40, 255, 0, 0); red.pbr = 1; red.roughness = 0.3f; red.metallic = 1.0f;
    const Px metal = draw(red);
    red.metallic = 0.0f;
    const Px paint = draw(red);
    Check(metal.c[1] < 40 && paint.c[1] > metal.c[1], "a metal's highlight takes the albedo colour, paint's stays white");
    const uint8_t black[4] = {0, 0, 0, 255}, grey[4] = {128, 128, 128, 255};
    Check(InteropSetTexture(12, black, 1, 1, err) && InteropSetTexture(13, grey, 1, 1, err), "PBR maps upload");
    red.metallic = 1.0f; red.metallicMap = 12;
    Check(Near(draw(red), paint.c[0], paint.c[1], paint.c[2]), "a black metallic map makes it paint again");

    f.lightCount = 0;
    EnvironmentImage levels[8];
    for (size_t i = 0; i < data.specular.size(); ++i) levels[i] = {data.specular[i].width, data.specular[i].height, data.specular[i].rgb.data()};
    const EnvironmentImage behind{data.background.width, data.background.height, data.background.rgb.data()};
    Check(InteropSetEnvironment(levels, int(data.specular.size()), &data.diffuse[0][0], behind, err), "the environment uploads");
    {   // as a background: behind what the host drew, in perspective views only
        ViewFrame sky = f;
        const float focal = 1.7320508f, nearZ = 0.1f, farZ = 100.0f;
        float persp[16] = {};
        persp[0] = focal * h / w; persp[5] = focal; persp[10] = -(farZ + nearZ) / (farZ - nearZ); persp[11] = -1.0f; persp[14] = -2.0f * farZ * nearZ / (farZ - nearZ);
        auto frame = [&](float blur) {
            bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
            glDisable(GL_BLEND); glDepthMask(GL_TRUE);
            glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            glColor3f(1, 1, 1); Quad(-0.2f, -0.2f, 0.2f, 0.2f, 0.7f);   // "the grid"
            sky.backgroundBlur = blur;
            Check(InteropRender(sky, {}, err), "background frame renders");
        };
        std::memcpy(sky.projection, persp, sizeof persp);
        sky.showBackground = 1;
        frame(0.0f);
        const Px seen = at(-0.7f, 0.6f);
        Check(seen.c[0] > seen.c[1] && seen.c[1] > seen.c[2] && seen.c[0] > 100, "the environment shows behind the scene");
        Check(Near(at(0.0f, 0.0f), 255, 255, 255), "what the host drew stays in front of it");
        frame(0.5f);
        Check(Near(at(-0.7f, 0.6f), seen.c[0], seen.c[1], seen.c[2]), "an even sky blurred looks the same");
        sky.showBackground = 0; frame(0.0f);
        Check(Near(at(-0.7f, 0.6f), 51, 77, 102), "switched off, the host's background remains");
        sky.showBackground = 1; Identity(sky.projection); frame(0.0f);
        Check(Near(at(-0.7f, 0.6f), 51, 77, 102), "orthographic views keep the host's background");
    }
    m.roughness = 1.0f;
    const Px sky = draw(m);
    Check(sky.c[0] > sky.c[1] && sky.c[1] > sky.c[2] && sky.c[0] > 100, "the environment lights the surface in its colour");
    f.environmentIntensity = 2.0f;
    Check(draw(m).c[0] > sky.c[0], "its intensity brightens it");
    f.environmentIntensity = 1.0f; f.exposure = -2.0f;
    Check(draw(m).c[0] < sky.c[0], "exposure darkens it");
    f.exposure = 0.0f; m.aoMap = 12;
    Check(Near(draw(m), 0, 0, 0), "a black occlusion map removes the environment light");
    m.aoMap = 0;
    DrawItem mirror = Item(40, 255, 255, 255); mirror.pbr = 1; mirror.metallic = 1.0f; mirror.roughness = 0.05f;
    const Px shiny = draw(mirror);
    Check(shiny.c[0] > shiny.c[1] && shiny.c[1] > shiny.c[2] && shiny.c[0] > 100, "a mirror reflects the environment");
    DrawItem phong = Item(40, 200, 200, 200);
    const Px ambient = draw(phong);
    Check(ambient.c[0] > ambient.c[2], "the environment is the ambient light of the other materials");
    InteropClearEnvironment();
    f.lightCount = 1; f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0};
    Check(Near(draw(phong), 130, 130, 130), "without it they are lit as before");

    // faked depth: seen at an angle, a deep height map shifts which texel shows; face on it does not
    std::vector<uint8_t> stripes(64 * 4), deep(4, 0);
    for (int i = 0; i < 64; ++i) { stripes[i * 4] = i < 20 ? 255 : 0; stripes[i * 4 + 1] = i < 20 ? 0 : 255; stripes[i * 4 + 2] = 0; stripes[i * 4 + 3] = 255; }
    deep[3] = 255;
    Check(InteropSetTexture(14, stripes.data(), 64, 1, err) && InteropSetTexture(15, deep.data(), 1, 1, err), "stripe and height maps upload");
    DrawItem relief = Item(40, 255, 255, 255); relief.pbr = 1; relief.roughness = 1.0f; relief.texture = 14; relief.heightMap = 15;
    auto colourAt = [&](float x) { return Read(int((x * 0.5f + 0.5f) * w), h / 2); };
    relief.heightScale = 0.25f;
    draw(relief);
    Check(colourAt(-0.6f).c[0] > colourAt(-0.6f).c[1] && colourAt(-0.2f).c[1] > colourAt(-0.2f).c[0], "face on, depth moves nothing");
    const float c = 0.5f, sn = 0.8660254f;   // the view turned 60 degrees about Y; screen -0.3 is u = 0.2 on the flat quad, and depth shifts it towards +u
    f.view[0] = c; f.view[2] = -sn; f.view[8] = sn; f.view[10] = c;
    f.lights[0].direction[0] = 0; f.lights[0].direction[2] = -1;
    relief.heightScale = 0.0f;
    draw(relief);
    const Px flatEdge = colourAt(-0.3f);
    relief.heightScale = 0.25f;
    draw(relief);
    const Px deepEdge = colourAt(-0.3f);
    Check(abs(int(flatEdge.c[0]) - int(deepEdge.c[0])) > 40, "at an angle, depth shifts the picture");
    f.view[0] = 1; f.view[2] = 0; f.view[8] = 0; f.view[10] = 1;
    InteropClearTextures();
    InteropClearMeshes();
    printf("PBR checks done\n");
}

int main(int argc, char** argv) {
    int frames = 300;
    for (int i = 1; i + 1 < argc; ++i) if (!strcmp(argv[i], "--frames")) frames = atoi(argv[i + 1]);

    WNDCLASSA wc{}; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "xsivk_test"; wc.style = CS_OWNDC;
    RegisterClassA(&wc);
    HWND wnd = CreateWindowA(wc.lpszClassName, "interop test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, wc.hInstance, nullptr);
    HDC dc = GetDC(wnd);
    PIXELFORMATDESCRIPTOR pfd{}; pfd.nSize = sizeof pfd; pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER; pfd.cColorBits = 32; pfd.cDepthBits = 32;
    SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
    HGLRC rc = wglCreateContext(dc);
    if (!rc || !wglMakeCurrent(dc, rc)) { printf("FAIL: no OpenGL context\n"); return 1; }

    printf("%s\n", GlAudit().substr(0, GlAudit().find("extensions (")).c_str());

    auto genF = Get<GenFn>("glGenFramebuffers"); auto bindF = Get<BindFn>("glBindFramebuffer");
    auto genR = Get<GenFn>("glGenRenderbuffers"); auto bindR = Get<BindFn>("glBindRenderbuffer");
    auto storage = Get<StorageFn>("glRenderbufferStorage"); auto attach = Get<AttachFn>("glFramebufferRenderbuffer");
    auto status = Get<StatusFn>("glCheckFramebufferStatus");
    if (!genF || !status) { printf("FAIL: no framebuffer objects\n"); return 1; }

    const int sizes[3][2] = {{640, 360}, {333, 517}, {1920, 1080}};
    GLuint fbo[3], colorRb[3], depthRb[3];
    for (int i = 0; i < 3; ++i) {
        genF(1, &fbo[i]); bindF(GL_FRAMEBUFFER, fbo[i]);
        genR(1, &colorRb[i]); bindR(GL_RENDERBUFFER, colorRb[i]); storage(GL_RENDERBUFFER, GL_RGBA8, sizes[i][0], sizes[i][1]); attach(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colorRb[i]);
        genR(1, &depthRb[i]); bindR(GL_RENDERBUFFER, depthRb[i]); storage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, sizes[i][0], sizes[i][1]); attach(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depthRb[i]);
        Check(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "framebuffer complete");
    }

    double totalMs = 0; int stale = 0, shape = 0, occlusion = 0, background = 0, state = 0;
    for (int n = 0; n < frames; ++n) {
        const int s = (n / 10) % 3, w = sizes[s][0], h = sizes[s][1];   // changes size, as resizing / four views do
        bindF(GL_FRAMEBUFFER, fbo[s]);
        glViewport(0, 0, w, h);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glDepthMask(GL_TRUE);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        // host state that must survive the plugin's drawing
        glEnable(GL_BLEND); glDisable(GL_DEPTH_TEST); glPolygonMode(GL_FRONT_AND_BACK, GL_LINE); glDepthFunc(GL_GREATER);

        ViewFrame f{};
        Identity(f.view); Identity(f.projection); f.width = w; f.height = h;
        const int r = (n * 37) % 256, g = (n * 91 + 50) % 256;   // a different colour every frame: a stale image shows
        std::string err;
        if (n == 0 && !Triangle(1, -0.8f, -0.8f, 0.8f, -0.8f, -0.8f, 0.8f, 0.0f, 0.0f, 1.0f, err)) { printf("FAIL: %s\n", err.c_str()); return 1; }
        const std::vector<DrawItem> items{Item(1, r, g, 255)};
        const auto t0 = std::chrono::steady_clock::now();
        if (!InteropRender(f, items, err)) { printf("FAIL: frame %d: %s\n", n, err.c_str()); return 1; }
        totalMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

        GLint poly[2], func; glGetIntegerv(GL_POLYGON_MODE, poly); glGetIntegerv(GL_DEPTH_FUNC, &func);
        if (!glIsEnabled(GL_BLEND) || glIsEnabled(GL_DEPTH_TEST) || poly[0] != GL_LINE || func != GL_GREATER) ++state;

        // overlays drawn by the host afterwards, one behind the triangle (depth 0.75) and one in front (0.25)
        glDisable(GL_BLEND); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glColor3f(1, 0, 0); Quad(-0.7f, -0.6f, 0.9f, -0.5f, 0.75f);
        glColor3f(0, 1, 0); Quad(-0.7f, -0.4f, 0.9f, -0.3f, 0.25f);
        auto at = [&](float x, float y) { return Read(int((x * 0.5f + 0.5f) * w), int((y * 0.5f + 0.5f) * h)); };
        if (!Near(at(-0.5f, 0.0f), r, g, 255)) ++stale;                       // inside the triangle: this frame's colour
        if (!Near(at(-0.7f, 0.65f), r, g, 255)) ++shape;                      // top-left corner is inside: image is upright
        if (!Near(at(0.5f, 0.5f), 51, 77, 102)) ++background;                 // outside: the host's pixels remain
        if (!Near(at(-0.5f, -0.55f), r, g, 255) || !Near(at(0.6f, -0.55f), 255, 0, 0) ||
            !Near(at(-0.5f, -0.35f), 0, 255, 0) || !Near(at(0.6f, -0.35f), 0, 255, 0)) ++occlusion;
    }
    glFinish();
    printf("Vulkan device  %s\n", InteropDeviceName().c_str());
    printf("frames         %d (3 sizes, up to 1920x1080)\n", frames);
    printf("CPU time per interop frame, average  %.3f ms\n", totalMs / (frames > 0 ? frames : 1));
    printf("wrong frames: stale %d, shape %d, background %d, depth occlusion %d, GL state not restored %d\n", stale, shape, background, occlusion, state);
    Check(!stale, "every frame shows the current Vulkan image");
    Check(!shape, "the image is upright");
    Check(!background, "pixels outside the triangle keep the host's image");
    Check(!occlusion, "host overlays are occluded by the written depth");
    Check(!state, "host GL state is restored");
    MeshChecks(fbo[0], bindF);
    EnvironmentData sky;
    EnvironmentChecks(sky);
    PbrChecks(fbo[0], bindF, sky);
    InteropShutdown();
    wglMakeCurrent(nullptr, nullptr); wglDeleteContext(rc); ReleaseDC(wnd, dc); DestroyWindow(wnd);
    printf(g_failures ? "interop test FAILED\n" : "interop test OK\n");
    return g_failures ? 1 : 0;
}
