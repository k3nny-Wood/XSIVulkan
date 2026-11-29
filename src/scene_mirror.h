// Keeps the renderer's copy of the scene's polygon meshes current.
#pragma once
#include <xsi_ref.h>
#include <string>
#include <vector>
#include "interop.h"

// What changed decides how much is re-read at the next redraw.
enum MirrorChange {
    kTimeChanged = 1,    // the frame: meshes whose points moved
    kValueChanged = 2,   // a parameter: every visible mesh
    kListChanged = 4,    // objects added or removed: the list of objects too
};
void MirrorSceneChanged(MirrorChange what);
void MirrorReset();          // another scene: forget every mesh

// Called inside the view pass (GL context current). Fills the meshes to draw.
// `work` names what this redraw had to do: "rescan", "value", "time", "drag" or "idle".
bool MirrorSync(std::vector<DrawItem>& items, std::string& err, const char** work);

// Diagnostic: while on, each redraw whose selection or mesh state differs from the one before is written to the report.
void MirrorTraceToggle();

// The scene's lights, read at every redraw so that they can be dragged.
void MirrorLights(ViewFrame& frame);

// The environment: a Cycles background (Sycles add-on) if the scene has one, else the file set in the scene root's
// XsiVkEnvironment property. Loaded when the picture changes.
bool MirrorEnvironment(ViewFrame& frame, std::string& err);

// The scene's Cycles background (Sycles add-on), if it has one: its image ("" for a plain colour), strength and turn
// about Y in degrees.
bool MirrorBackgroundValues(std::wstring& file, double& strength, double& rotation);

// Shadows, occlusion, reflections and bounce light, from the scene root's XsiVkEffects property (defaults without it).
void MirrorEffects(ViewFrame& frame);

// Match Cycles (XsiVkEffects, on unless switched off; only when the scene renders with Cycles): called last, sets the
// exposure and view transform of the render's colour management. MirrorLights and MirrorEnvironment follow it too.
bool MirrorMatchCycles(ViewFrame& frame, std::string& err);

// What XSI should still draw itself, as wireframe: selected objects and everything that is not a polygon mesh.
XSI::CRefArray MirrorOverlayObjects();
