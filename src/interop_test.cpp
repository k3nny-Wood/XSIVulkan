// Standalone check of spikes 2 and 3 outside Softimage, in the same kind of context its viewer creates
// (legacy wglCreateContext). Renders into a GL framebuffer object and verifies pixels.
//   interop_test.exe [--frames N]
#include "gl_api.h"
#include "interop.h"
#include "particle_mesh.h"
#include "strand_mesh.h"
#include "fx_graph.h"
#include "color_lut.h"
#include "match_cycles.h"
#include "environment.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <cstddef>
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

// True displacement on the graphics card, beside the same on the processor.
static void DisplaceChecks(unsigned fbo, BindFn bindF) {
    const int w = 640, h = 360;
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h;
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.6f, 0, -0.8f}, 0}};
    std::string err;
    std::string why;
    if (!InteropCanDisplace(why)) { printf("no displacement on this graphics card: not checked\n"); return; }
    // a square whose picture rises like a roof along u
    std::vector<uint8_t> picture(256 * 256 * 4);
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 256; ++x) {
            const uint8_t v = uint8_t(x < 128 ? x * 2 : (255 - x) * 2);
            for (int k = 0; k < 4; ++k) picture[(size_t(y) * 256 + x) * 4 + k] = v;
        }
    auto map = std::make_shared<HeightMap>();
    map->Make(picture.data(), 256, 256);
    const std::vector<float> base = {-0.9f, -0.9f, 0, 0, 0, 1, 0, 0,  0.9f, -0.9f, 0, 0, 0, 1, 1, 0,  0.9f, 0.9f, 0, 0, 0, 1, 1, 1,  -0.9f, 0.9f, 0, 0, 0, 1, 0, 1};
    const std::vector<uint32_t> indices = {0, 1, 2, 0, 2, 3}, weld = {0, 1, 2, 3};
    std::vector<DisplaceRange> ranges(1);
    ranges[0].count = 6; ranges[0].how.on = true; ranges[0].how.map = map; ranges[0].how.scale = 0.3f; ranges[0].how.midlevel = 0.5f;

    auto draw = [&](uint32_t mesh, std::vector<Px>& out) {
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, {Item(mesh, 200, 200, 200)}, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "a displaced frame renders");
        out.clear();
        for (int y = 40; y < h - 40; y += 8)
            for (int x = 40; x < w - 40; x += 8) out.push_back(Read(x, y));
    };

    DisplaceView view;   // off: split by the picture alone, so that both must make the very same triangles
    Subdivision split;
    std::vector<float> moved;
    Subdivide(base, indices, weld, 4, ranges, view, 1000000, 8, split);
    Displace(split, base, ranges, moved);
    GpuDisplaced card;
    bool ok = InteropDisplaceMesh(41, base.data(), 4, indices.data(), 6, weld.data(), 4, ranges, view, 1000000, 8, card, err);
    if (!ok) printf("FAIL: %s\n", err.c_str());
    Check(ok, "the card displaces a mesh");
    if (!ok) return;
    printf("displaced      %u triangles on the card, %zu on the processor\n", card.triangles, split.indices.size() / 3);
    Check(card.triangles == uint32_t(split.indices.size() / 3), "the card makes as many triangles as the processor");
    Check(card.ranges.size() == 1 && card.ranges[0].first == 0 && card.ranges[0].second == card.triangles * 3, "and says where they are");
    Check(InteropSetMesh(40, moved.data(), uint32_t(moved.size() / 8), split.indices.data(), uint32_t(split.indices.size()), err), "the processor's mesh uploads");
    std::vector<Px> processor, graphics;
    draw(40, processor);
    draw(41, graphics);
    {   // the same frame again: in host copy mode it is not rendered, and the picture must be the very same
        const int before = InteropSkippedFrames();
        std::vector<Px> again;
        draw(41, again);
        bool same = again.size() == graphics.size();
        for (size_t i = 0; same && i < again.size(); ++i) for (int k = 0; k < 4; ++k) if (again[i].c[k] != graphics[i].c[k]) same = false;
        Check(same, "an unchanged frame gives the same picture");
        printf("repeat frame   %s\n", InteropSkippedFrames() > before ? "not rendered again (picture unchanged)" : "rendered again");
    }
    int worst = 0, apart = 0;
    for (size_t i = 0; i < processor.size(); ++i) {
        const int d = (std::max)(abs(int(processor[i].c[0]) - graphics[i].c[0]), abs(int(processor[i].c[1]) - graphics[i].c[1]));
        worst = (std::max)(worst, d);
        if (d > 6) ++apart;
    }
    printf("displaced      picture: %d of %zu samples differ by more than 6 levels (worst %d)\n", apart, processor.size(), worst);
    Check(apart < int(processor.size()) / 20, "the two look alike");

    // two tiled pictures blended by a third: ridges along u below, along v above, the mask going from one to the other
    {
        std::vector<uint8_t> across(128 * 128 * 4), mask(64 * 64 * 4);
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 128; ++x)
                for (int k = 0; k < 4; ++k) across[(size_t(y) * 128 + x) * 4 + k] = uint8_t(y < 64 ? y * 4 : (127 - y) * 4);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                for (int k = 0; k < 4; ++k) mask[(size_t(y) * 64 + x) * 4 + k] = uint8_t(x < 16 ? 0 : (x >= 48 ? 255 : (x - 16) * 8));
        auto above = std::make_shared<HeightMap>(), between = std::make_shared<HeightMap>();
        above->Make(across.data(), 128, 128);
        between->Make(mask.data(), 64, 64);
        std::vector<DisplaceRange> blend = ranges;
        Displacement& how = blend[0].how;
        how.tile[0] = how.tile[1] = 2.0f;
        how.mapB = above; how.tileB[0] = how.tileB[1] = 3.0f;
        how.mask = between;
        float texels[2];
        how.Texels(texels);
        Check(texels[0] == 512.0f && texels[1] == 512.0f, "the finer layer sets the texel size");
        const float u = 0.1f, v = 0.2f;
        Check(std::fabs(how.Sample(u, v, 0) - map->Sample(u * 2, v * 2, 0)) < 0.01f, "where the mask is black, the layer below");
        Check(std::fabs(how.Sample(0.9f, v, 0) - above->Sample(2.7f, v * 3, 0)) < 0.01f, "where it is white, the layer above");
        Subdivision mixed;
        std::vector<float> raised;
        Subdivide(base, indices, weld, 4, blend, view, 1000000, 8, mixed);
        Displace(mixed, base, blend, raised);
        GpuDisplaced made;
        const bool done = InteropDisplaceMesh(41, base.data(), 4, indices.data(), 6, weld.data(), 4, blend, view, 1000000, 8, made, err);
        if (!done) printf("FAIL: %s\n", err.c_str());
        Check(done && made.triangles == uint32_t(mixed.indices.size() / 3), "blended layers split alike on card and processor");
        Check(InteropSetMesh(40, raised.data(), uint32_t(raised.size() / 8), mixed.indices.data(), uint32_t(mixed.indices.size()), err), "the blended mesh uploads");
        std::vector<Px> byProcessor, byCard;
        draw(40, byProcessor);
        draw(41, byCard);
        int differ = 0, changed = 0;
        for (size_t i = 0; i < byProcessor.size(); ++i) {
            if (abs(int(byProcessor[i].c[0]) - byCard[i].c[0]) > 6) ++differ;
            if (abs(int(byProcessor[i].c[0]) - processor[i].c[0]) > 6) ++changed;
        }
        printf("displaced      blended layers: %u triangles, %d samples differ between card and processor, %d from the unblended square\n", made.triangles, differ, changed);
        Check(differ < int(byProcessor.size()) / 20, "blended layers look alike on card and processor");
        Check(changed > int(byProcessor.size()) / 10, "and not like one layer alone");
    }

    ok =InteropDisplaceMesh(41, base.data(), 4, indices.data(), 6, weld.data(), 4, ranges, view, 2000, 8, card, err);
    Check(ok && card.triangles > 100 && card.triangles <= 2000 + 2000 / 8, "the budget holds it back");
    // two squares sharing a side, with other UVs, another strength and normals that lean apart there: no gap may open
    {
        const float lean = 0.5f, up = 0.8660254f;
        const std::vector<float> two = {
            -0.9f, -0.9f, 0, -lean, 0, up, 0.00f, 0,   0.0f, -0.9f, 0, -lean, 0, up, 0.45f, 0,   0.0f, 0.9f, 0, -lean, 0, up, 0.45f, 1,   -0.9f, 0.9f, 0, -lean, 0, up, 0.00f, 1,
             0.0f, -0.9f, 0,  lean, 0, up, 0.17f, 0.3f,  0.9f, -0.9f, 0,  lean, 0, up, 0.62f, 0.3f,  0.9f, 0.9f, 0,  lean, 0, up, 0.62f, 1.3f,  0.0f, 0.9f, 0,  lean, 0, up, 0.17f, 1.3f};
        const std::vector<uint32_t> quads = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        const std::vector<uint32_t> welded = {0, 1, 2, 3, 1, 4, 5, 2}, apart = {0, 1, 2, 3, 4, 5, 6, 7};
        std::vector<DisplaceRange> both(2);
        both[0] = ranges[0];
        both[1] = ranges[0];
        both[1].first = 6; both[1].how.scale = 0.5f;
        auto holes = [&](const std::vector<uint32_t>& points, uint32_t count) {
            GpuDisplaced made;
            const bool done = InteropDisplaceMesh(42, two.data(), 8, quads.data(), 12, points.data(), count, both, view, 1000000, 8, made, err);
            if (!done) printf("FAIL: %s\n", err.c_str());
            Check(done, "two materials displace");
            std::vector<Px> unused;
            draw(42, unused);
            int open = 0;
            for (int y = 60; y < h - 60; ++y)
                for (int x = w / 2 - 70; x < w / 2 + 70; ++x)
                    if (Near(Read(x, y), 51, 77, 102)) ++open;
            return open;
        };
        const int torn = holes(apart, 8), closed = holes(welded, 6);
        printf("displaced      along a seam: %d pixels show through unwelded, %d welded\n", torn, closed);
        Check(torn > 200, "unwelded squares come apart (so the check can see it)");
        Check(closed == 0, "welded ones stay closed across UVs, materials and a hard edge");
        InteropRemoveMesh(42);
    }
    // and the mesh can be given by the processor again afterwards
    Check(InteropSetMesh(41, base.data(), 4, indices.data(), 6, err), "the same mesh uploads again");
    InteropRemoveMesh(40);
    InteropRemoveMesh(41);
}

// Volumes: a box with a density grid in front of a surface darkens it, an emitting one adds light, and outside the box nothing changes.
static void VolumeChecks(unsigned fbo, BindFn bindF) {
    const int w = 320, h = 180;
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h;
    std::string err;
    const float quad[32] = {-1, -1, 0.8f, 0, 0, 1, 0, 0,  1, -1, 0.8f, 0, 0, 1, 1, 0,  1, 1, 0.8f, 0, 0, 1, 1, 1,  -1, 1, 0.8f, 0, 0, 1, 0, 1};
    const uint32_t two[6] = {0, 1, 2, 0, 2, 3};
    Check(InteropSetMesh(96, quad, 4, two, 6, err), "volume backdrop uploads");
    DrawItem d = Item(96, 200, 200, 200);
    d.color[3] = 0.0f;
    auto draw = [&]() {
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, {d}, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "a volume frame renders");
    };
    auto at = [&](float x) { return Read(int((x * 0.5f + 0.5f) * w), h / 2); };
    VolumeItem v{};
    Identity(v.model);
    for (int k = 0; k < 3; ++k) { v.low[k] = -0.5f; v.high[k] = 0.5f; v.colour[k] = 1.0f; }
    v.density = 3.0f; v.grid = 0;
    InteropSetVolumes({v});
    draw();
    const Px inside = at(0.0f), outside = at(0.8f);
    printf("volume         inside %d %d %d, outside %d %d %d\n", inside.c[0], inside.c[1], inside.c[2], outside.c[0], outside.c[1], outside.c[2]);
    Check(outside.c[0] > 190 && inside.c[0] < 90 && inside.c[0] < outside.c[0] / 2, "a dense volume darkens what is behind it");
    // a grid: nothing on the left half of the box, density on the right
    const float cells[2] = {0.0f, 1.0f};
    Check(InteropSetVolumeGrid(7, 2, 1, 1, cells, err), "a density grid uploads");
    v.grid = 7;
    InteropSetVolumes({v});
    draw();
    const Px empty = at(-0.25f), full = at(0.25f);
    printf("volume grid    empty half %d, dense half %d\n", empty.c[0], full.c[0]);
    Check(empty.c[0] > 180 && full.c[0] < empty.c[0] - 60, "the grid says where the medium is");
    // glowing, thin
    v.grid = 0; v.density = 1.0f; v.emission[0] = 1.0f; v.emissionStrength = 2.0f; v.colour[0] = v.colour[1] = v.colour[2] = 0.0f;
    InteropSetVolumes({v});
    draw();
    const Px glow = at(0.0f);
    printf("volume glow    %d %d %d\n", glow.c[0], glow.c[1], glow.c[2]);
    Check(glow.c[0] > glow.c[1] + 40, "an emitting volume adds its colour");
    // wired colours: an emission grid red on the left, green on the right replaces the volume's emission
    const float even[2] = {1.0f, 1.0f}, glowCells[6] = {2, 0, 0,  0, 2, 0};
    Check(InteropSetVolumeGrid(8, 2, 1, 1, even, err, nullptr, glowCells), "a density grid with an emission grid uploads");
    v.grid = 8; v.density = 1.0f; v.emission[0] = v.emission[1] = v.emission[2] = 0.0f; v.emissionStrength = 0.0f;
    InteropSetVolumes({v});
    draw();
    const Px gl = at(-0.25f), gr = at(0.25f);
    printf("volume colours emission left %d %d, right %d %d\n", gl.c[0], gl.c[1], gr.c[0], gr.c[1]);
    Check(gl.c[0] > gl.c[1] + 40 && gr.c[1] > gr.c[0] + 40, "an emission grid colours the glow cell by cell");
    // a scattering colour grid: black on the left (nothing scatters), white on the right, lit by the ambient light
    const float tint[6] = {0, 0, 0,  1, 1, 1};
    Check(InteropSetVolumeGrid(9, 2, 1, 1, even, err, tint, nullptr), "a density grid with a colour grid uploads");
    v.grid = 9; v.density = 0.3f; v.colour[0] = v.colour[1] = v.colour[2] = 1.0f;
    InteropSetVolumes({v});
    draw();
    const Px tl = at(-0.25f), tr = at(0.25f);
    printf("volume colours scatter left %d, right %d\n", tl.c[0], tr.c[0]);
    Check(tr.c[0] > tl.c[0] + 5, "a colour grid sets what scatters, cell by cell");
    // absorption colour: a medium that only absorbs, red passing, tints what is behind it red
    v.grid = 0; v.density = 1.5f; v.colour[0] = v.colour[1] = v.colour[2] = 0.0f; v.absorptionColour[0] = 1.0f;
    InteropSetVolumes({v});
    draw();
    const Px absorbed = at(0.0f);
    printf("volume absorb  %d %d %d\n", absorbed.c[0], absorbed.c[1], absorbed.c[2]);
    Check(absorbed.c[0] > absorbed.c[1] + 60 && absorbed.c[0] > 120, "an absorption colour tints what is behind");
    // blackbody light adds its colour
    v.absorptionColour[0] = 0.0f; v.density = 1.0f; v.blackbody[0] = 2.0f;
    InteropSetVolumes({v});
    draw();
    const Px bb = at(0.0f);
    Check(bb.c[0] > bb.c[1] + 40, "blackbody light is added");
    v.blackbody[0] = 0.0f;
    InteropRemoveVolumeGrid(8); InteropRemoveVolumeGrid(9);
    InteropSetVolumes({});
    draw();
    Check(at(0.0f).c[0] > 190, "without volumes the surface is as it was");
    InteropRemoveVolumeGrid(7);
}

// Vertex colours multiply the surface colour; taking them away (or a mesh without any) leaves it as it was.
static void VertexColourChecks(unsigned fbo, BindFn bindF) {
    const int w = 320, h = 180;
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h;
    std::string err;
    const float quad[32] = {-1, -1, 0, 0, 0, 1, 0, 0,  1, -1, 0, 0, 0, 1, 1, 0,  1, 1, 0, 0, 0, 1, 1, 1,  -1, 1, 0, 0, 0, 1, 0, 1};
    const uint32_t two[6] = {0, 1, 2, 0, 2, 3};
    Check(InteropSetMesh(95, quad, 4, two, 6, err), "vertex colour quad uploads");
    DrawItem d = Item(95, 255, 255, 255);
    d.color[3] = 0.0f;   // constant: the colour as it is
    auto draw = [&]() {
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, {d}, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "a vertex colour frame renders");
    };
    auto at = [&](float x) { return Read(int((x * 0.5f + 0.5f) * w), h / 2); };
    draw();
    Check(at(-0.8f).c[0] > 240 && at(-0.8f).c[1] > 240 && at(0.8f).c[2] > 240, "a mesh without colours stays white");
    const uint8_t rgba[16] = {255, 0, 0, 255,  0, 255, 0, 255,  0, 255, 0, 255,  255, 0, 0, 255};   // red on the left, green on the right
    Check(InteropSetMeshColours(95, rgba, 4, err), "the colours upload");
    draw();
    Check(at(-0.9f).c[0] > 200 && at(-0.9f).c[1] < 60 && at(0.9f).c[1] > 200 && at(0.9f).c[0] < 60, "the vertex colours show");
    printf("vertex colours left %d %d %d, right %d %d %d\n", at(-0.9f).c[0], at(-0.9f).c[1], at(-0.9f).c[2], at(0.9f).c[0], at(0.9f).c[1], at(0.9f).c[2]);
    Check(InteropSetMesh(95, quad, 4, nullptr, 0, err), "the points move");
    draw();
    Check(at(-0.9f).c[0] > 200 && at(-0.9f).c[1] < 60, "the colours stay when the points move");
    Check(InteropSetMeshColours(95, nullptr, 0, err), "the colours go");
    draw();
    Check(at(-0.9f).c[1] > 240 && at(0.9f).c[0] > 240, "the surface is white again");
}

// ICE instances drawn as one instanced item (DrawItem::instances): the same picture as each instance drawn as an item of its own,
// in the passes that draw meshes, and with motion blur from each instance's later place.
static void InstanceChecks(unsigned fbo, BindFn bindF) {
    const int w = 640, h = 360;
    std::string err;
    auto at = [&](float x, float y) { return Read(int((x * 0.5f + 0.5f) * w), int((y * 0.5f + 0.5f) * h)); };
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h;
    f.projection[10] = -0.1f;   // orthographic, looking along -z
    f.shadowStrength = 1.0f; f.shadowSoftness = 1.0f;
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.6f, 0, -0.8f}, 0}};
    auto draw = [&](const std::vector<DrawItem>& items) {
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, items, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "an instancing frame renders");
    };
    auto quad = [&](uint32_t id, const float c[4][3]) {
        float v[32] = {};
        for (int i = 0; i < 4; ++i) { for (int k = 0; k < 3; ++k) v[i * 8 + k] = c[i][k]; v[i * 8 + 5] = 1.0f; }
        const uint32_t two[6] = {0, 1, 2, 0, 2, 3};
        Check(InteropSetMesh(id, v, 4, two, 6, err), "instancing quad uploads");
    };
    const float floor_[4][3] = {{-0.9f, -0.9f, 0}, {0.9f, -0.9f, 0}, {0.9f, 0.9f, 0}, {-0.9f, 0.9f, 0}};
    const float small_[4][3] = {{-0.1f, -0.1f, 0}, {0.1f, -0.1f, 0}, {0.1f, 0.1f, 0}, {-0.1f, 0.1f, 0}};
    quad(70, floor_); quad(71, small_);
    auto mul = [](const float* a, const float* b, float* c) {
        for (int col = 0; col < 4; ++col) for (int r = 0; r < 4; ++r) {
            float v = 0.0f;
            for (int k = 0; k < 4; ++k) v += a[k * 4 + r] * b[col * 4 + k];
            c[col * 4 + r] = v;
        }
    };
    // three places in a row over the floor, each stretched along x and turned 30 degrees about y (their normals turn too), and
    // a little later each a quarter further along x
    const int n = 3;
    float places[n * 16], later[n * 16];
    for (int k = 0; k < n; ++k) {
        float* p = &places[k * 16];
        Identity(p);
        p[0] = 1.5f * 0.8660254f; p[2] = -1.5f * 0.5f; p[8] = 0.5f; p[10] = 0.8660254f;
        p[12] = -0.5f + 0.5f * float(k); p[13] = 0.1f; p[14] = 0.5f;
        std::memcpy(&later[k * 16], p, sizeof(float) * 16);
        later[k * 16 + 12] += 0.25f;
    }
    float model[16]; Identity(model); model[0] = 1.1f; model[13] = -0.1f;   // the cloud: stretched and moved too
    const DrawItem ground = Item(70, 200, 200, 200);
    DrawItem one = Item(71, 200, 60, 60);
    std::memcpy(one.model, model, sizeof model);
    std::vector<DrawItem> separate{ground};
    for (int k = 0; k < n; ++k) { DrawItem d = one; mul(model, &places[k * 16], d.model); separate.push_back(d); }
    DrawItem group = one; group.instances = 7;
    InteropSetInstances(7, places, nullptr, n);
    const std::vector<DrawItem> together{ground, group};
    auto picture = [&]() {
        std::vector<Px> grid;
        for (int y = 0; y < 18; ++y) for (int x = 0; x < 32; ++x) grid.push_back(Read((x * 2 + 1) * w / 64, (y * 2 + 1) * h / 36));
        return grid;
    };
    // drawn twice each, for what carries on from frame to frame (temporal anti-aliasing); points on an edge may differ a little
    auto alike = [&](const char* what) {
        draw(separate); draw(separate);
        const std::vector<Px> a = picture();
        draw(together); draw(together);
        const std::vector<Px> b = picture();
        int off = 0;
        long sum = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            int most = 0;
            for (int c = 0; c < 3; ++c) { const int d = abs(int(a[i].c[c]) - int(b[i].c[c])); most = (std::max)(most, d); sum += d; }
            if (most > 6) ++off;
        }
        Check(off <= 3, what);
        if (off > 3) printf("  %d of %d points differ (%.2f on average)\n", off, int(a.size()), double(sum) / double(a.size() * 3));
    };
    draw({ground});
    const Px bare = at(0.0f, 0.0f);
    draw(together);
    for (float x : {-0.55f, 0.0f, 0.55f}) Check(at(x, 0.0f).c[0] > at(x, 0.0f).c[1] + 40, "each instance shows at its place");
    Check(Near(at(0.0f, 0.6f), bare.c[0], bare.c[1], bare.c[2]), "and nowhere else");
    alike("instances drawn as one item look as the items they stand for");
    f.shadowLights = 1; alike("and so do their shadows");
    f.occlusionRadius = 0.25f; f.occlusionStrength = 1.0f; f.occlusionOnDirect = 1.0f; f.occlusion = 1; alike("and their ambient occlusion");
    f.occlusion = 0; f.shadowLights = 0;
    f.temporalAA = 1; alike("with temporal anti-aliasing (its unshifted depth too)");
    f.temporalAA = 0;
    {   // motion blur: each instance from its place to its later one, in a perspective view (an orthographic one has no motion blur)
        const ViewFrame orthographic = f;
        std::memset(f.projection, 0, sizeof f.projection);
        f.projection[0] = f.projection[5] = 1.0f; f.projection[10] = -1.002f; f.projection[11] = -1.0f; f.projection[14] = -0.2002f;
        f.view[14] = -2.0f;
        // the middle instance covers x -0.095 .. 0.095 on screen, and 0.088 .. 0.278 later: 0.15 is passed over, a red streak on grey
        draw(together);
        const Px before = at(0.15f, 0.0f);
        f.motionBlur = 2.0f; f.motionLongest = 400.0f; f.motionSamples = 24; f.motionPosition = 1.0f;
        std::memcpy(f.viewLater, f.view, sizeof f.viewLater);
        InteropSetInstances(7, places, later, n);
        for (int k = 0; k < n; ++k) { DrawItem& d = separate[1 + k]; d.moving = true; mul(model, &later[k * 16], d.modelLater); }
        draw(together);
        const Px streak = at(0.15f, 0.0f);
        Check(int(streak.c[0]) - int(streak.c[1]) > int(before.c[0]) - int(before.c[1]) + 25, "instances that move streak along their movement");
        alike("as the items they stand for do");
        f.motionBlur = 0.0f;
        for (int k = 0; k < n; ++k) separate[1 + k].moving = false;
        InteropSetInstances(7, places, nullptr, n);
        f = orthographic;
    }
    if (InteropHasRayTracing()) {   // bounce light: the instances are in the ray tracing scene one by one
        f.bounceRays = 8; f.bounceStrength = 1.0f;
        alike("ray traced bounce light finds the instances");
        f.bounceRays = 0;
    }
    {   // other places: drawn there now
        float up[n * 16];
        std::memcpy(up, places, sizeof up);
        for (int k = 0; k < n; ++k) up[k * 16 + 13] += 0.4f;
        InteropSetInstances(7, up, nullptr, n);
        draw(together);
        Check(at(0.0f, 0.4f).c[0] > at(0.0f, 0.4f).c[1] + 40 && Near(at(0.0f, 0.0f), bare.c[0], bare.c[1], bare.c[2]), "instances follow their new places");
    }
    group.instances = 8;   // not given
    draw({ground, group});
    Check(Near(at(0.0f, 0.4f), bare.c[0], bare.c[1], bare.c[2]), "an item with unknown instances is not drawn");
    InteropSetInstances(7, places, nullptr, 0);
    draw(together);
    Check(Near(at(0.0f, 0.0f), bare.c[0], bare.c[1], bare.c[2]), "nor one with none");
    InteropSetInstances(7, places, nullptr, n);
    InteropRemoveInstances(7);
    draw(together);
    Check(Near(at(0.0f, 0.0f), bare.c[0], bare.c[1], bare.c[2]), "nor one whose instances were taken away");
    InteropClearMeshes();
    printf("instancing checks done\n");
}

// The colour precision of the picture handed to OpenGL: a dark ramp across the view, read back from an 8-bit framebuffer. Rounded to 8 bits
// as before it is a staircase (a change of value at each band); dithered, or finer and dithered on the OpenGL side, it changes at many
// pixels and averages to the same ramp.
static void PrecisionChecks(unsigned fbo, BindFn bindF) {
    const int w = 640, h = 64;
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h;
    std::string err;
    const float quad[32] = {-1, -1, 0, 0, 0, 1, 0, 0,  1, -1, 0, 0, 0, 1, 1, 0,  1, 1, 0, 0, 0, 1, 1, 1,  -1, 1, 0, 0, 0, 1, 0, 1};
    const uint32_t two[6] = {0, 1, 2, 0, 2, 3};
    const uint8_t rgba[16] = {8, 8, 8, 255,  40, 40, 40, 255,  40, 40, 40, 255,  8, 8, 8, 255};   // dark on the left, less dark on the right
    Check(InteropSetMesh(96, quad, 4, two, 6, err) && InteropSetMeshColours(96, rgba, 4, err), "the ramp uploads");
    DrawItem d = Item(96, 255, 255, 255);
    d.color[3] = 0.0f;   // constant: the colour as it is
    auto ramp = [&](int precision, int& changes, double& mean) {
        f.colourPrecision = precision;
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, {d}, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "a ramp frame renders");
        std::vector<unsigned char> row(size_t(w) * 4);
        glReadPixels(0, h / 2, w, 1, GL_RGBA, GL_UNSIGNED_BYTE, row.data());
        changes = 0; mean = 0.0;
        for (int x = 0; x < w; ++x) { mean += row[size_t(x) * 4]; if (x && row[size_t(x) * 4] != row[size_t(x - 1) * 4]) ++changes; }
        mean /= w;
        printf("colour precision %d: %d changes of value along the ramp, average %.2f; %s\n", precision, changes, mean, InteropColourNote().c_str());
    };
    int stairs = 0;
    double plain = 0.0;
    ramp(0, stairs, plain);
    Check(InteropColourNote().find("8-bit") == 0, "8 bits as before when asked for");
    for (int precision : {2, 3, 4, 1}) {
        int changes = 0;
        double mean = 0.0;
        ramp(precision, changes, mean);
        Check(changes > 4 * stairs, "a dithered or finer picture has no bands");
        Check(std::fabs(mean - plain) < 0.75, "and averages to the same ramp");
    }
    Check(InteropColourNote().find("automatic") != std::string::npos, "the automatic choice says so");
    InteropRemoveMesh(96);
}

// Two layers of pictures blended by a mask, and their tiling.
static void LayerChecks(unsigned fbo, BindFn bindF) {
    const int w = 640, h = 360;
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h;
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0}};
    std::string err;
    const float quad[32] = {-1, -1, 0, 0, 0, 1, 0, 0,  1, -1, 0, 0, 0, 1, 1, 0,  1, 1, 0, 0, 0, 1, 1, 1,  -1, 1, 0, 0, 0, 1, 0, 1};
    const uint32_t two[6] = {0, 1, 2, 0, 2, 3};
    auto solid = [&](uint32_t id, int r, int g, int b) {
        std::vector<uint8_t> p(8 * 8 * 4);
        for (size_t i = 0; i < p.size(); i += 4) { p[i] = uint8_t(r); p[i + 1] = uint8_t(g); p[i + 2] = uint8_t(b); p[i + 3] = 255; }
        return InteropSetTexture(id, p.data(), 8, 8, err);
    };
    std::vector<uint8_t> halves(64 * 64 * 4, 255), stripes(64 * 64 * 4, 255);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x)
            for (int k = 0; k < 3; ++k) {
                halves[(size_t(y) * 64 + x) * 4 + k] = x < 32 ? 0 : 255;
                stripes[(size_t(y) * 64 + x) * 4 + k] = x < 32 ? 220 : 0;
            }
    Check(InteropSetMesh(50, quad, 4, two, 6, err) && solid(60, 220, 0, 0) && solid(61, 0, 220, 0) &&
          InteropSetTexture(62, halves.data(), 64, 64, err) && InteropSetTexture(63, stripes.data(), 64, 64, err), "layer pictures upload");
    DrawItem d = Item(50, 255, 255, 255);
    d.pbr = 1; d.roughness = 1.0f; d.ior = 1.45f; d.texture = 60;
    auto draw = [&]() {
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, {d}, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "a layered frame renders");
    };
    auto at = [&](float x) { return Read(int((x * 0.5f + 0.5f) * w), h / 2); };
    d.textureB = 61; d.mask = 62;
    draw();
    Px left = at(-0.5f), right = at(0.5f);
    printf("layers         left %d %d %d, right %d %d %d\n", left.c[0], left.c[1], left.c[2], right.c[0], right.c[1], right.c[2]);
    Check(left.c[0] > left.c[1] + 60 && right.c[1] > right.c[0] + 60, "the lower layer where the mask is black, the upper where white");
    d.tileMask[0] = 2.0f;   // the mask twice across: black, white, black, white
    draw();
    Check(at(-0.75f).c[0] > at(-0.75f).c[1] && at(-0.25f).c[1] > at(-0.25f).c[0] && at(0.25f).c[0] > at(0.25f).c[1] && at(0.75f).c[1] > at(0.75f).c[0], "a tiled mask repeats");
    d.tileMask[0] = 1.0f; d.textureB = 0; d.mask = 0; d.texture = 63;
    draw();
    const int once = at(0.25f).c[0];
    d.tile[0] = 2.0f;
    draw();
    Check(once < at(0.25f).c[0] - 60, "a tiled picture repeats");
    InteropRemoveMesh(50);
    InteropClearTextures();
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
        f.lights = {SceneLight{type, {0.5f, 0.5f, 0.5f}, {px, py, pz}, {dx, dy, dz}, cone}};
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
    f.view[14] = 0.0f; f.lights.clear();
    // normal maps: a quad facing the camera with UVs along x and y, one-pixel maps tilting the normal
    const float mappedQuad[32] = {-1, -1, 0, 0, 0, 1, 0, 0,  1, -1, 0, 0, 0, 1, 1, 0,  1, 1, 0, 0, 0, 1, 1, 1,  -1, 1, 0, 0, 0, 1, 0, 1};
    float mirrored[32]; std::memcpy(mirrored, mappedQuad, sizeof mirrored); for (int i = 0; i < 4; ++i) mirrored[i * 8 + 6] = 1.0f - mirrored[i * 8 + 6];
    const uint8_t tiltU[4] = {238, 128, 191, 255}, tiltV[4] = {128, 238, 191, 255};   // about 60 degrees towards +u, +v
    Check(InteropSetMesh(31, mappedQuad, 4, two, 6, err) && InteropSetMesh(32, mirrored, 4, two, 6, err), "normal-mapped quads upload");
    Check(InteropSetTexture(8, tiltU, 1, 1, err) && InteropSetTexture(9, tiltV, 1, 1, err), "normal maps upload");
    auto bump = [&](uint32_t mesh, uint32_t map, float dx, float dy, float dz, int invert) {
        f.invertNormalY = invert;
        f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {dx, dy, dz}, 0}};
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
    f.lights.clear(); f.invertNormalY = 0;
    InteropClearTextures();
    // highlights, on the same kind of quad facing the camera
    Check(InteropSetMesh(33, mappedQuad, 4, two, 6, err), "specular quad uploads");
    const uint8_t black[4] = {0, 0, 0, 255}, grey[4] = {128, 128, 128, 255};
    Check(InteropSetTexture(10, black, 1, 1, err) && InteropSetTexture(11, grey, 1, 1, err), "specular maps upload");
    auto shine = [&](float dx, float dz, float exponent, uint32_t map) {
        f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {dx, 0, dz}, 0}};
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
    f.lights.clear();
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
    EnvironmentData one;
    const float colour[3] = {0.5f, 0.25f, 0.125f};
    ConstantEnvironment(colour, one);
    bool same = one.specular.size() == data.specular.size();
    for (size_t i = 0; same && i < one.specular.size(); ++i) same = one.specular[i].width == data.specular[i].width && one.specular[i].height == data.specular[i].height;
    for (int i = 0; i < 9; ++i) for (int k = 0; k < 3; ++k) same = same && fabsf(one.diffuse[i][k] - data.diffuse[i][k]) < 0.02f;
    Check(same, "a one colour sky matches the prepared even sky");
    // a sky above, dark below
    for (int y = 16; y < 32; ++y) for (int x = 0; x < 64; ++x) for (int k = 0; k < 3; ++k) flat.rgb[(y * 64 + x) * 3 + k] = 0.0f;
    EnvironmentData half;
    PrepareEnvironment(flat, half);
    auto up = [&](float sign) { return half.diffuse[0][0] * 0.282095f + sign * half.diffuse[1][0] * 0.488603f; };
    Check(up(1.0f) > 0.4f && up(-1.0f) < 0.1f, "surfaces facing the bright sky get its light");
    EnvironmentLevel values{1, 1, {0.02f, 0.5f, 2.0f}};
    AsSrgbPicture(values);
    Check(fabsf(values.rgb[0] - 0.001548f) < 1e-5f && fabsf(values.rgb[1] - 0.21404f) < 1e-4f && fabsf(values.rgb[2] - 4.9538f) < 1e-3f, "a sky read as sRGB, above 1 too");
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
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0}};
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
    // glTF 2.0 inputs
    {
        red.metallic = 0.0f; red.metallicMap = 0;
        DrawItem glow = Item(40, 0, 0, 0); glow.pbr = 1; glow.roughness = 1.0f; glow.specularBias = -1.0f; glow.emission[0] = glow.emission[1] = glow.emission[2] = 1.0f;
        f.lights.clear();
        const Px lit = draw(glow);
        glow.emissiveMap = 12;   // black
        const Px dark = draw(glow);
        glow.emissiveMap = 13;   // grey: a factor of a half
        const Px half = draw(glow);
        Check(lit.c[0] > half.c[0] + 20 && half.c[0] > dark.c[0] + 5, "an emissive map multiplies the emission");
        f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0}};
        const uint8_t packedPix[4] = {255, 0, 0, 255};   // occlusion 1, roughness (green) 0, metallic (blue) 0
        const uint8_t roughPix[4] = {0, 255, 0, 255};    // red 0, roughness (green) 1
        Check(InteropSetTexture(16, packedPix, 1, 1, err) && InteropSetTexture(17, roughPix, 1, 1, err), "packed maps upload");
        DrawItem pk = Item(40, 255, 255, 255); pk.pbr = 1; pk.roughness = 1.0f; pk.metallic = 0.0f;
        pk.roughnessMap = 16; pk.metallicMap = 16; pk.aoMap = 16;
        const Px byRed = draw(pk);          // roughness read from red = 1: matt
        pk.packedMaps = 6;
        const Px byGreen = draw(pk);        // roughness from green = 0 (clamped smooth): a brighter highlight
        Check(byGreen.c[0] > byRed.c[0], "a packed map's roughness is read from the green channel");
        pk.roughnessMap = 17;
        const Px rough = draw(pk);
        Check(rough.c[0] < byGreen.c[0], "a packed map with green 1 is matt");
        DrawItem occ = Item(40, 255, 255, 255); occ.pbr = 1; occ.roughness = 1.0f; occ.aoMap = 12;   // black occlusion map
        f.lights.clear();
        const Px full = draw(occ);
        occ.aoStrength = 0.0f;
        const Px none = draw(occ);
        Check(none.c[0] > full.c[0], "occlusion strength 0 ignores the occlusion map");
        f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0}};
    }
    // layers on the base: clearcoat, sheen, anisotropy
    {
        f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0}};
        DrawItem paintItem = Item(40, 200, 30, 30); paintItem.pbr = 1; paintItem.roughness = 0.8f; paintItem.specularBias = -1.0f;
        const Px bare = draw(paintItem);
        paintItem.coat = 1.0f; paintItem.coatRoughness = 0.1f;
        const Px coated = draw(paintItem);
        printf("coat: bare %d,%d,%d coated %d,%d,%d\n", bare.c[0], bare.c[1], bare.c[2], coated.c[0], coated.c[1], coated.c[2]);
        Check(coated.c[1] > bare.c[1] + 8, "a clearcoat adds a white highlight over rough paint");
        paintItem.coatTint[0] = paintItem.coatTint[1] = paintItem.coatTint[2] = 0.0f; paintItem.coatRoughness = 1.0f;
        const Px dark = draw(paintItem);
        Check(dark.c[0] < bare.c[0] - 20, "a dark coat tint darkens what is under it");
        paintItem.coatTint[0] = paintItem.coatTint[1] = paintItem.coatTint[2] = 1.0f; paintItem.coat = 0.0f;
        // sheen: light skimming the surface
        f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.95f, 0, -0.31f}, 0};
        DrawItem cloth = Item(40, 40, 40, 40); cloth.pbr = 1; cloth.roughness = 1.0f; cloth.specularBias = -1.0f;
        const Px plain = draw(cloth);
        cloth.sheen = 1.0f; cloth.sheenRoughness = 0.4f;
        const Px sheeny = draw(cloth);
        printf("sheen: plain %d sheen %d\n", plain.c[0], sheeny.c[0]);
        Check(sheeny.c[0] > plain.c[0] + 4, "sheen glows where light skims the surface");
        // anisotropy: the highlight of a point light stretches along u (the x axis of the quad), or v when turned a quarter
        f.lights[0] = SceneLight{0, {0.5f, 0.5f, 0.5f}, {0.5f, 0.0f, 1.5f}, {0, 0, -1}, 0};
        DrawItem brushed = Item(40, 220, 220, 220); brushed.pbr = 1; brushed.roughness = 0.35f; brushed.metallic = 1.0f;
        const Px round = draw(brushed);
        brushed.anisotropy = 0.9f;
        const Px alongU = draw(brushed);
        brushed.anisotropyRotation = 0.25f;
        const Px alongV = draw(brushed);
        printf("anisotropy: round %d along u %d along v %d\n", round.c[0], alongU.c[0], alongV.c[0]);
        Check(abs(alongU.c[0] - round.c[0]) > 2 && abs(alongU.c[0] - alongV.c[0]) > 2, "anisotropy reshapes the highlight, and turning it moves the stretch");
        f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0};
    }
    // alpha: blend (over what is behind) and mask (cut out)
    {
        f.lights.clear();
        auto two_ = [&](const DrawItem& a, const DrawItem& b) {
            bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
            glDisable(GL_BLEND); glDepthMask(GL_TRUE);
            glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            const bool ok = InteropRender(f, {a, b}, err);
            if (!ok) printf("FAIL: %s\n", err.c_str());
            Check(ok, "alpha frame renders");
            return at(-0.5f, -0.5f);
        };
        DrawItem back = Item(40, 255, 0, 0); back.pbr = 1; back.roughness = 1.0f; back.specularBias = -1.0f; back.model[14] = 0.5f;
        DrawItem front = Item(40, 255, 255, 255); front.pbr = 1; front.roughness = 1.0f; front.specularBias = -1.0f; front.model[14] = -0.3f;
        const Px behindOnly = draw(back), frontOnly = draw(front);
        front.alphaMode = 2;
        front.alpha = 0.0f;
        const Px clear0 = two_(back, front);
        front.alpha = 1.0f;
        const Px solid = two_(back, front);
        front.alpha = 0.5f;
        const Px half = two_(back, front);
        printf("alpha blend: behind %d,%d,%d front %d,%d,%d | a0 %d,%d,%d a1 %d,%d,%d a.5 %d,%d,%d\n", behindOnly.c[0], behindOnly.c[1], behindOnly.c[2], frontOnly.c[0], frontOnly.c[1], frontOnly.c[2],
               clear0.c[0], clear0.c[1], clear0.c[2], solid.c[0], solid.c[1], solid.c[2], half.c[0], half.c[1], half.c[2]);
        Check(abs(clear0.c[1] - behindOnly.c[1]) <= 6, "alpha 0 blends to what is behind");
        Check(abs(solid.c[1] - frontOnly.c[1]) <= 10, "alpha 1 shows the surface itself");
        Check(half.c[1] > behindOnly.c[1] + 20 && half.c[1] < frontOnly.c[1] - 20, "alpha 0.5 is a mix of the two");
        {   // a clear surface in front pushes the others down a layer: the picture must not change
            DrawItem dim = front; dim.alpha = 0.5f; dim.emission[0] = dim.emission[1] = dim.emission[2] = 0.15f;
            DrawItem clear = front; clear.alpha = 0.0f; clear.model[14] = -0.5f;
            const Px one = two_(back, dim);
            bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
            glDisable(GL_BLEND); glDepthMask(GL_TRUE);
            glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            Check(InteropRender(f, {back, dim, clear}, err), "layered alpha frame renders");
            const Px under = at(-0.5f, -0.5f);
            printf("alpha layers: nearest %d,%d,%d, under a clear one %d,%d,%d\n", one.c[0], one.c[1], one.c[2], under.c[0], under.c[1], under.c[2]);
            Check(abs(one.c[0] - under.c[0]) <= 3 && abs(one.c[1] - under.c[1]) <= 3 && abs(one.c[2] - under.c[2]) <= 3, "a layer looks the same nearest and behind a clear surface");
        }
        // mask: the albedo picture's alpha under the cutoff cuts the surface out, in the colour pass and the depth pass
        const uint8_t hole[4] = {255, 255, 255, 0}, solidPix[4] = {255, 255, 255, 255};
        Check(InteropSetTexture(18, hole, 1, 1, err) && InteropSetTexture(19, solidPix, 1, 1, err), "alpha pictures upload");
        front.alphaMode = 1; front.alpha = 1.0f; front.alphaCutoff = 0.5f; front.texture = 18;
        const Px cut = two_(back, front);
        front.texture = 19;
        const Px kept = two_(back, front);
        Check(abs(cut.c[1] - behindOnly.c[1]) <= 6, "a masked surface with alpha 0 shows what is behind");
        Check(abs(kept.c[1] - frontOnly.c[1]) <= 6, "a masked surface with alpha 1 stays");
        // the alpha from a picture of its own: its alpha channel, or its grey
        const uint8_t darkOpaque[4] = {0, 0, 0, 255};
        Check(InteropSetTexture(20, darkOpaque, 1, 1, err), "alpha grey picture uploads");
        front.alphaMode = 2; front.texture = 0; front.alphaMap = 18;   // alpha 0
        const Px ownHole = two_(back, front);
        front.alphaMap = 19;   // alpha 1
        const Px ownSolid = two_(back, front);
        front.alphaMap = 20; front.alphaGrey = true;   // black: transparent by its grey
        const Px grey = two_(back, front);
        front.alphaMap = 19;   // white: opaque by its grey
        const Px greyWhite = two_(back, front);
        Check(abs(ownHole.c[1] - behindOnly.c[1]) <= 6 && abs(ownSolid.c[1] - frontOnly.c[1]) <= 10, "blend reads the alpha channel of its own picture");
        Check(abs(grey.c[1] - behindOnly.c[1]) <= 6 && abs(greyWhite.c[1] - frontOnly.c[1]) <= 10, "blend can read the grey of its own picture");
        front.alphaMap = 18; front.alphaGrey = false; front.alphaMode = 1;
        Check(abs(two_(back, front).c[1] - behindOnly.c[1]) <= 6, "a mask reads the alpha of its own picture");
        f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0}};
    }

    f.lights.clear();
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
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0}};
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

// Shadows, ambient occlusion, reflections and the ground shadow.
static void EffectChecks(unsigned fbo, BindFn bindF) {
    const int w = 640, h = 360;
    std::string err;
    auto at = [&](float x, float y) { return Read(int((x * 0.5f + 0.5f) * w), int((y * 0.5f + 0.5f) * h)); };
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h;
    f.projection[10] = -0.1f;   // orthographic, looking along -z: larger z is nearer
    f.shadowStrength = 1.0f; f.shadowSoftness = 1.0f;
    auto draw = [&](const std::vector<DrawItem>& items) {
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, items, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "effect frame renders");
    };
    // a quad: four corners and one normal
    auto quad = [&](uint32_t id, const float c[4][3], float nx, float ny, float nz) {
        float v[32] = {};
        for (int i = 0; i < 4; ++i) { for (int k = 0; k < 3; ++k) v[i * 8 + k] = c[i][k]; v[i * 8 + 3] = nx; v[i * 8 + 4] = ny; v[i * 8 + 5] = nz; }
        const uint32_t two[6] = {0, 1, 2, 0, 2, 3};
        Check(InteropSetMesh(id, v, 4, two, 6, err), "effect quad uploads");
    };
    const float receiver[4][3] = {{-0.9f, -0.9f, 0}, {0.9f, -0.9f, 0}, {0.9f, 0.9f, 0}, {-0.9f, 0.9f, 0}};
    const float blocker[4][3] = {{-0.3f, -0.3f, 0.5f}, {0.3f, -0.3f, 0.5f}, {0.3f, 0.3f, 0.5f}, {-0.3f, 0.3f, 0.5f}};
    quad(50, receiver, 0, 0, 1); quad(51, blocker, 0, 0, 1);
    const std::vector<DrawItem> scene{Item(50, 200, 200, 200), Item(51, 200, 200, 200)};
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.6f, 0, -0.8f}, 0}};
    draw(scene);
    Check(Near(at(-0.5f, 0.0f), 110, 110, 110) && Near(at(0.6f, 0.0f), 110, 110, 110), "no shadows unless asked for");
    f.shadowLights = 1;
    draw(scene);
    Check(Near(at(-0.5f, 0.0f), 30, 30, 30), "an infinite light's shadow falls beside the blocker");
    Check(Near(at(0.6f, 0.0f), 110, 110, 110), "and leaves the rest lit, without acne");
    f.shadowStrength = 0.5f; draw(scene);
    Check(Near(at(-0.5f, 0.0f), 70, 70, 70), "shadow strength fades it");
    {   // contact shadows: a low step on the floor, lit low from the step's side, with the map's shadow washed away
        const float low[4][3] = {{0.0f, -0.9f, 0.06f}, {0.9f, -0.9f, 0.06f}, {0.9f, 0.9f, 0.06f}, {0.0f, 0.9f, 0.06f}};
        quad(58, low, 0, 0, 1);
        const SceneLight was = f.lights[0];
        f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.8f, 0, -0.6f}, 0};
        f.shadowStrength = 1.0f; f.shadowSoftness = 400.0f;
        const std::vector<DrawItem> stepped{Item(50, 200, 200, 200), Item(58, 200, 200, 200)};
        draw(stepped);
        const Px without = at(-0.04f, 0.0f), openWithout = at(-0.6f, 0.0f), topWithout = at(0.5f, 0.0f);
        f.contactShadows = 1; draw(stepped);
        Check(at(-0.04f, 0.0f).c[0] + 25 < without.c[0], "contact shadows darken the foot of a low step");
        Check(abs(int(at(-0.6f, 0.0f).c[0]) - int(openWithout.c[0])) <= 3 && abs(int(at(0.5f, 0.0f).c[0]) - int(topWithout.c[0])) <= 3, "and leave open surfaces alone");
        f.contactShadows = 0; f.shadowSoftness = 1.0f; f.lights[0] = was;
    }
    f.shadowStrength = 1.0f;
    auto shadowed = [&](const char* what) {
        draw(scene);
        const Px dark = at(-0.5f, 0.0f), bright = at(0.6f, 0.0f);
        Check(Near(dark, 30, 30, 30) && bright.c[0] > 70, what);
    };
    f.lights[0] = SceneLight{0, {0.5f, 0.5f, 0.5f}, {0.9f, 0, 1.5f}, {0, 0, -1}, 0};
    shadowed("a point light casts a shadow");
    f.lights[0] = SceneLight{2, {0.5f, 0.5f, 0.5f}, {0.9f, 0, 1.5f}, {-0.5145f, 0, -0.8575f}, 0.4f};
    shadowed("a spot light casts a shadow");
    {   // several point lights (their maps are an array of their own, made again as their number changes) beside a spot light
        const SceneLight right{0, {0.4f, 0.4f, 0.4f}, {0.9f, 0, 1.5f}, {0, 0, -1}, 0}, left{0, {0.4f, 0.4f, 0.4f}, {-0.9f, 0, 1.5f}, {0, 0, -1}, 0};
        const SceneLight above{2, {0.2f, 0.2f, 0.2f}, {0.0f, 0.9f, 1.5f}, {0.0f, -0.5145f, -0.8575f}, 0.4f};
        f.lights = {above, right, left};
        f.shadowLights = 0; draw(scene);
        const Px litRight = at(-0.5f, 0.0f), litLeft = at(0.5f, 0.0f), litOpen = at(0.75f, -0.75f);
        f.shadowLights = 3; draw(scene);
        Check(at(-0.5f, 0.0f).c[0] + 20 < litRight.c[0] && at(0.5f, 0.0f).c[0] + 20 < litLeft.c[0], "two point lights both cast shadows");
        Check(abs(int(at(0.75f, -0.75f).c[0]) - int(litOpen.c[0])) <= 3, "and leave the open floor lit");
        f.lights = {right}; f.shadowLights = 1;
        shadowed("one point light again casts its shadow");
    }
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.6f, 0, -0.8f}, 0}};
    DrawItem physical = Item(50, 255, 255, 255); physical.pbr = 1; physical.roughness = 1.0f;
    draw({physical, scene[1]});
    Check(at(-0.5f, 0.0f).c[0] + 40 < at(0.6f, 0.0f).c[0], "PBR materials receive shadows too");
    f.shadowLights = 0;

    // ambient occlusion: a step over the left half darkens the floor next to it
    const float step[4][3] = {{-0.9f, -0.9f, 0.2f}, {0.0f, -0.9f, 0.2f}, {0.0f, 0.9f, 0.2f}, {-0.9f, 0.9f, 0.2f}};
    quad(52, step, 0, 0, 1);
    const std::vector<DrawItem> corner{Item(50, 200, 200, 200), Item(52, 200, 200, 200)};
    f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, -1}, 0};
    f.occlusionRadius = 0.25f; f.occlusionStrength = 1.0f; f.occlusionOnDirect = 1.0f; f.occlusion = 1;
    draw(corner);
    const Px nearStep = at(0.04f, 0.0f), open = at(0.7f, 0.0f), top = at(-0.5f, 0.0f);
    Check(nearStep.c[0] + 10 < open.c[0], "ambient occlusion darkens the floor beside a step");
    Check(Near(open, 130, 130, 130) && Near(top, 130, 130, 130), "and leaves open flat surfaces alone");
    f.occlusion = 0; draw(corner);
    Check(Near(at(0.04f, 0.0f), 130, 130, 130), "switched off it does nothing");

    // a view looking down at 45 degrees on a mirror floor with a red wall at its back
    const float c = 0.7071068f;
    Identity(f.view); f.view[5] = c; f.view[6] = c; f.view[9] = -c; f.view[10] = c;
    const float floor_[4][3] = {{-1, 0, 1}, {1, 0, 1}, {1, 0, -0.8f}, {-1, 0, -0.8f}};
    const float wall[4][3] = {{-1, 0, -0.8f}, {1, 0, -0.8f}, {1, 1, -0.8f}, {-1, 1, -0.8f}};
    quad(53, floor_, 0, 1, 0); quad(54, wall, 0, 0, 1);
    DrawItem mirror = Item(53, 255, 255, 255); mirror.pbr = 1; mirror.metallic = 1.0f; mirror.roughness = 0.05f;
    DrawItem red = Item(54, 255, 0, 0); red.color[3] = 0.0f;
    f.lights.clear();
    const float py = 0.4f * c;   // the floor point (0, 0, -0.4) on screen
    draw({mirror, red});
    const Px dull = at(0.0f, py);
    f.reflections = 1; draw({mirror, red});
    const Px glass = at(0.0f, py);
    Check(glass.c[0] > dull.c[0] + 40 && glass.c[0] > glass.c[1] * 2, "a mirror floor reflects the wall");
    Check(at(0.0f, 0.75f).c[0] == 255, "the wall itself is unchanged");
    mirror.roughness = 1.0f; draw({mirror, red});
    const Px matted = at(0.0f, py);
    Check(abs(int(matted.c[0]) - int(matted.c[1])) <= 2, "a rough floor does not mirror it (no red in it)");
    f.reflections = 0;

    // the ground shadow: looking straight down on a floating square, nothing else
    Identity(f.view); f.view[5] = 0; f.view[6] = 1; f.view[9] = -1; f.view[10] = 0;
    const float floating[4][3] = {{-0.3f, 0.5f, -0.3f}, {0.3f, 0.5f, -0.3f}, {0.3f, 0.5f, 0.3f}, {-0.3f, 0.5f, 0.3f}};
    quad(55, floating, 0, 1, 0);
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.6f, -0.8f, 0}, 0}};
    f.shadowLights = 1; f.groundShadow = 1; f.groundHeight = 0.0f;
    draw({Item(55, 200, 200, 200)});
    const Px cast = at(-0.5f, 0.0f);
    Check(cast.c[2] < 60 && cast.c[2] > 5, "the ground catches the square's shadow over the host's picture");
    Check(Near(at(0.6f, 0.0f), 51, 77, 102), "and leaves the host's picture elsewhere");
    f.groundShadow = 0; draw({Item(55, 200, 200, 200)});
    Check(Near(at(-0.5f, 0.0f), 51, 77, 102), "without it nothing is darkened");
    // subsurface scattering: light creeps into a shadow, red farthest
    Identity(f.view); f.view[10] = 1; Identity(f.projection); f.projection[10] = -0.1f;
    quad(56, receiver, 0, 0, 1); quad(57, blocker, 0, 0, 1);
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.6f, 0, -0.8f}, 0}};
    f.shadowLights = 1; f.shadowStrength = 1.0f; f.shadowSoftness = 0.5f; f.occlusion = 0; f.reflections = 0; f.groundShadow = 0;
    DrawItem skin = Item(56, 255, 255, 255); skin.pbr = 1; skin.roughness = 1.0f; skin.specularBias = -1.0f;
    DrawItem cover = Item(57, 255, 255, 255); cover.pbr = 1; cover.roughness = 1.0f; cover.specularBias = -1.0f;
    draw({skin, cover});
    const Px hardEdge = at(-0.64f, 0.0f), hardLit = at(-0.75f, 0.6f);
    Check(abs(int(hardEdge.c[0]) - int(hardEdge.c[1])) <= 2, "without scattering the shadow is neutral");
    skin.subsurface = 1.0f; skin.subsurfaceColor[0] = -1.0f;
    skin.subsurfaceRadius[0] = 0.2f; skin.subsurfaceRadius[1] = 0.01f; skin.subsurfaceRadius[2] = 0.005f;
    draw({skin, cover});
    const Px softEdge = at(-0.64f, 0.0f), softLit = at(-0.75f, 0.6f);
    Check(softEdge.c[0] > softEdge.c[1] + 12, "red light scatters into the shadow farther than green");
    Check(softEdge.c[0] > hardEdge.c[0] + 10, "the shadow's edge is brighter in red than without");
    Check(abs(int(softLit.c[1]) - int(hardLit.c[1])) <= 8 && abs(int(softLit.c[0]) - int(hardLit.c[0])) <= 12, "open lit surface keeps its brightness");
    skin.subsurfaceColor[0] = 0.0f; skin.subsurfaceColor[1] = 1.0f; skin.subsurfaceColor[2] = 0.0f; draw({skin, cover});
    Check(at(-0.75f, 0.6f).c[1] > at(-0.75f, 0.6f).c[0] + 60, "the subsurface colour tints what comes out");
    skin = Item(56, 255, 255, 255); skin.pbr = 1; skin.roughness = 1.0f; skin.specularBias = -1.0f; skin.emission[2] = 2.0f;
    draw({skin, cover});
    Check(at(-0.5f, 0.0f).c[2] > at(-0.5f, 0.0f).c[0] + 60, "emission shows in the shadow");
    f.shadowLights = 0;
    {   // a thin slab lit from behind: with scattering the light comes through, red first; a thick one stays dark
        quad(90, receiver, 0, 0, 1);
        const float far0[4][3] = {{-0.9f, -0.9f, -0.03f}, {0.9f, -0.9f, -0.03f}, {0.9f, 0.9f, -0.03f}, {-0.9f, 0.9f, -0.03f}};
        const float far1[4][3] = {{-0.9f, -0.9f, -0.8f}, {0.9f, -0.9f, -0.8f}, {0.9f, 0.9f, -0.8f}, {-0.9f, 0.9f, -0.8f}};
        quad(91, far0, 0, 0, -1); quad(92, far1, 0, 0, -1);
        f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 0, 1}, 0};   // shines towards the eye
        DrawItem front = Item(90, 255, 255, 255); front.pbr = 1; front.roughness = 1.0f; front.specularBias = -1.0f;
        DrawItem thin = front, thick = front; thin.mesh = 91; thick.mesh = 92;
        draw({front, thin});
        const Px dark = at(0.0f, 0.0f);
        auto scatter = [](DrawItem& d) { d.subsurface = 1.0f; d.subsurfaceColor[0] = -1.0f; d.subsurfaceRadius[0] = 0.05f; d.subsurfaceRadius[1] = 0.012f; d.subsurfaceRadius[2] = 0.006f; };
        scatter(front); scatter(thin); scatter(thick);
        draw({front, thin});
        const Px through = at(0.0f, 0.0f);
        Check(through.c[0] > dark.c[0] + 60 && through.c[0] > through.c[1] + 10 && through.c[1] > through.c[2] + 10, "light comes through a thin scattering part, red farthest");
        draw({front, thick});
        Check(at(0.0f, 0.0f).c[0] < dark.c[0] + 15, "a thick part lets none through");
        front.subsurface = thin.subsurface = 0.5f; draw({front, thin});
        Check(at(0.0f, 0.0f).c[0] < through.c[0] - 5 && at(0.0f, 0.0f).c[0] > dark.c[0] + 30, "a smaller weight lets less through");
    }
    // refraction: glass with a tilted normal in front of a red (left) and a green (right) wall, seen straight on
    const float left[4][3] = {{-0.9f, -0.9f, 0}, {0, -0.9f, 0}, {0, 0.9f, 0}, {-0.9f, 0.9f, 0}};
    const float right[4][3] = {{0, -0.9f, 0}, {0.9f, -0.9f, 0}, {0.9f, 0.9f, 0}, {0, 0.9f, 0}};
    const float pane[4][3] = {{-0.5f, -0.5f, 0.5f}, {0.5f, -0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}};
    quad(80, left, 0, 0, 1); quad(81, right, 0, 0, 1); quad(82, pane, 0.5f, 0, 0.8660254f);
    DrawItem reds = Item(80, 255, 0, 0), greens = Item(81, 0, 255, 0);
    reds.color[3] = greens.color[3] = 0.0f;
    DrawItem window = Item(82, 255, 255, 255); window.pbr = 1; window.roughness = 0.05f; window.transmission = 1.0f; window.ior = 1.5f; window.specularBias = -1.0f;
    f.lights.clear();
    auto glassChecks = [&](const char* how) {
        char what[160];
        auto check = [&](bool ok, const char* text) { snprintf(what, sizeof what, "%s: %s", how, text); Check(ok, what); };
        draw({reds, greens, window});
        const Px bentOver = at(0.04f, 0.0f), straight = at(0.3f, 0.0f);
        check(bentOver.c[0] > bentOver.c[1] + 100, "glass bends the view: the red wall shows right of the border");
        check(straight.c[1] > straight.c[0] + 100, "further right the green wall shows through");
        check(Near(at(0.7f, 0.0f), 0, 255, 0) && Near(at(-0.7f, 0.0f), 255, 0, 0), "beside the glass nothing changes");
        DrawItem tinted = window; tinted.color[0] = 0.0f; tinted.color[2] = 0.0f;
        draw({reds, greens, tinted});
        check(at(-0.2f, 0.0f).c[0] < 40 && at(0.3f, 0.0f).c[1] > 100, "green glass keeps red out and lets green through");
        draw({window});
        const Px host = at(0.2f, 0.0f);
        check(abs(int(host.c[0]) - 51) < 20 && abs(int(host.c[1]) - 77) < 20 && abs(int(host.c[2]) - 102) < 20, "over nothing, the host's picture shows through");
    };
    f.refraction = 0; draw({reds, greens, window});
    Check(abs(int(at(0.04f, 0.0f).c[0]) - int(at(0.04f, 0.0f).c[1])) <= 3, "without refraction the glass is opaque");
    f.refraction = 1; f.refractionRays = 0; glassChecks("screen space");
    // glass casts a shadow, as it does for Cycles shadow rays (no caustics pass light through it)
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.6f, 0, -0.8f}, 0}}; f.shadowLights = 1;
    quad(83, receiver, 0, 0, 1);
    DrawItem lit = Item(83, 200, 200, 200);
    draw({lit, window});
    Check(at(-0.65f, 0.0f).c[0] < 60 && Near(at(0.7f, 0.0f), 110, 110, 110), "glass casts a shadow");
    f.shadowLights = 0; f.lights.clear();
    if (InteropHasRayTracing()) {
        f.refractionRays = 1; glassChecks("ray traced");
        window.roughness = 0.4f; f.refractionRays = 8; draw({reds, greens, window});
        Check(at(0.3f, 0.0f).c[1] > at(0.3f, 0.0f).c[0] + 40 && at(-0.3f, 0.0f).c[0] > at(-0.3f, 0.0f).c[1] + 40, "rough glass by rays still shows what is behind");
    }
    f.refraction = 0; f.refractionRays = 0;
    {   // post effects, on two flat walls seen straight on
        const std::vector<DrawItem> walls{reds, greens};
        f.lights.clear();
        auto reset = [&]() { f.post = PostEffects{}; };
        auto same = [&](const Px& a, int r, int g, int b) { return abs(int(a.c[0]) - r) <= 3 && abs(int(a.c[1]) - g) <= 3 && abs(int(a.c[2]) - b) <= 3; };
        f.post.antiAliasing = 1; draw(walls);
        Check(same(at(-0.5f, 0.0f), 255, 0, 0) && same(at(0.5f, 0.0f), 0, 255, 0) && same(at(0.97f, 0.0f), 51, 77, 102), "anti-aliasing leaves flat colours and the host's picture as they are");
        DrawItem grey = Item(80, 200, 200, 200); grey.color[3] = 0.0f;
        reset(); f.post.colourCorrect = 1; f.post.contrast = f.post.gamma = f.post.saturation = 1; f.post.gain[0] = f.post.gain[1] = f.post.gain[2] = 1;
        draw({grey, greens});
        Check(same(at(-0.5f, 0.0f), 200, 200, 200), "neutral colour correction changes nothing (flat colours are not tone mapped)");
        f.post.saturation = 0; draw(walls);
        Check(abs(int(at(-0.5f, 0.0f).c[0]) - int(at(-0.5f, 0.0f).c[1])) <= 2, "no saturation turns red grey");
        f.post.saturation = 1; f.post.brightness = -0.5f; draw({grey, greens});
        Check(at(-0.5f, 0.0f).c[0] < 90, "brightness darkens");
        reset(); f.post.fxTest = 1; draw({grey, greens});
        Check(same(at(-0.5f, 0.0f), 200, 200, 200) && same(at(0.5f, 0.0f), 0, 255, 0), "the FX graph with nothing set leaves the picture as it was");
        f.post.fxExposure = -1.0f; draw({grey, greens});
        Check(at(-0.5f, 0.0f).c[0] < 190 && at(-0.5f, 0.0f).c[0] > 60, "the FX graph's exposure darkens");
        f.post.fxExposure = 0.0f; f.post.fxGamma = 2.0f; draw({grey, greens});
        Check(at(-0.5f, 0.0f).c[0] > 205, "the FX graph's gamma lightens");
        f.post.fxExposure = 0.0f; f.post.fxGamma = 1.0f; draw({grey, greens});
        Check(same(at(-0.5f, 0.0f), 200, 200, 200), "and back to unchanged when set back (the graph is rebuilt)");
        {   // a graph from outside (the FX Tree): Softimage's own operators
            fx::Graph g;
            const int v = g.Add("Viewport");
            const int gr = g.Add("Grayscale", {v, -1}, {{"RWeight", 0.5f}, {"GWeight", 0.5f}, {"BWeight", 0.0f}});
            g.output = gr;
            reset(); f.post.fxGraph = &g; f.post.fxVersion = 1; draw(walls);
            const Px red = at(-0.5f, 0.0f);
            Check(abs(int(red.c[0]) - int(red.c[1])) <= 2 && abs(int(red.c[1]) - int(red.c[2])) <= 2 && red.c[0] > 40 && red.c[0] < 230, "a graph from outside: Grayscale turns the red wall grey");
            g.nodes[gr].params["RWeight"] = 0.0f; g.nodes[gr].params["GWeight"] = 0.0f; ++f.post.fxVersion; draw(walls);
            Check(at(-0.5f, 0.0f).c[0] <= 3, "the new version is compiled again (red weighs nothing: black)");
            g.output = g.Add("Invert", {gr}); ++f.post.fxVersion; draw(walls);
            Check(at(-0.5f, 0.0f).c[0] > 200, "Invert after it: white");
            f.post.fxGraph = nullptr; f.post.fxVersion = 0; reset();
            {   // step 3: the generated program of the colour operators matches the CPU reference (the same pictures through the same effects)
                auto run = [&](fx::Graph& gr) { f.post.fxGraph = &gr; ++f.post.fxVersion; draw(walls); return at(-0.5f, 0.0f); };
                fx::Graph a, b;
                {
                    const int v = a.Add("Viewport");
                    a.output = a.Add("ColorCorrect", {v}, {{"MasterSatLevel", 0.0f}});
                    const int v2 = b.Add("Viewport");
                    b.output = b.Add("Grayscale", {v2}, {{"RWeight", 0.3f}, {"GWeight", 0.59f}, {"BWeight", 0.11f}});
                }
                const Px cc = run(a), gray = run(b);
                Check(abs(int(cc.c[0]) - int(gray.c[0])) <= 2 && abs(int(cc.c[1]) - int(gray.c[1])) <= 2 && abs(int(cc.c[2]) - int(gray.c[2])) <= 2, "GPU Color Correct without saturation equals Grayscale");
                fx::Graph sw;
                sw.output = sw.Add("ColorCorrect", {sw.Add("Viewport")}, {{"MasterRtoR", 0.0f}, {"MasterRtoG", 1.0f}, {"MasterGtoG", 0.0f}, {"MasterGtoR", 1.0f}});
                const Px swapped = run(sw);
                Check(swapped.c[1] > 40 && swapped.c[0] <= 3 && swapped.c[2] <= 3, "GPU Color Correct: the channel mix moves the red wall into green");
                fx::Graph hs;
                hs.output = hs.Add("HSVAdjust", {hs.Add("Viewport")}, {{"RGain", 0.0f}, {"GGain", 0.0f}, {"BGain", 0.0f}});
                Check(run(hs).c[0] <= 3, "GPU HSV Adjust: no gain, black");
                fx::Graph tn;
                tn.output = tn.Add("Tint", {tn.Add("Viewport")}, {{"R", 0.0f}, {"G", 1.0f}, {"B", 0.0f}});
                const Px tinted = run(tn);
                Check(tinted.c[0] <= 3 && tinted.c[1] > 5 && tinted.c[2] <= 3, "GPU Tint: the luminance in green");
                fx::Graph fd;
                fd.output = fd.Add("FadeColor", {fd.Add("Viewport")}, {{"R", 0.0f}, {"G", 0.0f}, {"B", 1.0f}, {"FadeLevel", 1.0f}});
                const Px faded = run(fd);
                Check(faded.c[0] <= 3 && faded.c[1] <= 3 && faded.c[2] > 40, "GPU FadeColor: fully faded to blue");
                fx::Graph fl;
                fl.output = fl.Add("LensFlare", {fl.Add("Viewport")}, {{"posx", 480.0f}, {"posy", 540.0f}, {"Intensity", 3.0f}});
                const Px flared = run(fl);
                fl.nodes[fl.output].params["Flare"] = 0.0f;
                const Px unflared = run(fl);
                Check(flared.c[1] > unflared.c[1] + 20 && flared.c[2] > unflared.c[2] + 20, "GPU LensFlare: the light adds to the centre of the picture, off adds nothing");
                fx::Graph ds;
                { const int v = ds.Add("Viewport"); const int inv = ds.Add("Invert", {v}); ds.output = ds.Add("Dissolve", {v, inv}, {{"DissolveLevel", 1.0f}}); }
                fx::Graph inv1;
                inv1.output = inv1.Add("Invert", {inv1.Add("Viewport")});
                const Px dsv = run(ds), ivv = run(inv1);
                Check(abs(int(dsv.c[0]) - int(ivv.c[0])) <= 2 && abs(int(dsv.c[1]) - int(ivv.c[1])) <= 2, "GPU Dissolve: full level shows the second input");
                {   // MathComposite: A = the picture, B = its inverse (1 - A), so every operation has a known answer
                    fx::Graph pg0;
                    pg0.output = pg0.Add("Viewport");
                    const Px p0 = run(pg0);
                    const float a = float(p0.c[0]) / 255.0f, b = 1.0f - a;
                    const float want[8] = {a + b, a - b, a * b, a + b - a * b, a + b - 2 * a * b, (std::min)(a, b), (std::max)(a, b), std::fabs(a - b)};
                    for (int op = 0; op < 8; ++op) {
                        fx::Graph mc;
                        const int v = mc.Add("Viewport");
                        mc.output = mc.Add("MathComposite", {v, mc.Add("Invert", {v})}, {{"MathOp", float(op)}, {"MixLevel", 1.0f}});
                        const float got = float(run(mc).c[0]) / 255.0f;
                        Check(std::fabs((std::min)((std::max)(want[op], 0.0f), 1.0f) - got) < 0.03f, "GPU MathComposite computes its operation");
                    }
                    fx::Graph m0;
                    const int v0 = m0.Add("Viewport");
                    m0.output = m0.Add("MathComposite", {v0, m0.Add("Invert", {v0})}, {{"MathOp", 2.0f}, {"MixLevel", 0.0f}});
                    Check(abs(int(run(m0).c[0]) - int(p0.c[0])) <= 2, "GPU MathComposite at mix level 0 gives the background");
                }
                {   // the nodes read from the SPDL files: no-ops and flat pictures give the picture back, ColorPaste follows its matte
                    fx::Graph pg0;
                    pg0.output = pg0.Add("Viewport");
                    const Px p0 = run(pg0);
                    for (const char* type : {"BitDepth", "Interlace", "Deinterlace", "Noise", "FlareRing", "BandPassFilter", "DespeckleFilter", "Degrain", "VideoNoiseRem", "Push"}) {
                        fx::Graph g1;
                        std::map<std::string, float> params;
                        if (std::string(type) == "FlareRing") params["Brightness"] = 0.0f;
                        g1.output = g1.Add(type, {g1.Add("Viewport")}, params);
                        const Px r = run(g1);
                        Check(abs(int(r.c[0]) - int(p0.c[0])) <= 3 && abs(int(r.c[2]) - int(p0.c[2])) <= 3, "SPDL node gives a flat picture back");
                    }
                    {   // the alpha of an extract is a matte: through Obey Matte it keeps or inverts the picture
                        fx::Graph de;
                        const int v = de.Add("Viewport");
                        const int ext = de.Add("DifferenceExtract", {v, v, -1});
                        de.output = de.Add("Invert", {v, ext});
                        Check(abs(int(run(de).c[0]) - int(p0.c[0])) <= 3, "GPU DifferenceExtract: the same picture twice has no difference (no matte)");
                        fx::Graph dd;
                        const int v2 = dd.Add("Viewport");
                        const int ext2 = dd.Add("DifferenceExtract", {v2, dd.Add("Exposure", {v2}, {{"stops", 30.0f}}), -1});
                        dd.output = dd.Add("Invert", {v2, ext2});
                        Check(abs(int(run(dd).c[0]) - int(p0.c[0])) >= 20, "GPU DifferenceExtract: a very different picture is a full matte");
                        fx::Graph ce;
                        const int v3 = ce.Add("Viewport");
                        const int ext3 = ce.Add("CompExtract", {ce.Add("Exposure", {v3}, {{"stops", 30.0f}}), -1}, {{"Component", 3.0f}});
                        ce.output = ce.Add("Invert", {v3, ext3});
                        Check(abs(int(run(ce).c[0]) - int(p0.c[0])) <= 3, "GPU CompExtract: cyan of white is nothing (no matte)");
                        ce.nodes[ext3].inputs[0] = ce.Add("Exposure", {v3}, {{"stops", -30.0f}});
                        Check(abs(int(run(ce).c[0]) - int(p0.c[0])) >= 20, "GPU CompExtract: cyan of black is a full matte");
                    }
                    fx::Graph cp;
                    { const int v = cp.Add("Viewport"), white = cp.Add("Exposure", {v}, {{"stops", 30.0f}}), black = cp.Add("Exposure", {v}, {{"stops", -30.0f}});
                      cp.output = cp.Add("ColorPaste", {v, black}, {{"R", 1.0f}, {"G", 0.0f}, {"B", 0.0f}, {"Opacity", 1.0f}});
                      const Px held = run(cp);
                      Check(abs(int(held.c[0]) - int(p0.c[0])) <= 3, "GPU ColorPaste: a black matte pastes nothing");
                      cp.nodes[cp.output].inputs[1] = white;
                      const Px pasted = run(cp);
                      Check(pasted.c[0] > pasted.c[1] + 60, "GPU ColorPaste: a white matte pastes the colour"); }
                }
                fx::Graph wp;
                { const int v = wp.Add("Viewport"); const int inv = wp.Add("Invert", {v}); wp.output = wp.Add("Wipe", {v, inv}, {{"WipeTrans", 1.0f}, {"Angle", 0.0f}, {"Softness", 0.0f}}); }
                Check(abs(int(run(wp).c[0]) - int(ivv.c[0])) <= 2, "GPU Wipe: fully through shows the second input");
                wp.nodes[wp.output].params["WipeTrans"] = 0.0f;
                fx::Graph plain;
                plain.output = plain.Add("Viewport");
                Check(abs(int(run(wp).c[0]) - int(run(plain).c[0])) <= 2, "GPU Wipe: at 0 shows the first input");
                // an image clip: a picture of its own (the stub gives red above, blue below), mixed in by Dissolve
                InteropSetPictureLoader([](const std::wstring&, std::vector<uint8_t>& rgba, int& pw, int& ph) {
                    pw = 1920; ph = 1080; rgba.assign(size_t(pw) * ph * 4, 255);      // bottom row first: blue in the lower half, red in the upper half
                    for (int y = 0; y < ph; ++y) for (int x = 0; x < pw; ++x) { uint8_t* q = &rgba[(size_t(y) * pw + x) * 4]; q[0] = y < ph / 2 ? 0 : 255; q[1] = 0; q[2] = y < ph / 2 ? 255 : 0; }
                    return true;
                });
                fx::Graph im;
                { const int v = im.Add("Viewport"); const int pic = im.Add("ImageInput"); im.nodes[pic].file = "stub.png"; im.output = im.Add("Dissolve", {v, pic}, {{"DissolveLevel", 1.0f}}); }
                f.post.fxGraph = &im; ++f.post.fxVersion; draw(walls);
                const Px picTop = at(-0.5f, 0.5f), picBottom = at(-0.5f, -0.5f);
                Check(picTop.c[0] > 200 && picTop.c[2] < 40 && picBottom.c[2] > 200 && picBottom.c[0] < 40, "GPU image clip: its picture shows (top red, bottom blue), stretched over the view");
                fx::Graph mt;
                {   // Composite with a Matte: black shows the background, white the foreground
                    const int v = mt.Add("Viewport"), inv = mt.Add("Invert", {v}), blk = mt.Add("Exposure", {v}, {{"stops", -30.0f}});
                    mt.output = mt.Add("Composite", {v, inv, blk}, {{"FGType", 1.0f}, {"Opacity", 1.0f}});
                    f.post.fxGraph = &mt; ++f.post.fxVersion; draw(walls);
                    const Px black = at(-0.5f, 0.0f);
                    mt.nodes[2].params["stops"] = 30.0f; ++f.post.fxVersion; draw(walls);
                    const Px white = at(-0.5f, 0.0f);
                    Check(abs(int(white.c[0]) - int(ivv.c[0])) <= 3 && abs(int(black.c[0]) - int(ivv.c[0])) >= 20, "GPU Composite: a black matte hides the foreground, a white one shows it");
                }
                fx::Graph swc;
                swc.output = swc.Add("SwapComponent", {swc.Add("Viewport")}, {{"Red", 4.0f}, {"Blue", 1.0f}});
                const Px swp = run(swc);
                fx::Graph plain3; plain3.output = plain3.Add("Viewport");
                const Px base3 = run(plain3);
                Check(abs(int(swp.c[2]) - int(base3.c[0])) <= 3 && abs(int(swp.c[0]) - int(base3.c[2])) <= 3, "GPU SwapComponent: red and blue exchanged");
                fx::Graph rt;
                rt.output = rt.Add("Log2Lin", {rt.Add("Viewport")});
                const Px lg = run(rt);
                {   // the same arithmetic on the CPU, for the brightest channel of the picture
                    const float off = std::pow(10.0f, (95.0f - 685.0f) * 0.002f / 0.6f);
                    float want = 0.0f, got = 0.0f;
                    const int ch = base3.c[0] >= base3.c[1] && base3.c[0] >= base3.c[2] ? 0 : base3.c[1] >= base3.c[2] ? 1 : 2;
                    const float v = float(base3.c[ch]) / 255.0f;
                    want = std::pow((std::max)((std::pow(10.0f, (1023.0f * v - 685.0f) * 0.002f / 0.6f) - off) / (1.0f - off), 0.0f), 1.0f / 1.7f);
                    want = (std::min)(want, 1.0f);
                    got = float(lg.c[ch]) / 255.0f;
                    Check(std::fabs(want - got) < 0.03f, "GPU Log2Lin matches the CPU arithmetic");
                }
                {   // lens warps: no amount leaves the picture, a swirl moves the picture near the centre
                    fx::Graph zw;
                    zw.output = zw.Add("Swirl", {zw.Add("Viewport")}, {{"Amount", 0.0f}});
                    const Px z0 = run(zw), p0 = run(plain3);
                    Check(abs(int(z0.c[0]) - int(p0.c[0])) <= 2 && abs(int(z0.c[1]) - int(p0.c[1])) <= 2, "GPU Swirl at amount 0 leaves the picture alone");
                    for (const char* type : {"Pinch", "Spherize", "Twist"}) {
                        fx::Graph wg;
                        wg.output = wg.Add(type, {wg.Add("Viewport")}, {{"Amount", 0.0f}});
                        const Px w0 = run(wg);
                        Check(abs(int(w0.c[0]) - int(p0.c[0])) <= 2 && abs(int(w0.c[2]) - int(p0.c[2])) <= 2, "GPU lens warp at amount 0 leaves the picture alone");
                    }
                }
                {   // painterly: a flat bump matte or a flat picture changes nothing, a light colour tints the shade
                    const Px p0 = run(plain3);
                    fx::Graph bd;
                    const int bv = bd.Add("Viewport");
                    bd.output = bd.Add("BumpDistort", {bv, bd.Add("Exposure", {bv}, {{"stops", -30.0f}})});
                    const Px b0 = run(bd);
                    Check(abs(int(b0.c[0]) - int(p0.c[0])) <= 3 && abs(int(b0.c[2]) - int(p0.c[2])) <= 3, "GPU BumpDistort with a flat bump matte leaves the picture alone");
                    fx::Graph bs;
                    const int sv = bs.Add("Viewport");
                    bs.output = bs.Add("BumpShade", {sv, bs.Add("Exposure", {sv}, {{"stops", -30.0f}})}, {{"R", 1.0f}, {"G", 0.5f}, {"B", 1.0f}});
                    const Px s0 = run(bs);
                    Check(abs(int(s0.c[0]) - int(p0.c[0])) <= 3 && abs(int(s0.c[1]) - int(p0.c[1]) / 2) <= 4, "GPU BumpShade on a flat matte is the picture times the light colour");
                    fx::Graph td;
                    td.output = td.Add("TurbDistort", {td.Add("Viewport"), -1});
                    const Px t0 = run(td);
                    Check(abs(int(t0.c[0]) - int(p0.c[0])) <= 3 && abs(int(t0.c[2]) - int(p0.c[2])) <= 3, "GPU TurbDistort on a flat area gives it back");
                }
                {   // Mosaic: on a flat colour the tiles are that colour (grout aside); opacity 0 gives the picture back
                    const Px p0 = run(plain3);
                    fx::Graph mo;
                    mo.output = mo.Add("Mosaic", {mo.Add("Viewport")}, {{"Opacity", 0.0f}});
                    const Px m0 = run(mo);
                    Check(abs(int(m0.c[0]) - int(p0.c[0])) <= 2 && abs(int(m0.c[2]) - int(p0.c[2])) <= 2, "GPU Mosaic at opacity 0 leaves the picture alone");
                    mo.nodes[mo.output].params["Opacity"] = 100.0f;
                    const Px m1 = run(mo);
                    Check(m1.c[0] <= 255 && m1.c[3] == p0.c[3], "GPU Mosaic runs and keeps alpha");
                }
                {   // painterly set: opacity 0 gives the picture back, 100 runs and keeps alpha
                    const Px p0 = run(plain3);
                    for (const char* type : {"Emboss", "PosterEdges", "Ripple", "FilmGrain", "HalftoneScreen", "NeonGlow", "Charcoal", "ChalkAndCharcoal", "Chrome", "Craquelure", "DarkStrokes", "DryBrush", "Fresco", "Watercolor", "GraphicPen", "SmudgeStick", "Spatter", "AccentedEdges", "AngledStrokes", "BasRelief", "ColoredPencil", "ConteCrayon", "DiffuseGlow", "GlowingEdges", "InkOutlines", "NotePaper", "PaintDaubs", "PaletteKnife", "Patchwork", "Photocopy", "Plaster", "PlasticWrap", "Reticulation", "RoughPastels", "Sponge", "SprayedStrokes", "StainedGlass", "TornEdges", "Underpainting", "WaterPaper", "Texturizer", "Crosshatch", "PainterlyCutout", "Glass", "Grain", "Stamp", "Sumi-e"}) {
                        fx::Graph pg;
                        pg.output = pg.Add(type, {pg.Add("Viewport")}, {{"Opacity", 0.0f}});
                        const Px a0 = run(pg);
                        Check(abs(int(a0.c[0]) - int(p0.c[0])) <= 2 && abs(int(a0.c[2]) - int(p0.c[2])) <= 2, "painterly effect at opacity 0 leaves the picture alone");
                        pg.nodes[pg.output].params["Opacity"] = 100.0f;
                        Check(run(pg).c[3] == p0.c[3], "painterly effect keeps alpha");
                    }
                }
                {   // Grad: two equal red stops give red everywhere; Convolution at its defaults (3 x 3, centre 1) gives the picture back, a box matrix keeps a flat colour
                    fx::Graph gg;
                    gg.output = gg.Add("Grad", {gg.Add("Viewport")}, {{"R", 1.0f}, {"G", 0.0f}, {"B", 0.0f}, {"R#1", 1.0f}, {"G#1", 0.0f}, {"B#1", 0.0f}});
                    const Px g0 = run(gg);
                    Check(g0.c[0] > 200 && g0.c[1] < 10 && g0.c[2] < 10 && g0.c[3] > 240, "GPU Grad: two red stops fill the picture red");
                    fx::Graph cg2;
                    cg2.output = cg2.Add("ConvolutionFilter", {cg2.Add("Viewport")}, {{"MatrixSize", 3.0f}});
                    const Px c0 = run(cg2), q0 = run(plain3);
                    Check(abs(int(c0.c[0]) - int(q0.c[0])) <= 2 && abs(int(c0.c[2]) - int(q0.c[2])) <= 2, "GPU Convolution at its defaults leaves the picture alone");
                    for (int r = 4; r <= 6; ++r) for (int c = 4; c <= 6; ++c) cg2.nodes[cg2.output].params["Matrix" + std::to_string(r) + "_" + std::to_string(c)] = 1.0f;
                    const Px c1 = run(cg2);
                    Check(c1.c[3] == q0.c[3] && c1.c[0] <= 255, "GPU Convolution with a box matrix runs and keeps alpha");
                }
                {   // window filters and the pass filters on a flat colour
                    fx::Graph eg;
                    eg.output = eg.Add("EdgeDetect", {eg.Add("Viewport")});
                    Check(run(eg).c[0] <= 6, "GPU EdgeDetect: a flat area has no edge");
                    for (const char* type : {"MedianFilter", "RankFilter", "MinMaxFilter", "LowPassFilter"}) {
                        fx::Graph wg;
                        wg.output = wg.Add(type, {wg.Add("Viewport")});
                        const Px w0 = run(wg);
                        Check(abs(int(w0.c[0]) - int(base3.c[0])) <= 3 && abs(int(w0.c[2]) - int(base3.c[2])) <= 3, "GPU window filter on a flat area gives it back");
                    }
                    fx::Graph hp;
                    hp.output = hp.Add("HighPassFilter", {hp.Add("Viewport")}, {{"Bias", 1.0f}, {"EffectScale", 1.0f}});
                    const Px h0 = run(hp);
                    Check(abs(int(h0.c[0]) - int(base3.c[0])) <= 3 && abs(int(h0.c[2]) - int(base3.c[2])) <= 3, "GPU HighPassFilter: a flat area is the picture times the bias");
                }
                {   // Obey Matte: a black matte keeps the picture, a white one lets the effect through
                    fx::Graph og;
                    const int v = og.Add("Viewport"), blk = og.Add("Exposure", {v}, {{"stops", -30.0f}});
                    og.output = og.Add("Invert", {v, blk});
                    const Px held = run(og);
                    og.nodes[blk].params["stops"] = 30.0f;
                    const Px passed = run(og);
                    Check(abs(int(held.c[0]) - int(base3.c[0])) <= 3 && abs(int(passed.c[0]) - int(base3.c[0])) >= 20, "GPU Obey Matte: black keeps the picture, white lets the Invert through");
                }
                {   // Obey Matte from an image clip (the stub picture: red above, blue below)
                    InteropSetPictureLoader([](const std::wstring&, std::vector<uint8_t>& rgba, int& pw, int& ph) { pw = 960; ph = 540; rgba.assign(size_t(pw) * ph * 4, 255); return true; });      // white, half the frame, bottom left
                    fx::Graph mg;
                    const int v = mg.Add("Viewport"), pic = mg.Add("ImageInput");
                    mg.nodes[pic].file = "white.png";
                    mg.output = mg.Add("Invert", {v, pic});
                    const Px thru = run(mg);
                    Check(abs(int(thru.c[0]) - int(base3.c[0])) >= 20, "GPU Obey Matte from an image clip: a white picture lets the effect through");
                    InteropSetPictureLoader([](const std::wstring&, std::vector<uint8_t>& rgba, int& pw, int& ph) { pw = 960; ph = 540; rgba.assign(size_t(pw) * ph * 4, 0); for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255; return true; });
                    mg.nodes[pic].file = "black.png";
                    ++f.post.fxVersion; draw(walls);
                    const Px inside = at(-0.5f, -0.5f);
                    Check(abs(int(inside.c[0]) - int(base3.c[0])) <= 3, "GPU Obey Matte: inside a black picture the effect is masked out");
                                        InteropSetPictureLoader([](const std::wstring&, std::vector<uint8_t>& rgba, int& pw, int& ph) { pw = 960; ph = 540; rgba.assign(size_t(pw) * ph * 4, 255); return true; });
                    fx::Graph pl;
                    { const int v2 = pl.Add("Viewport"), p2 = pl.Add("ImageInput"); pl.nodes[p2].file = "white2.png"; pl.output = pl.Add("Dissolve", {v2, p2}, {{"DissolveLevel", 1.0f}}); }
                    f.post.fxGraph = &pl; ++f.post.fxVersion; draw(walls);
                    const Px corner = at(-0.5f, -0.5f), faraway = at(0.5f, 0.5f);
                    Check(corner.c[0] > 230 && corner.c[1] > 230 && faraway.c[0] < 200 && faraway.c[1] < 200, "GPU image clip: a half-frame picture sits in the bottom left corner, the rest is empty (transparent)");
                }
                {   // a matte made by an extract is used by its alpha: a black picture gives alpha 0 (masked), a white one alpha 1
                    fx::Graph eg;
                    const int v = eg.Add("Viewport"), lvl = eg.Add("Exposure", {v}, {{"stops", -30.0f}});
                    const int ext = eg.Add("LumaExtract", {lvl});
                    eg.output = eg.Add("Invert", {v, ext});
                    const Px masked = run(eg);
                    eg.nodes[lvl].params["stops"] = 30.0f;
                    const Px open = run(eg);
                    Check(abs(int(masked.c[0]) - int(base3.c[0])) <= 3 && abs(int(open.c[0]) - int(base3.c[0])) >= 20, "GPU Obey Matte from a LumaExtract: its alpha is the matte");
                }
                {   // the tree works on the picture as shown (display mode); an extract's alpha is flattened over black, as the FX Viewer shows it
                    fx::Graph dg;
                    dg.output = dg.Add("LumaExtract", {dg.Add("Viewport")});
                    f.post.fxDisplay = true;
                    const Px shownDark = run(dg);
                    f.post.fxDisplay = false;
                    Check(shownDark.c[0] < 150 && shownDark.c[1] < 20, "GPU LumaExtract in display mode: the colour times its alpha, over black");
                }
                {   // Extract, Cutout, PreMultiply: a flat picture
                    fx::Graph xg;
                    xg.output = xg.Add("LumaExtract", {xg.Add("Viewport")}, {{"PreMultiplyRGB", 0.0f}});
                    const Px lx = run(xg);
                    Check(abs(int(lx.c[0]) - int(base3.c[0])) > 3 || lx.c[0] > 0, "GPU LumaExtract runs");
                    fx::Graph cg;
                    { const int v = cg.Add("Viewport"), blk = cg.Add("Exposure", {v}, {{"stops", 30.0f}}); cg.output = cg.Add("Cutout", {v, blk}); }
                    const Px cut = run(cg);
                    Check(cut.c[0] > 200 && cut.c[1] < 30, "GPU Cutout with a white matte keeps the picture (full coverage)");
                    fx::Graph pg;
                    pg.output = pg.Add("PreMultiply", {pg.Add("Viewport")});
                    run(pg);
                }
                fx::Graph ov;
                {
                    const int v = ov.Add("Viewport");
                    ov.output = ov.Add("Over", {v, ov.Add("Invert", {v})}, {{"FGType", 0.0f}, {"Opacity", 1.0f}});
                }
                fx::Graph ovInv;
                ovInv.output = ovInv.Add("Invert", {ovInv.Add("Viewport")});
                const Px blue = run(ov), invOnly = run(ovInv);
                Check(abs(int(blue.c[0]) - int(invOnly.c[0])) <= 3 && abs(int(blue.c[2]) - int(invOnly.c[2])) <= 3, "GPU Over with FGType 0 shows the foreground picture");
                fx::Graph ch;      // two fused nodes and a second input: tint of the viewport over an inverted viewport
                {
                    const int v = ch.Add("Viewport");
                    const int i = ch.Add("Invert", {v});
                    const int e = ch.Add("Exposure", {v}, {{"stops", 0.0f}});
                    ch.output = ch.Add("Over", {i, e}, {{"Opacity", 1.0f}});
                }
                const Px two = run(ch);
                f.post.fxGraph = nullptr;
                const Px plainV = [&]() { reset(); draw(walls); return at(-0.5f, 0.0f); }();
                Check(abs(int(two.c[0]) - int(plainV.c[0])) <= 3 && abs(int(two.c[1]) - int(plainV.c[1])) <= 3, "GPU Over of two branches of the same picture (opaque foreground) gives the picture");
                f.post.fxGraph = nullptr; f.post.fxVersion = 0; reset();
            }
            {   // step 4: neighbourhood operators on the edge between the red and the green wall
                auto run = [&](fx::Graph& gr, float x) { f.post.fxGraph = &gr; ++f.post.fxVersion; draw(walls); return at(x, 0.0f); };
                f.post.fxGraph = nullptr; reset(); draw(walls);
                const Px edgePlain = at(-0.03f, 0.0f), flatPlain = at(-0.5f, 0.0f);
                for (const char* type : {"GaussianBlur", "BoxBlur", "QuarticBlur"}) {
                    fx::Graph b;
                    b.output = b.Add(type, {b.Add("Viewport")}, {{"Width", 120.0f}, {"Height", 0.0f}});
                    const Px edge = run(b, -0.03f);
                    Check(edge.c[1] > edgePlain.c[1] + 8, (std::string(type) + ": the green wall bleeds over the edge").c_str());
                    const Px flat = run(b, -0.9f);
                    Check(abs(int(flat.c[0]) - int(at(-0.9f, 0.0f).c[0])) <= 3 && flat.c[0] > 30, (std::string(type) + ": away from the edge the red stays").c_str());
                }
                fx::Graph d;
                d.output = d.Add("DirBlur", {d.Add("Viewport")}, {{"Direction", 0.0f}, {"Length", 200.0f}});
                Check(run(d, -0.03f).c[1] > edgePlain.c[1] + 8, "DirBlur along x blurs across the edge");
                fx::Graph sh;
                sh.output = sh.Add("SharpenFilter", {sh.Add("Viewport")}, {{"Radius", 6.0f}, {"EffectScale", 1.0f}});
                const Px sharpFlat = run(sh, -0.5f);
                Check(abs(int(sharpFlat.c[0]) - int(flatPlain.c[0])) <= 3, "SharpenFilter leaves a flat area alone");
                fx::Graph sh0;
                sh0.output = sh0.Add("SharpenFilter", {sh0.Add("Viewport")}, {{"Radius", 6.0f}, {"EffectScale", 0.0f}});
                Check(abs(int(run(sh0, -0.03f).c[1]) - int(edgePlain.c[1])) <= 3, "SharpenFilter with no amount changes nothing");
                f.post.fxGraph = nullptr; f.post.fxVersion = 0; reset();
            }
            {   // step 4: DepthOfField on the viewport's depth
                auto run = [&](fx::Graph& gr, float x) { f.post.fxGraph = &gr; ++f.post.fxVersion; draw(walls); return at(x, 0.0f); };
                f.post.fxGraph = nullptr; reset(); draw(walls);
                const Px edgePlain = at(-0.03f, 0.0f);
                fx::Graph blurry;
                blurry.output = blurry.Add("DepthOfField", {blurry.Add("Viewport"), -1}, {{"nearfocus", 0.001f}, {"farfocus", 0.002f}, {"flength", 300.0f}});
                Check(run(blurry, -0.03f).c[1] > edgePlain.c[1] + 8, "DepthOfField: everything behind the focus range blurs across the edge");
                fx::Graph sharp;
                sharp.output = sharp.Add("DepthOfField", {sharp.Add("Viewport"), -1}, {{"nearfocus", 0.0f}, {"farfocus", 1e6f}, {"flength", 300.0f}});
                const Px kept = run(sharp, -0.03f);
                Check(abs(int(kept.c[1]) - int(edgePlain.c[1])) <= 3 && abs(int(kept.c[0]) - int(edgePlain.c[0])) <= 3, "DepthOfField: everything inside the focus range stays sharp");
                f.post.fxGraph = nullptr; f.post.fxVersion = 0; reset();
            }
            {   // step 4: Crop, Transform3D and RadialBlur
                auto run = [&](fx::Graph& gr, float x) { f.post.fxGraph = &gr; ++f.post.fxVersion; draw(walls); return at(x, 0.0f); };
                f.post.fxGraph = nullptr; reset(); draw(walls);
                const Px edgePlain = at(-0.03f, 0.0f), redPlain = at(-0.5f, 0.0f);
                fx::Graph crop;
                crop.output = crop.Add("Crop", {crop.Add("Viewport")}, {{"Left", 0.0f}, {"Bottom", 0.0f}, {"Right", 960.0f}, {"Top", 1080.0f}});
                const Px kept = run(crop, -0.5f), cut = run(crop, 0.5f);
                Check(abs(int(kept.c[0]) - int(redPlain.c[0])) <= 3 && cut.c[0] <= 3 && cut.c[1] <= 3 && cut.c[2] <= 3, "Crop: the half inside stays, the outside is the fill colour");
                fx::Graph move;
                move.output = move.Add("Transform3D", {move.Add("Viewport")}, {{"posx", 960.0f}, {"sclx", 1.0f}, {"scly", 1.0f}});
                const Px gone = run(move, -0.9f), shifted = run(move, 0.5f);
                Check(gone.c[0] <= 3 && gone.c[1] <= 3 && shifted.c[0] > 40 && shifted.c[1] <= 3, "Transform3D: moved half a picture to the right, the red wall is on the right and the left is empty");
                fx::Graph radial;
                radial.output = radial.Add("RadialBlur", {radial.Add("Viewport")}, {{"CenterX", 0.9f}, {"CenterY", 0.5f}, {"Zoom", 1.5f}});
                Check(run(radial, -0.03f).c[1] > edgePlain.c[1] + 8, "RadialBlur: the green wall is pulled over the edge");
                fx::Graph flip;
                flip.output = flip.Add("Resize", {flip.Add("Viewport")}, {{"FlipHorz", 1.0f}});
                const Px mirrored = run(flip, -0.5f);
                Check(mirrored.c[1] > 40 && mirrored.c[0] <= 3, "Resize with a horizontal flip: the green wall is on the left now");
                f.post.fxGraph = nullptr; f.post.fxVersion = 0; reset();
            }
            {   // curves on the GPU: an RGB Adjust whose curves flip the picture equals Invert
                auto run = [&](fx::Graph& gr) { f.post.fxGraph = &gr; ++f.post.fxVersion; draw(walls); return at(-0.5f, 0.0f); };
                std::vector<float> flip;
                for (int i = 0; i < 64; ++i) flip.push_back(1.0f - float(i) / 63.0f);
                fx::Graph a, b;
                {
                    const int v = a.Add("Viewport");
                    a.output = a.Add("RGBAdjust", {v});
                    for (const char* name : {"RedGraph", "GreenGraph", "BlueGraph"}) a.nodes[a.output].curves[name] = flip;
                    b.output = b.Add("Invert", {b.Add("Viewport")});
                }
                const Px viaCurves = run(a), inverted = run(b);
                Check(abs(int(viaCurves.c[0]) - int(inverted.c[0])) <= 3 && abs(int(viaCurves.c[1]) - int(inverted.c[1])) <= 3 && abs(int(viaCurves.c[2]) - int(inverted.c[2])) <= 3, "GPU RGB Adjust with flipping curves equals Invert");
                fx::Graph cc;       // the same through Color Correct's master curves: they sit before the levels, so it is the same flip
                {
                    cc.output = cc.Add("ColorCorrect", {cc.Add("Viewport")});
                    for (const char* name : {"MasterRCurve", "MasterGCurve", "MasterBCurve"}) cc.nodes[cc.output].curves[name] = flip;
                }
                const Px viaCc = run(cc);
                Check(abs(int(viaCc.c[0]) - int(inverted.c[0])) <= 4 && abs(int(viaCc.c[1]) - int(inverted.c[1])) <= 4 && abs(int(viaCc.c[2]) - int(inverted.c[2])) <= 4, "GPU Color Correct with flipping master curves equals Invert");
                f.post.fxGraph = nullptr; f.post.fxVersion = 0; reset();
            }
        }
        reset(); f.post.vignette = 1.0f; f.post.vignetteSize = 0.1f;
        quad(84, receiver, 0, 0, 1);
        DrawItem wide = Item(84, 200, 200, 200); wide.color[3] = 0.0f; wide.model[0] = wide.model[5] = 1.2f;
        draw({wide});
        Check(at(0.0f, 0.0f).c[0] > 190 && at(0.93f, 0.93f).c[0] < 80, "the vignette darkens the corners, not the middle");
        draw({reds});
        Check(at(0.93f, 0.93f).c[2] < 60, "and the host's own picture in the corners");
        reset(); f.post.chromaticAberration = 3.0f; draw(walls);
        const Px fringe = at(0.0f, 0.75f);
        draw(walls);
        Check(same(at(0.0f, 0.0f), at(0.0f, 0.0f).c[0], at(0.0f, 0.0f).c[1], 0) && same(at(-0.5f, 0.0f), 255, 0, 0), "chromatic aberration leaves flat areas");
        // a bright emitting square: glow spreads around it
        const float small_[4][3] = {{-0.15f, -0.15f, 0}, {0.15f, -0.15f, 0}, {0.15f, 0.15f, 0}, {-0.15f, 0.15f, 0}};
        quad(85, small_, 0, 0, 1);
        DrawItem lamp = Item(85, 0, 0, 0); lamp.pbr = 1; lamp.roughness = 1.0f; lamp.specularBias = -1.0f; lamp.emission[0] = lamp.emission[1] = lamp.emission[2] = 8.0f;
        reset(); f.post.antiAliasing = 1; draw({lamp});
        const Px dark = at(0.25f, 0.0f);
        reset(); f.post.bloom = 1.0f; f.post.bloomThreshold = 1.0f; f.post.bloomRadius = 0.5f; draw({lamp});
        const Px halo = at(0.25f, 0.0f), core = at(0.0f, 0.0f);
        Check(halo.c[0] > dark.c[0] + 20 && core.c[0] > 230, "bloom glows around a bright surface, over the host's picture");
        f.post.bloomThreshold = 50.0f; draw({lamp});
        Check(abs(int(at(0.25f, 0.0f).c[0]) - int(dark.c[0])) <= 4, "nothing below the threshold glows");
        reset(); f.post.flare = 1.5f; f.post.flareStreak = 2.0f; f.post.flareThreshold = 1.0f; draw({lamp});
        Check(at(0.4f, 0.0f).c[2] > dark.c[2] + 8, "the lens flare streaks sideways");
        reset(); f.post.toneMap = 2; lamp.emission[0] = lamp.emission[1] = lamp.emission[2] = 0.5f; draw({lamp});
        const Px standard = at(0.0f, 0.0f);
        f.post.toneMap = 1; draw({lamp});
        Check(abs(int(standard.c[0]) - 188) <= 4 && abs(int(at(0.0f, 0.0f).c[0]) - int(standard.c[0])) > 8, "the tone map can be chosen");
        // depth of field, in a perspective view: a near edge out of focus blurs, the same edge in focus stays sharp
        ViewFrame keep = f;
        const float focal = 1.7320508f, nearZ = 0.1f, farZ = 100.0f;
        std::memset(f.projection, 0, sizeof f.projection);
        f.projection[0] = f.projection[5] = focal; f.projection[10] = -(farZ + nearZ) / (farZ - nearZ); f.projection[11] = -1.0f; f.projection[14] = -2.0f * farZ * nearZ / (farZ - nearZ);
        f.view[14] = -3.0f;
        DrawItem r2 = reds, g2 = greens;
        const float edge = 0.03f * focal / 3.0f;   // just beside the border between the walls, on screen
        reset(); f.post.depthOfField = 2.0f; f.post.focusDistance = 3.0f; draw({r2, g2});
        const Px sharp = at(edge * 9.0f / 16.0f, 0.0f);
        f.post.focusDistance = 0.8f; draw({r2, g2});
        const Px soft = at(edge * 9.0f / 16.0f, 0.0f);
        Check(sharp.c[0] < 20 && soft.c[0] > sharp.c[0] + 30, "depth of field blurs what is out of focus");
        f.post.focusDistance = 0.0f; draw({r2, g2});
        Check(at(edge * 9.0f / 16.0f, 0.0f).c[0] < 20, "focus on the middle of the view by itself");
        f.post.focusDistance = 0.8f; f.post.bokeh = 1; f.post.bokehBlades = 6; f.post.bokehHighlights = 0.6f; draw({r2, g2});
        Check(at(edge * 9.0f / 16.0f, 0.0f).c[0] > 30, "bokeh blurs too");
        // motion blur: a red square that will move to the right streaks sideways over the background, and a still one stays sharp
        {
            reset();
            DrawItem box = Item(85, 255, 0, 0); box.color[3] = 0.0f;
            draw({box});

            const Px before = at(0.16f, 0.0f), still = at(0.0f, 0.0f);
            f.motionBlur = 2.0f; f.motionLongest = 400.0f; f.motionSamples = 24;
            std::memcpy(f.viewLater, f.view, sizeof f.viewLater);
            draw({box});
            Check(abs(int(at(0.16f, 0.0f).c[0]) - int(before.c[0])) <= 4 && same(at(0.0f, 0.0f), still.c[0], still.c[1], still.c[2]), "motion blur leaves a still object and a still camera alone");
            box.moving = true; std::memcpy(box.modelLater, box.model, sizeof box.model); box.modelLater[12] += 0.5f;
            draw({box});
            const Px streak = at(0.16f, 0.0f), behind = at(-0.16f, 0.0f), far_ = at(0.8f, 0.0f);
            Check(streak.c[0] > before.c[0] + 25, "an object that moves leaves a streak on the side it travels");
            Check(behind.c[0] > before.c[0] + 25, "and on the other side, the blur being centred on the frame");
            Check(abs(int(far_.c[0]) - int(before.c[0])) <= 4, "but no further than the movement reaches");
            f.motionPosition = 2.0f; draw({box});   // the shutter closes at the frame: a trail behind, nothing ahead
            Check(at(-0.16f, 0.0f).c[0] > before.c[0] + 25 && abs(int(at(0.16f, 0.0f).c[0]) - int(before.c[0])) <= 4, "a shutter that closes at the frame blurs only where the object has been");
            f.motionPosition = 0.0f; draw({box});
            Check(at(0.16f, 0.0f).c[0] > before.c[0] + 25 && abs(int(at(-0.16f, 0.0f).c[0]) - int(before.c[0])) <= 4, "and one that opens there only ahead of it");
            f.motionPosition = 1.0f;
            box.moving = false; f.viewLater[12] -= 0.5f;   // the camera moves instead
            draw({box});
            Check(at(0.16f, 0.0f).c[0] > before.c[0] + 25, "a moving camera blurs a still object");
            // a deforming mesh: the object stands, its points move (skin, shapes); the camera stands again
            f.viewLater[12] += 0.5f;
            const float later[4][3] = {{0.35f, -0.15f, 0}, {0.65f, -0.15f, 0}, {0.65f, 0.15f, 0}, {0.35f, 0.15f, 0}};
            Check(InteropSetMeshLater(85, &later[0][0], 4, err), "a deforming mesh's later points upload");
            draw({box});
            Check(at(0.16f, 0.0f).c[0] > before.c[0] + 25 && at(-0.16f, 0.0f).c[0] > before.c[0] + 25, "a deforming mesh streaks along its points' movement");
            Check(InteropSetMeshLater(85, nullptr, 0, err), "and its later points can be taken away");
            draw({box});
            Check(abs(int(at(0.16f, 0.0f).c[0]) - int(before.c[0])) <= 4, "after which it stands sharp again");
            f.motionBlur = 0.0f; reset();
        }
        {   // ICE particles: a red sphere and a green box, made into one mesh with a colour a vertex
            reset();
            std::vector<particles::Particle> list(2);
            list[0].position[0] = -0.6f; list[0].size[0] = list[0].size[1] = list[0].size[2] = 0.4f; list[0].shape = particles::kSphere; list[0].colour[1] = list[0].colour[2] = 0;
            list[1].position[0] = 0.6f; list[1].size[0] = list[1].size[1] = list[1].size[2] = 0.3f; list[1].shape = particles::kBox; list[1].colour[0] = list[1].colour[2] = 0;
            particles::Built built;
            particles::Build(list, 1000000u, built);
            Check(built.used == 2 && built.dropped == 0 && !built.indices.empty(), "two particles are built");
            Check(InteropSetMesh(86, built.vertices.data(), uint32_t(built.vertices.size() / 8), built.indices.data(), uint32_t(built.indices.size()), err) &&
                  InteropSetMeshColours(86, built.colours.data(), uint32_t(built.vertices.size() / 8), err), "the particle mesh uploads");
            DrawItem cloud = Item(86, 255, 255, 255);
            draw({cloud});
            const float k = focal / 3.0f * 9.0f / 16.0f;
            const Px red = at(-0.6f * k, 0.0f), green = at(0.6f * k, 0.0f), none = at(0.0f, 0.0f);
            Check(red.c[0] > 40 && red.c[1] < 20 && red.c[2] < 20, "a sphere particle shows in its colour");
            Check(green.c[1] > 40 && green.c[0] < 20 && green.c[2] < 20, "and a box particle in its own");
            Check(same(none, 51, 76, 102), "and the space between is left alone");
            std::vector<particles::Particle> many(5000);
            for (size_t i = 0; i < many.size(); ++i) { many[i].shape = particles::kSphere; many[i].position[0] = float(i); }
            particles::Build(many, 100000u, built);
            Check(built.used > 0 && built.used < many.size() && built.vertices.size() / 8 <= 100000u && built.dropped == many.size() - built.used, "a vertex budget holds the cloud back");
            // strands: a bent one of 3 points (with a repeated point) and one of a single point (left out)
            strands::Input in;
            in.points = {0, 0, 0, 0, 1, 0, 0, 1, 0, 1, 2, 0, 5, 5, 5};
            in.radius = {0.1f, 0.1f, 0.1f, 0.05f, 0.1f};
            in.starts = {0, 4, 5};
            strands::Build(in, 1000000u, built);
            bool round = built.vertices.size() / 8 == 4 * 6 && built.indices.size() == 3 * 6 * 6 && built.used == 1 && built.dropped == 1;
            for (size_t v = 0; round && v < built.vertices.size() / 8; ++v) {   // every vertex a radius away from its point, its normal pointing out
                const float* q = &built.vertices[v * 8];
                const size_t p = v / 6;
                const float d[3] = {q[0] - in.points[p * 3], q[1] - in.points[p * 3 + 1], q[2] - in.points[p * 3 + 2]};
                const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                round = std::fabs(len - in.radius[p]) < 1e-4f && std::fabs(d[0] * q[3] + d[1] * q[4] + d[2] * q[5] - len) < 1e-4f;
            }
            Check(round, "a strand becomes a tube round its points");
            strands::Input lots;
            for (uint32_t s = 0; s < 100000; ++s) {
                for (int k = 0; k < 10; ++k) { lots.points.insert(lots.points.end(), {float(s), float(k), 0}); lots.radius.push_back(0.01f); }
                lots.starts.push_back(uint32_t(lots.points.size() / 3));
            }
            strands::Build(lots, 2000000u, built);
            Check(built.vertices.size() / 8 <= 2000000u && built.used >= 50000 && built.used < 100000 && built.used + built.dropped == 100000, "a vertex budget thins the strands out");
        }
        {   // motion blur of particles and strands: their vertices a little later, built in step with the vertices themselves
            std::vector<particles::Particle> two(2);
            two[0].position[0] = -0.6f; two[0].size[0] = two[0].size[1] = two[0].size[2] = 0.4f; two[0].shape = particles::kSphere;
            two[1].position[0] = 0.6f; two[1].size[0] = two[1].size[1] = two[1].size[2] = 0.3f; two[1].shape = particles::kBox;
            const float turn = 0.38268343f; two[1].rotation[0] = 0.92387953f; two[1].rotation[2] = turn;
            const std::vector<float> ahead = {-0.1f, 0.0f, 0.0f, 0.6f, -0.25f, 0.0f};   // the sphere goes right by 0.5, the box down by 0.25
            particles::Built built, plain;
            particles::Build(two, 1000000u, built, &ahead);
            particles::Build(two, 1000000u, plain);
            const size_t sphere = particles::MakeShape(particles::kSphere, 2).data.size() / 6;
            bool step = built.later.size() / 3 == built.vertices.size() / 8 && built.vertices == plain.vertices && plain.later.empty();
            for (size_t v = 0; step && v < built.vertices.size() / 8; ++v) {
                const float want[3] = {v < sphere ? 0.5f : 0.0f, v < sphere ? 0.0f : -0.25f, 0.0f};
                for (int k = 0; k < 3; ++k) step = step && std::fabs(built.later[v * 3 + k] - built.vertices[v * 8 + k] - want[k]) < 1e-5f;
            }
            Check(step, "a particle's later vertices are its shape moved with it (the same size and turn)");
            std::vector<particles::Particle> many(5000);
            std::vector<float> manyAhead(many.size() * 3, 0.0f);
            for (size_t i = 0; i < many.size(); ++i) { many[i].shape = particles::kSphere; many[i].position[0] = float(i); manyAhead[i * 3] = float(i) + 1.0f; }
            particles::Build(many, 100000u, built, &manyAhead);
            Check(built.used < many.size() && built.later.size() / 3 == built.vertices.size() / 8, "and as many as the vertices when the budget holds the cloud back");
            // strands: every point of a bent strand goes up by 1, the tube with it
            strands::Input in;
            in.points = {0, 0, 0, 0, 1, 0, 0, 1, 0, 1, 2, 0, 5, 5, 5};
            in.radius = {0.1f, 0.1f, 0.1f, 0.05f, 0.1f};
            in.starts = {0, 4, 5};
            std::vector<float> up(in.points);
            for (size_t p = 0; p < up.size(); p += 3) up[p + 2] += 1.0f;
            strands::Build(in, 1000000u, plain);
            strands::Build(in, 1000000u, built, &up);
            step = built.later.size() / 3 == built.vertices.size() / 8 && built.vertices == plain.vertices && built.indices == plain.indices;
            for (size_t v = 0; step && v < built.vertices.size() / 8; ++v)
                for (int k = 0; k < 3; ++k) step = step && std::fabs(built.later[v * 3 + k] - built.vertices[v * 8 + k] - (k == 2 ? 1.0f : 0.0f)) < 1e-5f;
            Check(step, "a strand's later vertices are its tube moved with its points");
            strands::Input lots;
            for (uint32_t s = 0; s < 100000; ++s) {
                for (int k = 0; k < 10; ++k) { lots.points.insert(lots.points.end(), {float(s), float(k), 0}); lots.radius.push_back(0.01f); }
                lots.starts.push_back(uint32_t(lots.points.size() / 3));
            }
            up = lots.points;
            strands::Build(lots, 2000000u, built, &up);
            Check(built.used < 100000 && built.later.size() / 3 == built.vertices.size() / 8, "and as many as the vertices when the budget thins the strands out");
            // where points will be, from how they moved: a quarter of a frame on
            particles::Motion motion;
            std::vector<float> later, points = {0, 0, 0, 1, 0, 0};
            const std::vector<uint32_t> layout = {0, 2};
            Check(!motion.Later(points, layout, false, 1.0, 0.25, later) && later.empty(), "the first read cannot tell any movement");
            points[0] = 1.0f;   // the first point goes 1 along x in a frame, the second stands
            Check(motion.Later(points, layout, false, 2.0, 0.25, later) && later.size() == 6 && later[0] == 1.25f && later[3] == 1.0f && later[1] == 0.0f, "the next frame's read goes on as they moved");
            points[0] = 1.5f;   // read again at the same frame (a colour changed, say): still from the frame before
            Check(motion.Later(points, layout, false, 2.0, 0.25, later) && later.size() == 6 && std::fabs(later[0] - 1.875f) < 1e-6f, "a read again at the same frame measures from the frame before");
            motion.Stood(3.0);   // the same points at the next frame
            Check(motion.Later(points, layout, false, 3.0, 0.25, later) && later.empty(), "points that stood still have no later places");
            points[3] = 3.0f;
            Check(motion.Later(points, layout, false, 4.0, 0.5, later) && later.size() == 6 && later[3] == 4.0f && later[0] == 1.5f, "and move on from there");
            Check(!motion.Later(points, {0, 1, 2}, false, 5.0, 0.25, later) && later.empty(), "another layout cannot tell any movement");
            Check(!motion.Later(points, {0, 1, 2}, false, 15.0, 0.25, later), "nor can a read many frames back");
            Check(motion.Later(points, {0, 1, 2}, false, 14.0, 0.25, later) && later.empty(), "a read back in time works too (nothing moved)");
            particles::Motion ids;
            std::vector<float> was = {0, 0, 0, 10, 0, 0}, now = {2, 0, 0, 7, 0, 0, 9, 0, 0};   // (by ID) 8 went 2 on, 5 is new, 9 went 1 back
            ids.Later(was, {8, 9}, true, 1.0, 0.5, later);
            Check(ids.Later(now, {8, 5, 9}, true, 2.0, 0.5, later) && later.size() == 9 && later[0] == 3.0f && later[3] == 7.0f && later[6] == 8.5f, "particles are matched by their IDs when some come or go");
            // and drawn: the sphere's later vertices streak it along its movement in the motion blur
            reset();
            particles::Build(two, 1000000u, built, &ahead);
            Check(InteropSetMesh(86, built.vertices.data(), uint32_t(built.vertices.size() / 8), built.indices.data(), uint32_t(built.indices.size()), err) &&
                  InteropSetMeshColours(86, built.colours.data(), uint32_t(built.vertices.size() / 8), err), "the particle mesh uploads again");
            const float k = focal / 3.0f * 9.0f / 16.0f;
            f.motionBlur = 2.0f; f.motionLongest = 400.0f; f.motionSamples = 24; f.motionPosition = 1.0f;
            std::memcpy(f.viewLater, f.view, sizeof f.viewLater);
            draw({Item(86, 255, 255, 255)});
            const Px sharp = at(-0.1f * k, 0.0f);   // just right of the sphere: it passes over here for 40% of the shutter
            Check(InteropSetMeshLater(86, built.later.data(), uint32_t(built.later.size() / 3), err), "and its later vertices");
            draw({Item(86, 255, 255, 255)});
            Check(at(-0.1f * k, 0.0f).c[0] > sharp.c[0] + 20, "a moving particle streaks along its movement");
            InteropSetMeshLater(86, nullptr, 0, err);
            f.motionBlur = 0.0f; reset();
        }
        f = keep; reset();
    }
    InteropClearMeshes();
    printf("effect checks done\n");
    if (!InteropHasRayTracing()) { printf("ray tracing not available: skipped\n"); return; }
    {   // shadows by rays: the blocker over the receiver again, seen straight on
        Identity(f.view);
        quad(50, receiver, 0, 0, 1); quad(51, blocker, 0, 0, 1);
        f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.6f, 0, -0.8f}, 0}};
        f.shadowLights = 1; f.shadowStrength = 1.0f; f.rayShadows = 1; f.rayShadowRays = 1; f.rayShadowSize = 0.0f;
        draw(scene);
        Check(Near(at(-0.5f, 0.0f), 30, 30, 30), "an infinite light's shadow by rays falls beside the blocker");
        Check(Near(at(0.6f, 0.0f), 110, 110, 110), "and leaves the rest lit, without acne");
        f.lights[0] = SceneLight{0, {0.5f, 0.5f, 0.5f}, {0.9f, 0, 1.5f}, {0, 0, -1}, 0};
        draw(scene);
        Check(Near(at(-0.5f, 0.0f), 30, 30, 30) && at(0.6f, 0.0f).c[0] > 70, "a point light's shadow by rays");
        // a large light: the shadow's rim (x -0.675 for a point light at the light's middle) half lit
        f.lights[0] = SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {-0.6f, 0, -0.8f}, 0};
        f.rayShadowSize = 20.0f; f.rayShadowRays = 16;
        draw(scene);
        const Px rim = at(-0.675f, 0.0f);
        printf("shadow by rays: rim of a 20 degree light %d (30 shadowed .. 110 lit)\n", int(rim.c[0]));
        Check(rim.c[0] > 45 && rim.c[0] < 95, "a large light gives a soft edge");
        // (the shadow lies over x -0.675 .. -0.075 and the blocker itself over -0.3 .. 0.3: inside, away from both edges, is -0.45)
        Check(Near(at(-0.45f, 0.0f), 30, 30, 30) && Near(at(0.6f, 0.0f), 110, 110, 110), "inside and far outside it stays as it was");
        // an alpha masked blocker whose picture is cut out everywhere (its corners have uv 0, 0) casts none
        const uint8_t clear_[4] = {255, 255, 255, 0}, solid[4] = {255, 255, 255, 255};
        Check(InteropSetTexture(90, clear_, 1, 1, err) && InteropSetTexture(91, solid, 1, 1, err), "cut out pictures upload");
        DrawItem cut = scene[1]; cut.pbr = 1; cut.roughness = 1.0f; cut.alphaMode = 1; cut.texture = 90;
        f.rayShadowSize = 0.0f; f.rayShadowRays = 1;
        draw({scene[0], cut});
        Check(Near(at(-0.5f, 0.0f), 110, 110, 110), "a cut out blocker lets the shadow rays through");
        cut.texture = 91; draw({scene[0], cut});
        Check(Near(at(-0.5f, 0.0f), 30, 30, 30), "where its picture is solid it stops them");
        f.rayShadows = 0; draw(scene);
        Check(Near(at(-0.5f, 0.0f), 30, 30, 30), "switched off, the shadow map's shadow is the same");
        f.shadowLights = 0; f.rayShadowSize = 2.0f; f.lights.clear();
    }
    // the looking-down view again: a grey floor with a red wall at its back, then a wall out of sight above
    Identity(f.view); f.view[5] = c; f.view[6] = c; f.view[9] = -c; f.view[10] = c;
    quad(60, floor_, 0, 1, 0); quad(61, wall, 0, 0, 1);
    f.lights = {SceneLight{1, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0, 1, 0}, 0}};   // from below: only ambient light on the floor
    f.shadowLights = 0;
    DrawItem ground = Item(60, 200, 200, 200), lamp = Item(61, 255, 0, 0); lamp.color[3] = 0.0f;
    const float nearY = 0.55f * c, farY = -0.8f * c;   // floor points z = -0.55 (by the wall) and 0.8 (in front)
    draw({ground, lamp});
    Check(Near(at(0.0f, nearY), 30, 30, 30), "without bounce light the floor shows the plain ambient level");
    f.bounceRays = 32; f.bounceStrength = 1.0f;
    draw({ground, lamp});
    const Px byWall = at(0.0f, nearY), away = at(0.0f, farY);
    Check(byWall.c[0] > byWall.c[1] + 30, "the red wall's light bounces onto the floor beside it");
    Check(byWall.c[0] - byWall.c[1] > away.c[0] - away.c[1] + 15, "more near the wall than far from it");
    Check(abs(int(away.c[1]) - 30) <= 8, "open floor keeps about the ambient level");
    f.bounceStrength = 0.5f; draw({ground, lamp});
    Check(at(0.0f, nearY).c[0] < byWall.c[0] - 10, "its strength can be turned down");
    f.bounceRays = 0; draw({ground, lamp});
    Check(Near(at(0.0f, nearY), 30, 30, 30), "switched off it is the plain level again");
    {   // denoised (few rays, the view moving a little each frame): the same light, with less grain
        f.bounceRays = 2;
        auto grain = [&](int frames) {
            for (int i = 0; i < frames; ++i) { f.view[12] = 0.0005f * float(i); draw({ground, lamp}); }
            float rough = 0.0f;
            for (float x = -0.4f; x <= 0.4f; x += 0.01f) rough += float(abs(int(at(x, nearY).c[0]) - int(at(x + 0.005f, nearY).c[0])));
            return rough;
        };
        const float blurred = grain(1);
        f.denoise = 1;
        const float calm = grain(12);
        const Px settled = at(0.0f, nearY);
        printf("bounce light grain %.0f blurred, %.0f denoised\n", blurred, calm);
        Check(settled.c[0] > settled.c[1] + 30, "denoised, the red wall's light still bounces onto the floor");
        Check(calm <= blurred, "with no more grain than the blur alone");
        f.denoise = 0; f.bounceRays = 0; f.view[12] = 0.0f;
    }

    const float high[4][3] = {{-1, 1.2f, -0.8f}, {1, 1.2f, -0.8f}, {1, 2.0f, -0.8f}, {-1, 2.0f, -0.8f}};
    quad(62, high, 0, 0, 1);
    DrawItem unseen = Item(62, 255, 0, 0); unseen.color[3] = 0.0f;
    DrawItem polished = Item(60, 255, 255, 255); polished.pbr = 1; polished.metallic = 1.0f; polished.roughness = 0.05f;
    f.lights.clear(); f.reflections = 1;
    draw({polished, unseen});
    const Px missed = at(0.0f, farY);
    Check(abs(int(missed.c[0]) - int(missed.c[1])) <= 3, "screen space reflections cannot show what is out of sight");
    f.reflectionRays = 1; draw({polished, unseen});
    const Px found = at(0.0f, farY);
    Check(found.c[0] > found.c[1] + 80, "ray traced reflections show it");
    DrawItem moved = unseen; moved.model[12] = 5.0f;   // the wall slides out of the way
    draw({polished, moved});
    Check(abs(int(at(0.0f, farY).c[0]) - int(at(0.0f, farY).c[1])) <= 3, "a moved object leaves the reflection");
    const float lower[32] = {-1, 5.0f, -0.8f, 0, 0, 1, 0, 0,  1, 5.0f, -0.8f, 0, 0, 1, 0, 0,  1, 6.0f, -0.8f, 0, 0, 1, 0, 0,  -1, 6.0f, -0.8f, 0, 0, 1, 0, 0};
    Check(InteropSetMesh(62, lower, 4, nullptr, 0, err), "its points move");
    draw({polished, unseen});
    Check(abs(int(at(0.0f, farY).c[0]) - int(at(0.0f, farY).c[1])) <= 3, "the traced shape follows moved points");
    polished.roughness = 0.4f; f.reflectionRays = 8; quad(62, high, 0, 0, 1); draw({polished, unseen});
    Check(at(0.0f, farY).c[0] > at(0.0f, farY).c[1] + 30, "rough surfaces reflect it too, spread over several rays");
    {   // few rays are grainy; smoothing evens that out and keeps what is reflected
        f.reflectionRays = 2;
        auto grain = [&](float& mean) {
            draw({polished, unseen});
            float rough = 0.0f; mean = 0.0f; int n = 0;
            for (float y = farY - 0.08f; y <= farY + 0.08f; y += 0.012f)
                for (float x = -0.3f; x <= 0.3f; x += 0.012f, ++n) {
                    const Px a = at(x, y), b = at(x + 0.006f, y);
                    rough += float(abs(int(a.c[0]) - int(b.c[0])));
                    mean += float(a.c[0]);
                }
            mean /= n;
            return rough / n;
        };
        float rawMean = 0.0f, smoothMean = 0.0f;
        const float raw = grain(rawMean);
        float fineMean = 0.0f; f.reflectionRays = 64; grain(fineMean); f.reflectionRays = 2;   // on screen, grain averages darker than its light does
        f.smoothReflections = 1;
        const float calm = grain(smoothMean);
        printf("reflection grain %.2f, smoothed %.2f (red %.0f, %.0f; 64 rays %.0f)\n", raw, calm, rawMean, smoothMean, fineMean);
        Check(calm < raw * 0.4f, "smoothing takes out most of the grain");
        Check(fabsf(smoothMean - fineMean) < 14.0f, "and keeps the reflection's brightness");
        polished.roughness = 0.05f; draw({polished, unseen});
        const Px sharp = at(0.0f, farY);
        f.smoothReflections = 0; draw({polished, unseen});
        Check(abs(int(sharp.c[0]) - int(at(0.0f, farY).c[0])) <= 1, "a mirror is left as it is");
        polished.roughness = 0.4f;
        {   // half resolution: the same brightness from a quarter of the rays; a mirror is traced at full resolution as before
            f.halfReflections = 1; f.smoothReflections = 1;
            float halfMean = 0.0f;
            const float half = grain(halfMean);
            printf("half resolution: grain %.2f (full %.2f), red %.0f (64 rays %.0f)\n", half, calm, halfMean, fineMean);
            Check(half < raw * 0.6f, "half resolution reflections are smooth");
            Check(fabsf(halfMean - fineMean) < 14.0f, "and as bright as at full resolution");
            f.smoothReflections = 0;
            float bareMean = 0.0f;
            grain(bareMean);
            Check(fabsf(bareMean - fineMean) < 14.0f, "without smoothing too");
            polished.roughness = 0.05f; draw({polished, unseen});
            const Px halved = at(0.0f, farY);
            f.halfReflections = 0; draw({polished, unseen});
            Check(abs(int(halved.c[0]) - int(at(0.0f, farY).c[0])) <= 1, "a mirror is the same at half resolution");
            polished.roughness = 0.4f;
        }
        {   // a still view averages its frames
            f.refineSamples = 64; f.reflectionRays = 2;
            float firstMean = 0.0f, lastMean = 0.0f;
            const float first = grain(firstMean);
            Check(InteropRefined() == 1 && InteropWantsMore(), "refinement starts with one frame and asks for more");
            for (int i = 0; i < 70; ++i) draw({polished, unseen});
            const float last = grain(lastMean);
            printf("refinement grain %.2f -> %.2f (red %.0f -> %.0f; 64 rays %.0f), frames %d\n", first, last, firstMean, lastMean, fineMean, InteropRefined());
            Check(InteropRefined() == 64 && !InteropWantsMore(), "it stops at the number asked for");
            Check(last < first * 0.35f, "the grain clears");
            Check(fabsf(lastMean - fineMean) < 9.0f, "to the brightness of many rays");
            f.smoothReflections = 1;
            grain(firstMean);
            Check(InteropRefined() == 1, "a changed setting starts over");
            f.smoothReflections = 0;
            DrawItem shifted = unseen; shifted.model[12] = 0.2f;
            draw({polished, unseen}); draw({polished, unseen}); draw({polished, shifted});
            Check(InteropRefined() == 1, "so does a moved object");
            DrawItem flat = Item(60, 90, 140, 200); flat.color[3] = 0.0f;   // a constant colour, nothing random in it
            f.refineSamples = 0; draw({flat});
            const Px direct = at(0.0f, farY);
            f.refineSamples = 8; for (int i = 0; i < 10; ++i) draw({flat});
            const Px averaged = at(0.0f, farY);
            Check(abs(int(direct.c[0]) - int(averaged.c[0])) <= 1 && abs(int(direct.c[2]) - int(averaged.c[2])) <= 1, "what has no noise looks the same");
            DrawItem matt = Item(60, 200, 150, 100); matt.pbr = 1; matt.roughness = 1.0f; matt.metallic = 0.0f;
            const int rays = f.reflectionRays; f.reflectionRays = 0;
            f.refineSamples = 0; draw({matt});
            const Px plainPbr = at(0.0f, farY);
            f.refineSamples = 8; for (int i = 0; i < 10; ++i) draw({matt});
            Check(abs(int(plainPbr.c[0]) - int(at(0.0f, farY).c[0])) <= 2, "the tone mapped picture too");
            f.reflectionRays = rays; f.refineSamples = 0;
        }
        f.reflectionRays = 8;
    }
    f.reflectionRays = 0; f.reflections = 0; draw({});
    InteropClearMeshes();
    printf("ray tracing checks done\n");
}

// Everything at once, with view sizes changing (more than are kept), meshes moving and effects switching; then the GPU
// time of a frame with each effect on a 20,000 triangle scene at 1920x1080.
static void StressChecks(unsigned fbo, BindFn bindF) {
    std::string err;
    const int grid = 100;
    std::vector<float> v;
    std::vector<uint32_t> idx;
    for (int y = 0; y <= grid; ++y) for (int x = 0; x <= grid; ++x) {
        const float px = x * 2.0f / grid - 1.0f, pz = y * 2.0f / grid - 1.0f;
        const float vert[8] = {px, 0.08f * sinf(px * 9) * cosf(pz * 7), pz, 0, 1, 0, x / float(grid), y / float(grid)};
        v.insert(v.end(), vert, vert + 8);
    }
    for (int y = 0; y < grid; ++y) for (int x = 0; x < grid; ++x) {
        const uint32_t a = y * (grid + 1) + x, b = a + 1, c = a + grid + 1, d = c + 1;
        for (uint32_t i : {a, c, b, b, c, d}) idx.push_back(i);
    }
    const uint32_t vc = uint32_t(v.size() / 8), ic = uint32_t(idx.size());
    Check(InteropSetMesh(70, v.data(), vc, idx.data(), ic, err), "stress mesh uploads");
    ViewFrame f{}; Identity(f.view); Identity(f.projection);
    const float c = 0.8660254f; f.view[5] = c; f.view[6] = 0.5f; f.view[9] = -0.5f; f.view[10] = c; f.view[14] = -3.0f;
    const float focal = 1.7320508f;
    f.projection[10] = -1.002f; f.projection[11] = -1.0f; f.projection[14] = -0.2002f; f.projection[15] = 0.0f; f.projection[5] = focal;
    f.lights.resize(3);
    f.lights[0] = SceneLight{1, {0.6f, 0.6f, 0.6f}, {0, 0, 0}, {-0.5f, -0.8f, -0.3f}, 0};
    f.lights[1] = SceneLight{0, {0.4f, 0.4f, 0.5f}, {0.5f, 1.0f, 0.5f}, {0, -1, 0}, 0};
    f.lights[2] = SceneLight{2, {0.5f, 0.4f, 0.3f}, {-1.0f, 1.0f, 0.0f}, {0.7f, -0.7f, 0}, 0.8f};
    f.shadowStrength = 1; f.shadowSoftness = 2; f.occlusionRadius = 0.1f; f.occlusionStrength = 1; f.occlusionOnDirect = 0.4f; f.bounceStrength = 1;
    DrawItem a = Item(70, 200, 180, 160); a.pbr = 1; a.roughness = 0.3f; a.metallic = 0.5f;
    a.subsurface = 0.5f; a.subsurfaceColor[0] = -1.0f; a.subsurfaceRadius[0] = 0.05f; a.subsurfaceRadius[1] = 0.02f; a.subsurfaceRadius[2] = 0.01f;
    DrawItem b = Item(70, 180, 200, 160); b.model[13] = 0.5f; b.model[0] = b.model[10] = 0.4f;
    GLuint rb[2], big;
    auto genF = Get<GenFn>("glGenFramebuffers"); auto genR = Get<GenFn>("glGenRenderbuffers"); auto bindR = Get<BindFn>("glBindRenderbuffer");
    auto storage = Get<StorageFn>("glRenderbufferStorage"); auto attach = Get<AttachFn>("glFramebufferRenderbuffer");
    genF(1, &big); bindF(GL_FRAMEBUFFER, big); genR(2, rb);
    bindR(GL_RENDERBUFFER, rb[0]); storage(GL_RENDERBUFFER, GL_RGBA8, 1920, 1080); attach(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
    bindR(GL_RENDERBUFFER, rb[1]); storage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 1920, 1080); attach(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
    auto frame = [&](int w, int h) {
        bindF(GL_FRAMEBUFFER, big); glViewport(0, 0, w, h); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        f.width = w; f.height = h;
        return InteropRender(f, {a, b}, err);
    };
    int bad = 0;
    for (int n = 0; n < 240; ++n) {
        const int w = 200 + (n / 3) % 11 * 97, h = 150 + (n / 5) % 7 * 83;   // eleven by seven sizes, one of them odd
        f.shadowLights = (n / 7) % 4; f.occlusion = (n / 2) & 1; f.reflections = (n / 3) & 1; f.groundShadow = (n / 4) & 1;
        f.bounceRays = (n / 5) & 1 ? 2 : 0; f.reflectionRays = (n / 6) & 1 ? 2 : 0; f.smoothReflections = (n / 7) & 1; f.refineSamples = (n / 4) & 1 ? 16 : 0; f.viewKey = uint64_t(n % 3);
        f.post = PostEffects{};
        f.post.antiAliasing = (n / 2) & 1; f.post.bloom = (n / 3) & 1 ? 0.5f : 0.0f; f.post.flare = (n / 8) & 1 ? 0.5f : 0.0f; f.post.depthOfField = (n / 10) & 1 ? 1.0f : 0.0f; f.post.vignette = (n / 12) & 1 ? 0.5f : 0.0f;
        f.refraction = (n / 9) & 1; f.refractionRays = (n / 11) & 1 ? 2 : 0; b.transmission = (n / 13) & 1 ? 0.8f : 0.0f; b.pbr = 1;
        if (n % 4 == 0) { for (uint32_t i = 0; i < vc; ++i) v[i * 8 + 1] = 0.08f * sinf(v[i * 8] * 9 + n * 0.1f) * cosf(v[i * 8 + 2] * 7); if (!InteropSetMesh(70, v.data(), vc, nullptr, 0, err)) ++bad; }
        if (n == 120) { InteropRemoveMesh(70); if (!InteropSetMesh(70, v.data(), vc, idx.data(), ic, err)) ++bad; }
        if (!frame(w, h)) { ++bad; if (bad < 3) printf("FAIL: stress frame %d: %s\n", n, err.c_str()); }
    }
    glFinish();
    Check(!bad && glGetError() == GL_NO_ERROR, "240 frames with changing sizes, meshes and effects");
    auto timed = [&](const char* what) {
        for (int i = 0; i < 3; ++i) frame(1920, 1080);
        glFinish();
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 60; ++i) { frame(1920, 1080); }
        glFinish();
        printf("GPU frame time %-34s %.2f ms\n", what, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 60.0);
    };
    a.subsurface = 0.0f; f.shadowLights = 0; f.occlusion = 0; f.reflections = 0; f.groundShadow = 0; f.bounceRays = 0; f.reflectionRays = 0; timed("no effects");
    a.subsurface = 0.5f; timed("+ subsurface scattering");
    f.shadowLights = 3; timed("+ shadows (3 lights)");
    if (InteropHasRayTracing()) { f.rayShadows = 1; timed("  the same shadows by rays (1 ray a light)"); f.rayShadows = 0; }
    f.occlusion = 1; timed("+ ambient occlusion");
    f.reflections = 1; timed("+ screen space reflections");
    if (InteropHasRayTracing()) { f.reflectionRays = 4; timed("+ ray traced reflections (4)"); f.smoothReflections = 1; timed("+ reflection smoothing"); f.halfReflections = 1; timed("  the same at half resolution"); f.halfReflections = 0; f.refineSamples = 64; timed("+ refinement"); f.refineSamples = 0; f.bounceRays = 4; timed("+ ray traced bounce light (4)"); }
    b.transmission = 1.0f; b.pbr = 1; b.roughness = 0.1f; f.refraction = 1; f.refractionRays = 0; timed("+ refraction (screen space)");
    if (InteropHasRayTracing()) { f.refractionRays = 4; timed("+ refraction, ray traced (4)"); }
    f.refraction = 0; b.transmission = 0; f.refractionRays = 0; f.post = PostEffects{}; f.post.antiAliasing = 1; timed("+ anti-aliasing");
    f.post.bloom = 0.5f; f.post.bloomThreshold = 1.0f; timed("+ bloom");
    f.post.depthOfField = 1.0f; f.post.bokeh = 1; timed("+ depth of field, bokeh");
    InteropClearMeshes();
    printf("stress checks done\n");
}

// Match Cycles: the lights against the formulas the renders were measured to follow, and the view transforms against
// pixels of renders made with the Sycles add-on (a surface giving off a known light).
static void MatchChecks(unsigned fbo, BindFn bindF) {
    const int w = 640, h = 360;
    std::string err;
    auto at = [&](float x, float y) { return Read(int((x * 0.5f + 0.5f) * w), int((y * 0.5f + 0.5f) * h)); };
    ViewFrame f{}; Identity(f.view); Identity(f.projection); f.width = w; f.height = h; f.environmentIntensity = 1.0f;
    f.projection[10] = -0.1f; f.post.toneMap = 2;
    EnvironmentData dark;
    const float black[3] = {0, 0, 0};
    ConstantEnvironment(black, dark);
    std::vector<EnvironmentImage> levels;
    for (const EnvironmentLevel& l : dark.specular) levels.push_back({l.width, l.height, l.rgb.data()});
    const EnvironmentImage behind{dark.background.width, dark.background.height, dark.background.rgb.data()};
    Check(InteropSetEnvironment(levels.data(), int(levels.size()), &dark.diffuse[0][0], behind, err), "a black sky uploads");
    const float quad[32] = {-1, -1, 0, 0, 0, 1, 0, 0,  1, -1, 0, 0, 0, 1, 1, 0,  1, 1, 0, 0, 0, 1, 1, 1,  -1, 1, 0, 0, 0, 1, 0, 1};
    const uint32_t two[6] = {0, 1, 2, 0, 2, 3};
    Check(InteropSetMesh(90, quad, 4, two, 6, err), "match quad uploads");
    DrawItem floor_ = Item(90, 188, 188, 188); floor_.pbr = 1; floor_.roughness = 1.0f; floor_.specularBias = -1.0f;   // albedo 0.503
    const double albedo = std::pow((188.0 / 255.0 + 0.055) / 1.055, 2.4), pi = 3.14159265358979;
    auto screen = [](double c) { c = c < 0 ? 0 : c > 1 ? 1 : c; return (c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - 0.055) * 255.0; };
    auto draw = [&](const DrawItem& item) {
        bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        glClearColor(0.2f, 0.3f, 0.4f, 1.0f); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const bool ok = InteropRender(f, {item}, err);
        if (!ok) printf("FAIL: %s\n", err.c_str());
        Check(ok, "match frame renders");
    };
    RenderLight base{};
    base.colour[0] = base.colour[1] = base.colour[2] = 1.0f;
    base.matrix[0] = base.matrix[5] = base.matrix[10] = base.matrix[15] = 1.0f;
    base.matrix[14] = 1.0f;   // one unit above the surface, shining down on it
    base.spreadDegrees = 180.0f; base.radius = 0.05f;
    const float points[4][2] = {{0.0f, 0.0f}, {0.469f, 0.0f}, {0.8f, 0.0f}, {0.5f, 0.6f}};
    // irradiance at (x, y) on the surface
    auto light = [&](const char* name, const RenderLight& l, auto expected) {
        f.lights = {ToViewportLight(l)};
        draw(floor_);
        for (const auto& p : points) {
            const double x = (int((p[0] * 0.5f + 0.5f) * w) + 0.5) / w * 2 - 1, y = (int((p[1] * 0.5f + 0.5f) * h) + 0.5) / h * 2 - 1;
            const double want = screen(albedo * expected(x, y) / pi);
            const int got = at(p[0], p[1]).c[0];
            char what[200];
            snprintf(what, sizeof what, "%s at %.2f %.2f: %d, expected %.0f", name, p[0], p[1], got, want);
            Check(std::abs(got - want) <= 3.0, what);
        }
    };
    {
        RenderLight l = base; l.kind = kRenderSun; l.power = 2.5f;
        light("sun", l, [&](double, double) { return 2.5; });
        l = base; l.kind = kRenderPoint; l.power = 30.0f;
        light("point light", l, [&](double x, double y) { return 30.0 / (4 * pi) * std::pow(1.0 + x * x + y * y, -1.5); });
        l.kind = kRenderSpot; l.spotDegrees = 60.0f; l.spotBlend = 0.5f;
        light("spot", l, [&](double x, double y) {
            const double along = 1.0 / std::sqrt(1.0 + x * x + y * y), edge = std::cos(pi / 6);
            double t = (along - edge) / ((1 - edge) * 0.5); t = t < 0 ? 0 : t > 1 ? 1 : t;
            return 30.0 / (4 * pi) * along * along * along * t * t * (3 - 2 * t);
        });
    }
    // area lights: added up over the glowing surface, each part giving off P / (pi A) as a matt surface does
    auto area = [&](double power, double sx, double sy, bool ellipse, double spread) {
        return [=](double x, double y) {
            const int n = 300;
            const double size = ellipse ? pi * sx * sy / 4 : sx * sy, half = spread * pi / 360, tanHalf = std::tan(half);
            double sum = 0;
            for (int i = 0; i < n; ++i)
                for (int j = 0; j < n; ++j) {
                    const double u = (i + 0.5) / n - 0.5, v = (j + 0.5) / n - 0.5;
                    if (ellipse && u * u + v * v > 0.25) continue;
                    const double dx = u * sx - x, dy = v * sy - y, apart = dx * dx + dy * dy + 1.0, cosine = 1.0 / std::sqrt(apart);
                    double narrow = 1.0;
                    if (spread < 180) narrow = (std::max)((tanHalf - std::sqrt(1 - cosine * cosine) / cosine) / (tanHalf - half), 0.0);
                    sum += cosine * cosine / apart * narrow;
                }
            return power / (pi * size) * sum * sx * sy / (double(n) * n);
        };
    };
    {
        RenderLight l = base; l.kind = kRenderArea; l.power = 10.0f; l.width = 1.0f; l.height = 1.0f;
        light("square area light", l, area(10, 1, 1, false, 180));
        l.width = 1.6f; l.height = 0.3f;
        light("long area light", l, area(10, 1.6, 0.3, false, 180));
        l.width = l.height = 1.0f; l.ellipse = 1;
        light("disc area light", l, area(10, 1, 1, true, 180));
        l.ellipse = 0; l.width = l.height = 0.25f; l.spreadDegrees = 120.0f; l.power = 5.0f;
        light("area light with a narrower spread", l, area(5, 0.25, 0.25, false, 120));
        l.matrix[10] = -1.0f; l.matrix[0] = -1.0f;   // turned away
        f.lights[0] = ToViewportLight(l);
        draw(floor_);
        Check(at(0.0f, 0.0f).c[0] <= 1, "an area light lights one side only");
    }
    {   // many lights: 40 small lamps just above the lower part of the floor, culled by tiles of the screen and not; the upper part,
        // where the lamps would be if a tile were looked up the wrong way up, stays dark
        const float height = 0.01f, level = 6e-5f;   // about 0.3 under a lamp (linear), left out 0.25 away
        f.lights.clear();
        for (int row = 0; row < 5; ++row)
            for (int column = 0; column < 8; ++column) {
                SceneLight lamp{0, {level, level, level}, {-0.875f + 0.25f * column, -0.875f + 0.25f * row, height}, {0, 0, -1}, 0};
                lamp.physical = 1;
                f.lights.push_back(lamp);
            }
        f.lightCulling = 0;
        draw(floor_);
        std::vector<Px> all;
        const float spots[5][2] = {{-0.875f, -0.875f}, {0.625f, -0.375f}, {0.125f, 0.125f}, {-0.75f, -0.5f}, {0.375f, 0.0f}};
        for (const auto& s : spots) all.push_back(at(s[0], s[1]));
        const Px upper = at(-0.375f, 0.625f);
        f.lightCulling = 1;
        draw(floor_);
        bool same = true;
        for (size_t i = 0; i < all.size(); ++i) same = same && std::abs(int(at(spots[i][0], spots[i][1]).c[0]) - int(all[i].c[0])) <= 3;
        Check(all[0].c[0] > 100 && all[2].c[0] > 100, "the 1st and the 37th of 40 lights light the floor under them");
        Check(same, "culled by tiles, many lights light as they do without culling");
        Check(upper.c[0] <= 3 && at(-0.375f, 0.625f).c[0] <= 3, "where no lamp is, the floor stays dark, culled or not");
    }
    f.lights.clear();
    // a sky with a small, very bright lamp in it, as in photographed surroundings: traced bounce light, with nothing in
    // the way, has to give the surface as much as the plain environment lighting does, and that what the sky holds
    {
        EnvironmentLevel sky{1024, 512, std::vector<float>(size_t(1024) * 512 * 3, 0.1f)};
        const double toLamp[3] = {0.5, 0.5, std::sqrt(0.5)};
        double arriving = 0;   // irradiance on the surface, which faces +Z
        for (int y = 0; y < sky.height; ++y)
            for (int x = 0; x < sky.width; ++x) {
                const double phi = ((x + 0.5) / sky.width - 0.5) * 2 * pi, theta = (y + 0.5) / sky.height * pi, s = std::sin(theta);
                const double d[3] = {s * std::sin(phi), std::cos(theta), -s * std::cos(phi)};
                float* texel = &sky.rgb[(size_t(y) * sky.width + x) * 3];
                if (d[0] * toLamp[0] + d[1] * toLamp[1] + d[2] * toLamp[2] > std::cos(2.0 * pi / 180)) texel[0] = texel[1] = texel[2] = 5000.0f;
                if (d[2] > 0) arriving += texel[0] * d[2] * s * (2 * pi / sky.width) * (pi / sky.height);
            }
        EnvironmentData lit;
        PrepareEnvironment(sky, lit);
        std::vector<EnvironmentImage> blurred;
        for (const EnvironmentLevel& l : lit.specular) blurred.push_back({l.width, l.height, l.rgb.data()});
        const EnvironmentImage seen{lit.background.width, lit.background.height, lit.background.rgb.data()};
        Check(InteropSetEnvironment(blurred.data(), int(blurred.size()), &lit.diffuse[0][0], seen, err), "the sky with a lamp uploads");
        f.post.toneMap = 2; f.exposure = -3.0f; f.showBackground = 0;
        draw(floor_);
        const int plain = at(0.0f, 0.0f).c[0];
        const double want = screen(albedo * arriving / pi / 8);
        printf("bright lamp in the sky: %d, the sky holds %.0f", plain, want);
        Check(std::abs(plain - want) <= 12, "environment lighting gives what the sky holds");
        if (InteropHasRayTracing()) {
            f.bounceRays = 8; f.bounceStrength = 1.0f; draw(floor_);
            const int traced = at(0.0f, 0.0f).c[0];
            printf(", with traced bounce light %d", traced);
            Check(std::abs(traced - plain) <= 4, "traced bounce light keeps the brightness of a sky with a bright lamp");
            f.bounceRays = 0;
            // the lamp as a light of its own, casting a shadow: a small square hangs between it and the middle of the surface
            double fromLamps = 0;
            for (size_t i = 0; i + 8 <= lit.lamps.size(); i += 8) fromLamps += lit.lamps[i + 6] > 0 ? lit.lamps[i + 4] * (std::max)(0.0f, lit.lamps[i + 2]) : 0;
            Check(lit.lamps.size() >= 8 * 8 && lit.lamps.size() <= 32 * 8 && std::abs(fromLamps - arriving / pi) < 0.2 * arriving / pi, "the lamp becomes lights that hold its brightness");
            InteropSetSkyLights(lit.lamps.data(), int(lit.lamps.size() / 8), &lit.rest[0][0], lit.lampThreshold);
            const float over = 0.4f * 0.5f / std::sqrt(0.5f), half = 0.12f;   // where the line to the lamp passes at height 0.4
            const float square[32] = {over - half, over - half, 0.4f, 0, 0, 1, 0, 0,  over + half, over - half, 0.4f, 0, 0, 1, 1, 0,
                                      over + half, over + half, 0.4f, 0, 0, 1, 1, 1,  over - half, over + half, 0.4f, 0, 0, 1, 0, 1};
            Check(InteropSetMesh(91, square, 4, two, 6, err), "the square uploads");
            const DrawItem hanging = Item(91, 0, 0, 0);
            auto both = [&] {
                bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                Check(InteropRender(f, {floor_, hanging}, err), "sky shadow frame renders");
            };
            for (int rays = 0; rays <= 8; rays += 8) {
                f.bounceRays = rays;
                f.skyShadows = 0; both();
                const int without = at(0.0f, 0.0f).c[0];
                f.skyShadows = 32; both();
                const int shaded = at(0.0f, 0.0f).c[0], open = at(-0.6f, -0.6f).c[0];
                printf("\nsky shadows (bounce rays %d): in the open %d (want %.0f), under the square %d, without sky shadows %d", rays, open, want, shaded, without);
                Check(std::abs(open - plain) <= 5, "sky shadows leave the brightness in the open as it was");
                Check(shaded < plain / 3, "something in the lamp's way casts its shadow");
            }
            // the sky turned: the shadow goes where the lamp went
            const float turn = 0.5f, cs = std::cos(turn), sn = std::sin(turn);
            const float lamp[3] = {cs * 0.5f - sn * std::sqrt(0.5f), 0.5f, cs * std::sqrt(0.5f) + sn * 0.5f};
            const float px = 0.4f * lamp[0] / lamp[2], py = 0.4f * lamp[1] / lamp[2];
            const float moved[32] = {px - half, py - half, 0.4f, 0, 0, 1, 0, 0,  px + half, py - half, 0.4f, 0, 0, 1, 1, 0,
                                     px + half, py + half, 0.4f, 0, 0, 1, 1, 1,  px - half, py + half, 0.4f, 0, 0, 1, 0, 1};
            f.environmentRotation = turn; f.skyShadows = 32; f.bounceRays = 0;
            Check(InteropSetMesh(91, moved, 4, nullptr, 0, err), "the square moves");
            both();
            const int followed = at(0.0f, 0.0f).c[0];
            Check(InteropSetMesh(91, square, 4, nullptr, 0, err), "the square moves back");
            both();
            const int missed = at(0.0f, 0.0f).c[0];
            printf(", turned sky: under the moved square %d, with the square left behind %d", followed, missed);
            Check(followed < plain / 3 && missed > followed * 3, "a turned sky turns its shadows");
            f.environmentRotation = 0.0f;
            InteropRemoveMesh(91);
            f.bounceRays = 0; f.skyShadows = 0;
        }
        printf("\n");
        f.exposure = 0.0f; f.showBackground = 1;
        Check(InteropSetEnvironment(levels.data(), int(levels.size()), &dark.diffuse[0][0], behind, err), "the black sky is back");
    }
    // view transforms
    const std::wstring sycles = std::wstring(_wgetenv(L"USERPROFILE") ? _wgetenv(L"USERPROFILE") : L"") + L"\\Autodesk\\Softimage_2015_SP2\\Addons\\Sycles_v2\\";
    const std::wstring library = sycles + L"Application\\Plugins\\bin\\nt-x86-64\\OpenColorIO_2_3.dll", config = sycles + L"Data\\colormanagement\\config.ocio";
    if (GetFileAttributesW(config.c_str()) == INVALID_FILE_ATTRIBUTES) printf("Sycles is not installed: view transforms not checked\n");
    else {
        struct Sample { int view, look; float gamma, stops, light[3]; int rendered[3]; };
        const Sample samples[] = {
            {2, 0, 1, 0, {0.18f, 0.18f, 0.18f}, {118, 118, 118}}, {2, 0, 1, 0, {1, 1, 1}, {197, 197, 197}}, {2, 0, 1, 0, {2, 0.5f, 0.1f}, {230, 168, 133}}, {2, 0, 1, 0, {0.02f, 0.2f, 4}, {141, 171, 246}},
            {3, 0, 1, 0, {0.18f, 0.18f, 0.18f}, {128, 128, 128}}, {3, 0, 1, 0, {1, 1, 1}, {206, 206, 206}}, {3, 0, 1, 0, {2, 0.5f, 0.1f}, {228, 177, 99}}, {3, 0, 1, 0, {0.02f, 0.2f, 4}, {40, 133, 243}},
            {1, 0, 1, 0, {0.18f, 0.18f, 0.18f}, {105, 105, 105}}, {1, 0, 1, 0, {1, 1, 1}, {239, 239, 239}}, {1, 0, 1, 0, {2, 0.5f, 0.1f}, {251, 154, 109}}, {1, 0, 1, 0, {0.02f, 0.2f, 4}, {150, 157, 254}},
            {0, 0, 1, 0, {2, 0.5f, 0.1f}, {255, 188, 89}},
            {2, 0, 1, 2, {0.18f, 0.3f, 0.05f}, {185, 201, 147}}, {2, 1, 1, 2, {0.18f, 0.3f, 0.05f}, {205, 221, 169}}, {0, 0, 1.5f, 2, {0.18f, 0.3f, 0.05f}, {232, 255, 157}}};
        DrawItem lamp = Item(90, 0, 0, 0); lamp.pbr = 1; lamp.roughness = 1.0f; lamp.specularBias = -1.0f;
        std::vector<float> table;
        int made[3] = {-1, -1, -1};
        for (const Sample& s : samples) {
            std::string names;
            if (s.view != made[0] || s.look != made[1] || int(s.gamma * 10) != made[2]) {
                const bool ok = BakeColourTable(library, config, ColourView{0, s.view, s.look, s.gamma}, table, names, err) && InteropSetColourTable(table.data(), kColourTableSize, err);
                if (!ok) { printf("FAIL: colour table: %s\n", err.c_str()); Check(false, "the colour table is made"); break; }
                printf("colour table: %s\n", names.c_str());
                made[0] = s.view; made[1] = s.look; made[2] = int(s.gamma * 10);
            }
            f.post.toneMap = 3; f.exposure = s.stops;
            for (int k = 0; k < 3; ++k) lamp.emission[k] = s.light[k];
            draw(lamp);
            const Px p = at(0.0f, 0.0f);
            char what[220];
            snprintf(what, sizeof what, "view %d look %d, light %.2f %.2f %.2f: %d %d %d, the render has %d %d %d", s.view, s.look, s.light[0], s.light[1], s.light[2], p.c[0], p.c[1], p.c[2], s.rendered[0], s.rendered[1], s.rendered[2]);
            bool close = true;
            for (int k = 0; k < 3; ++k) close = close && std::abs(int(p.c[k]) - s.rendered[k]) <= 3;
            Check(close, what);
        }
    }
    f.post.toneMap = 0; f.exposure = 0.0f;
    InteropClearEnvironment();
    InteropClearMeshes();
    printf("match checks done\n");
}

// A ViewFrame holds a std::vector, so a copy carries its members but not padding bytes between them, while the frame's bytes are
// hashed to tell whether a still view's average or the temporal one carries on (Signature, TemporalSettings): any padding would
// start them over at random. Two frames copied into differently filled memory must agree in every byte but the vector's.
static void CheckFramePadding() {
    alignas(ViewFrame) unsigned char a[sizeof(ViewFrame)], b[sizeof(ViewFrame)];
    std::memset(a, 0xAA, sizeof a); std::memset(b, 0x55, sizeof b);
    ViewFrame* first = new (a) ViewFrame{};
    ViewFrame* copy = new (b) ViewFrame(*first);
    const size_t lo = offsetof(ViewFrame, lights), hi = lo + sizeof first->lights;
    int differ = 0;
    for (size_t i = 0; i < sizeof(ViewFrame); ++i) if ((i < lo || i >= hi) && a[i] != b[i]) ++differ;
    if (differ) printf("  ViewFrame has %d padding bytes: fill them with members\n", differ);
    Check(differ == 0, "a copied frame has the same bytes (ViewFrame has no padding)");
    copy->~ViewFrame(); first->~ViewFrame();
}

int main(int argc, char** argv) {
    CheckFramePadding();
    int frames = 300;
    bool validate = true;   // the Khronos layer with synchronization validation, where the Vulkan SDK installed it (--no-validation: off)
    for (int i = 1; i + 1 < argc; ++i) if (!strcmp(argv[i], "--frames")) frames = atoi(argv[i + 1]);
    for (int i = 1; i < argc; ++i) if (!strcmp(argv[i], "--no-validation")) validate = false;
    if (validate) InteropRequestValidation();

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
    InteropSetGpuTiming(true);   // timestamps after each pass, through every check below (the validation layer sees them too)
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
    printf("frames not rendered (picture unchanged)  %d\n", InteropSkippedFrames());
    if (!InteropPinnedNote().empty()) printf("%s\n", InteropPinnedNote().c_str());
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
    EffectChecks(fbo[0], bindF);
    MatchChecks(fbo[0], bindF);
    StressChecks(fbo[0], bindF);
    DisplaceChecks(fbo[0], bindF);
    LayerChecks(fbo[0], bindF);
    VertexColourChecks(fbo[0], bindF);
    PrecisionChecks(fbo[0], bindF);
    VolumeChecks(fbo[0], bindF);
    InstanceChecks(fbo[0], bindF);
    {   // XsiVkStats' GPU times: every rendered frame was timed (unless the queue has no timestamps)
        const std::string times = InteropGpuTimes();
        printf("%s", times.c_str());
        Check(times.find("no timestamps") != std::string::npos || times.find("GPU time per pass, average") == 0, "GPU timing reports the passes");
        InteropSetGpuTiming(false);
    }
    InteropShutdown();
    printf("%s\n", InteropValidationNote().c_str());
    std::vector<std::string> said;
    const int complaints = InteropValidationCount(&said);
    for (const std::string& line : said) printf("  %s\n", line.c_str());
    if (complaints > int(said.size())) printf("  ... %d more\n", complaints - int(said.size()));
    printf("validation warnings and errors  %d\n", complaints);
    Check(!complaints, "the validation layer has nothing to say (warnings and errors, synchronization included)");
    wglMakeCurrent(nullptr, nullptr); wglDeleteContext(rc); ReleaseDC(wnd, dc); DestroyWindow(wnd);
    printf(g_failures ? "interop test FAILED\n" : "interop test OK\n");
    return g_failures ? 1 : 0;
}
