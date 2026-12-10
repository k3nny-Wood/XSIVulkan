// Draws the volume test scene (E:\softimage\genbuild\Scenes\volumetest.scn: an 8 unit cube with a Principled Volume, a sun and an
// area light inside it) through the viewport's own renderer, to compare with Cycles.
//   volume_match.exe out.rgba [key=value ...]      (the picture: width, height, then straight RGBA floats 0..1, as the host blends it)
#include "gl_api.h"
#include "interop.h"
#include "match_cycles.h"
#include "blackbody.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

typedef void(APIENTRY* GenFn)(GLsizei, GLuint*);
typedef void(APIENTRY* BindFn)(GLenum, GLuint);
typedef void(APIENTRY* StorageFn)(GLenum, GLenum, GLsizei, GLsizei);
typedef void(APIENTRY* AttachFn)(GLenum, GLenum, GLenum, GLuint);
template <class T> static T Get(const char* n) { return reinterpret_cast<T>(wglGetProcAddress(n)); }

static void Identity(float m[16]) { for (int i = 0; i < 16; ++i) m[i] = (i % 5) ? 0.0f : 1.0f; }

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: volume_match out.rgba [key=value ...]\n"); return 1; }
    std::map<std::string, float> opt = {{"density", 1.04f}, {"ar", 0.98f}, {"ag", 0.337f}, {"ab", 0.0f}, {"bbi", 1.56f}, {"temp", 1064.516f}, {"sun", 0.75f}, {"area", 3.6f},
                                        {"steps", 64}, {"res", 64}, {"exposure", 0.0f}, {"tone", 2}, {"cr", 0.5f}, {"cg", 0.5f}, {"cb", 0.5f}, {"g", 0.0f}, {"bb", 1.0f}, {"w", 640}, {"h", 360}};
    for (int i = 2; i < argc; ++i) { const char* e = strchr(argv[i], '='); if (e) opt[std::string(argv[i], size_t(e - argv[i]))] = float(atof(e + 1)); }
    const int w = int(opt["w"]), h = int(opt["h"]);

    WNDCLASSA wc{}; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "xsivk_match"; wc.style = CS_OWNDC;
    RegisterClassA(&wc);
    HWND wnd = CreateWindowA(wc.lpszClassName, "volume match", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, wc.hInstance, nullptr);
    HDC dc = GetDC(wnd);
    PIXELFORMATDESCRIPTOR pfd{}; pfd.nSize = sizeof pfd; pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER; pfd.cColorBits = 32; pfd.cDepthBits = 32;
    SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
    HGLRC rc = wglCreateContext(dc);
    if (!rc || !wglMakeCurrent(dc, rc)) { printf("FAIL: no OpenGL context\n"); return 1; }
    auto genF = Get<GenFn>("glGenFramebuffers"); auto bindF = Get<BindFn>("glBindFramebuffer");
    auto genR = Get<GenFn>("glGenRenderbuffers"); auto bindR = Get<BindFn>("glBindRenderbuffer");
    auto storage = Get<StorageFn>("glRenderbufferStorage"); auto attach = Get<AttachFn>("glFramebufferRenderbuffer");
    GLuint fbo, cb, db;
    genF(1, &fbo); bindF(GL_FRAMEBUFFER, fbo);
    genR(1, &cb); bindR(GL_RENDERBUFFER, cb); storage(GL_RENDERBUFFER, GL_RGBA8, w, h); attach(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, cb);
    genR(1, &db); bindR(GL_RENDERBUFFER, db); storage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h); attach(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, db);

    // the camera: its world matrix (columns X, Y, Z, position) from the scene; the view is its inverse
    const float X[3] = {-0.137790295820759f, 7.59218638912013e-09f, 0.990461424982128f}, Y[3] = {5.36914033736709e-03f, 0.999985307103987f, 7.46932515143122e-04f},
                Z[3] = {-0.990446872229735f, 5.42084644169735e-03f, -0.137788271323034f}, T[3] = {-27.7179275987833f, 0.277012886179595f, -3.89544119527101f};
    ViewFrame f{};
    Identity(f.view);
    const float* axes[3] = {X, Y, Z};
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) f.view[c * 4 + r] = axes[r][c];   // row r of the view: the camera axis r
        f.view[12 + c] = -(axes[c][0] * T[0] + axes[c][1] * T[1] + axes[c][2] * T[2]);
    }
    const float hfov = 53.638f * 3.14159265f / 180.0f, aspect = float(w) / float(h), near_ = 0.1f, far_ = 1000.0f;
    memset(f.projection, 0, sizeof f.projection);
    f.projection[0] = 1.0f / std::tan(hfov / 2); f.projection[5] = f.projection[0] * aspect;
    f.projection[10] = -(far_ + near_) / (far_ - near_); f.projection[11] = -1.0f; f.projection[14] = -2 * far_ * near_ / (far_ - near_);
    f.width = w; f.height = h;
    f.exposure = opt["exposure"]; f.post.toneMap = int(opt["tone"]);

    RenderLight sun{}, area{};
    sun.kind = kRenderSun; sun.colour[0] = sun.colour[1] = sun.colour[2] = 1.0f; sun.power = opt["sun"];
    const float sm[16] = {0.788675134594813f, -0.211324865405187f, -0.577350269189626f, 0,  -0.211324865405187f, 0.788675134594813f, -0.577350269189626f, 0,
                          0.577350269189626f, 0.577350269189626f, 0.577350269189626f, 0,  1, 1, 1, 1};
    memcpy(sun.matrix, sm, sizeof sm);
    area.kind = kRenderArea; area.colour[0] = area.colour[1] = area.colour[2] = opt["area"]; area.power = 250.0f; area.width = area.height = 1.0f; area.spreadDegrees = 180.0f;
    Identity(area.matrix); area.matrix[14] = 2.86643272216018f;
    f.lightCount = 2;
    f.lights[0] = ToViewportLight(sun); f.lights[1] = ToViewportLight(area);

    VolumeItem v{};
    Identity(v.model);
    for (int k = 0; k < 3; ++k) { v.low[k] = -4.0f; v.high[k] = 4.0f; v.emission[k] = 1.0f; }
    v.colour[0] = opt["cr"]; v.colour[1] = opt["cg"]; v.colour[2] = opt["cb"];
    v.density = opt["density"]; v.anisotropy = opt["g"]; v.emissionStrength = 0.0f;
    v.absorptionColour[0] = opt["ar"]; v.absorptionColour[1] = opt["ag"]; v.absorptionColour[2] = opt["ab"];
    {   // Cycles' blackbody (see scene_mirror.cpp BlackbodyColour); the table for 965..1167 K is index 1, 800..965 index 0
        const float t = opt["temp"], bb = opt["bbi"];
        const float t4 = t * t * t * t, sigma = 5.670373e-8f * 1e-6f / 3.14159265f, intensity = sigma * (1.0f + (t4 - 1.0f) * bb);
        float col[3];
        BlackbodyColour(t, col);
        for (int k = 0; k < 3; ++k) v.blackbody[k] = (std::max)(col[k], 0.0f) * intensity * opt["bb"];
        printf("blackbody %.5f %.5f %.5f\n", v.blackbody[0], v.blackbody[1], v.blackbody[2]);
    }
    std::vector<float> density(1, 1.0f);
    // a rendering step needs a mesh to draw over: a speck far behind everything
    std::string err;
    const float tri[24] = {0, 0, -900, 0, 0, 1, 0, 0,  0.001f, 0, -900, 0, 0, 1, 0, 0,  0, 0.001f, -900, 0, 0, 1, 0, 0};
    const uint32_t idx[3] = {0, 1, 2};
    InteropSetMesh(1, tri, 3, idx, 3, err);
    InteropSetVolumeSteps(int(opt["steps"]));
    InteropSetVolumes({v});
    DrawItem d{}; d.mesh = 1; Identity(d.model); d.color[0] = d.color[1] = d.color[2] = 0.5f; d.color[3] = 1.0f;
    bindF(GL_FRAMEBUFFER, fbo); glViewport(0, 0, w, h);
    glDisable(GL_BLEND); glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 0); glClearDepth(1.0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (!InteropRender(f, {d}, err)) { printf("FAIL: %s\n", err.c_str()); return 1; }
    std::vector<unsigned char> px(size_t(w) * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    FILE* out = fopen(argv[1], "wb");
    fwrite(&w, 4, 1, out); fwrite(&h, 4, 1, out);
    for (int y = h - 1; y >= 0; --y) fwrite(&px[size_t(y) * w * 4], 1, size_t(w) * 4, out);   // top row first
    fclose(out);
    InteropShutdown();
    printf("wrote %s\n", argv[1]);
    return 0;
}
