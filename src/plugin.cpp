// Softimage add-on: a Vulkan viewport.
//   "XsiVkAudit"  display callback: once per session, writes the viewport's OpenGL report
//   "XsiVulkan"   custom view mode (Realtime Shaders menu): the scene's polygon meshes drawn by Vulkan, composited with
//                 depth into XSI's frame, then XSI's own wireframe for selected and non-mesh objects
#include <windows.h>
#include <xsi_application.h>
#include <xsi_context.h>
#include <xsi_decl.h>
#include <xsi_graphicsequencer.h>
#include <xsi_graphicsequencercontext.h>
#include <xsi_pluginregistrar.h>
#include <xsi_status.h>
#include "gl_api.h"
#include "interop.h"
#include "scene_mirror.h"
#include "scene_timing.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#define PLUGIN_EXPORT extern "C" __declspec(dllexport)

void Report(const std::string& text, bool append);   // defined below; shared with scene_timing.cpp

namespace {

bool g_audited = false, g_failed = false, g_reported = false;

void Log(const std::string& s, XSI::siSeverityType sev = XSI::siInfoMsg) {
    XSI::Application().LogMessage(XSI::CString(("[XsiVulkan] " + s).c_str()), sev);
}

std::string ReportPath() {
    char dir[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, dir);
    return std::string(dir) + "xsivk_report.txt";
}


// Camera moves change camera and view parameters all the time and leave the geometry alone.
bool OnlyViewChange(XSI::CRef& event) {
    XSI::Context ctx(event);
    const XSI::CRef object = ctx.GetAttribute(L"Object");
    if (!object.IsValid()) return false;
    std::string name = object.GetAsText().GetAsciiString();
    std::transform(name.begin(), name.end(), name.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
    return name.find("camera") != std::string::npos || name.find("camdisp") != std::string::npos || name.compare(0, 5, "views") == 0;
}

}  // namespace

void Report(const std::string& text, bool append) {
    FILE* f = nullptr;
    if (fopen_s(&f, ReportPath().c_str(), append ? "a" : "w") == 0 && f) { fputs(text.c_str(), f); fclose(f); }
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) if (line.size() < 400) Log(line);   // the long extension list stays in the file
}

PLUGIN_EXPORT XSI::CStatus XSILoadPlugin(XSI::PluginRegistrar& reg) {
    reg.PutAuthor(L"XsiVulkanViewport");
    reg.PutName(L"XsiVulkanViewport");
    reg.PutVersion(0, 1);
    reg.RegisterDisplayCallback(L"XsiVkAudit");
    reg.RegisterDisplayPass(L"XsiVulkan");
    reg.RegisterCommand(L"XsiVkSceneTiming", L"XsiVkSceneTiming");
    reg.RegisterCommand(L"XsiVkLiveTiming", L"XsiVkLiveTiming");
    reg.RegisterEvent(L"XsiVkValue", XSI::siOnValueChange);
    reg.RegisterEvent(L"XsiVkTime", XSI::siOnTimeChange);
    reg.RegisterEvent(L"XsiVkAdded", XSI::siOnObjectAdded);
    reg.RegisterEvent(L"XsiVkRemoved", XSI::siOnObjectRemoved);
    reg.RegisterEvent(L"XsiVkSceneOpened", XSI::siOnEndSceneOpen);
    reg.RegisterEvent(L"XsiVkNewScene", XSI::siOnEndNewScene);
    reg.RegisterCommand(L"XsiVkRefresh", L"XsiVkRefresh");
    reg.RegisterCommand(L"XsiVkTrace", L"XsiVkTrace");
    return XSI::CStatus::OK;
}

PLUGIN_EXPORT XSI::CStatus XSIUnloadPlugin(const XSI::PluginRegistrar&) {
    MirrorReset();
    InteropShutdown();
    return XSI::CStatus::OK;
}

// ---- spike 2: what does the viewport's context offer? ----
PLUGIN_EXPORT void XsiVkAudit_Init(XSI::CRef ref, LPVOID*) {
    XSI::GraphicSequencerContext ctx = ref;
    XSI::CGraphicSequencer seq = ctx.GetGraphicSequencer();
    seq.RegisterDisplayCallback(L"XsiVkAudit", 0, XSI::siPostBeginFrame, XSI::siAll, L"");
}

PLUGIN_EXPORT void XsiVkAudit_Execute(XSI::CRef, LPVOID*) {
    if (g_audited || !wglGetCurrentContext()) return;
    g_audited = true;
    Report("--- OpenGL audit of the Softimage viewport ---\n" + GlAudit(), true);   // appended: each XSI session has its own temp folder, and a view mode line may be there already
    Log("full report: " + ReportPath());
}

PLUGIN_EXPORT void XsiVkAudit_Term(XSI::CRef, LPVOID*) {}
PLUGIN_EXPORT void XsiVkAudit_InitInstance(XSI::CRef, LPVOID*) {}
PLUGIN_EXPORT void XsiVkAudit_TermInstance(XSI::CRef, LPVOID*) {}

// ---- spikes 3 and 4: custom view mode ----
PLUGIN_EXPORT void XsiVulkan_Init(XSI::CRef ref, LPVOID*) {
    XSI::GraphicSequencerContext ctx = ref;
    XSI::CGraphicSequencer seq = ctx.GetGraphicSequencer();
    // the view mode must carry the pass's own name: the menu lists the pass and switches to the mode of that name
    const XSI::CStatus st = seq.RegisterDisplayCallback(L"XsiVulkan", 0, XSI::siPass, XSI::siCustom, L"XsiVulkan");
    Report(std::string("view mode XsiVulkan registration: ") + (st == XSI::CStatus::OK ? "OK" : "FAILED") + "\n", true);
}

PLUGIN_EXPORT void XsiVulkan_Execute(XSI::CRef ref, LPVOID*) {
    XSI::GraphicSequencerContext ctx = ref;
    XSI::CGraphicSequencer seq = ctx.GetGraphicSequencer();

    if (!g_failed && wglGetCurrentContext()) {
        GLint vp[4] = {};
        GLfloat mv[16], pr[16];
        glGetIntegerv(GL_VIEWPORT, vp);
        glGetFloatv(GL_MODELVIEW_MATRIX, mv);
        glGetFloatv(GL_PROJECTION_MATRIX, pr);
        ViewFrame f{};
        std::memcpy(f.view, mv, sizeof mv);
        std::memcpy(f.projection, pr, sizeof pr);
        f.width = vp[2]; f.height = vp[3];

        // no clear here: whatever XSI has drawn into the frame before this pass (grid, background) stays
        std::vector<DrawItem> items;
        std::string err;
        const bool ok = MirrorSync(items, err) && InteropRender(f, items, err);
        if (!ok) { g_failed = true; Report("renderer FAILED: " + err + "\n", true); }
        else if (!g_reported) {
            g_reported = true;
            std::ostringstream o;
            o << "--- custom view mode ---\nVulkan device  " << InteropDeviceName() << "\nviewport       " << vp[0] << " " << vp[1] << " " << vp[2] << " " << vp[3] << "\n";
            Report(o.str(), true);
        }
    }
    LiveTimingFrame();
    // XSI's own drawing on top, hidden where a mesh is in front: selection highlight, nulls, curves, bones, cameras
    if (g_failed) seq.RenderSceneUsingMode(XSI::siWireframe, XSI::siRenderDefault);
    else {
        const XSI::CRefArray overlay = MirrorOverlayObjects();
        if (overlay.GetCount() > 0) seq.RenderListUsingMode(overlay, XSI::siWireframe);
    }
}

PLUGIN_EXPORT void XsiVulkan_Term(XSI::CRef, LPVOID*) {}
PLUGIN_EXPORT void XsiVulkan_InitInstance(XSI::CRef, LPVOID*) {}
PLUGIN_EXPORT void XsiVulkan_TermInstance(XSI::CRef, LPVOID*) {}

// ---- spike 5: reading the scene ----
PLUGIN_EXPORT XSI::CStatus XsiVkSceneTiming_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkSceneTiming_Execute(XSI::CRef&) { SceneTiming(); return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkLiveTiming_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkLiveTiming_Execute(XSI::CRef&) { LiveTimingToggle(); return XSI::CStatus::OK; }

// Command and event callbacks take CRef& (the host's own object). Declared by value, x64 makes the callee destroy it
// and XSI crashes afterwards. Display callbacks above really do take CRef by value, as in the SDK sample.
// Events mark the mirrored scene as changed (and are counted for the timing report); False lets the event carry on.
PLUGIN_EXPORT XSI::CStatus XsiVkValue_OnEvent(XSI::CRef& ctx) { CountEvent("value", ctx); if (!OnlyViewChange(ctx)) MirrorSceneChanged(); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkTime_OnEvent(XSI::CRef& ctx) { CountEvent("time", ctx); MirrorSceneChanged(); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkAdded_OnEvent(XSI::CRef& ctx) { CountEvent("added", ctx); MirrorSceneChanged(); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkRemoved_OnEvent(XSI::CRef& ctx) { CountEvent("removed", ctx); MirrorSceneChanged(); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkSceneOpened_OnEvent(XSI::CRef&) { MirrorReset(); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkNewScene_OnEvent(XSI::CRef&) { MirrorReset(); return XSI::CStatus::False; }

PLUGIN_EXPORT XSI::CStatus XsiVkRefresh_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkRefresh_Execute(XSI::CRef&) { g_failed = false; MirrorReset(); return XSI::CStatus::OK; }

PLUGIN_EXPORT XSI::CStatus XsiVkTrace_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkTrace_Execute(XSI::CRef&) { MirrorTraceToggle(); return XSI::CStatus::OK; }
