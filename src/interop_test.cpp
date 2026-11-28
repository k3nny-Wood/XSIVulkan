// Standalone check of spikes 2 and 3 outside Softimage, in the same kind of context its viewer creates
// (legacy wglCreateContext). Renders into a GL framebuffer object and verifies pixels.
//   interop_test.exe [--frames N]
#include "gl_api.h"
#include "interop.h"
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
    const float v[18] = {ax, ay, z, nx, 0, nz, bx, by, z, nx, 0, nz, cx, cy, z, nx, 0, nz};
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
    const float upper[18] = {-0.9f, 0.9f, 0, 0, 0, 1, 0.9f, 0.9f, 0, 0, 0, 1, 0.9f, -0.9f, 0, 0, 0, 1};
    Check(InteropSetMesh(10, upper, 3, nullptr, 0, err), "vertices update without new triangles");
    draw({Item(10, 200, 0, 0)});
    Check(Near(at(0.5f, 0.5f), 200, 0, 0) && Near(at(-0.5f, -0.5f), 51, 77, 102), "the updated vertices are drawn");
    const uint32_t bad[3] = {0, 1, 7};
    Check(!InteropSetMesh(12, upper, 3, bad, 3, err), "an out-of-range index is refused");
    InteropRemoveMesh(10);
    draw({Item(10, 200, 0, 0)});
    Check(Near(at(0.5f, 0.5f), 51, 77, 102), "a removed mesh is no longer drawn");
    InteropClearMeshes();
    printf("mesh checks done\n");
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
    InteropShutdown();
    wglMakeCurrent(nullptr, nullptr); wglDeleteContext(rc); ReleaseDC(wnd, dc); DestroyWindow(wnd);
    printf(g_failures ? "interop test FAILED\n" : "interop test OK\n");
    return g_failures ? 1 : 0;
}
