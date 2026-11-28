// Keeps the renderer's copy of the scene's polygon meshes current.
#pragma once
#include <xsi_ref.h>
#include <string>
#include <vector>
#include "interop.h"

void MirrorSceneChanged();   // something in the scene changed: re-read at the next redraw
void MirrorReset();          // another scene: forget every mesh

// Called inside the view pass (GL context current). Fills the meshes to draw.
bool MirrorSync(std::vector<DrawItem>& items, std::string& err);

// Diagnostic: while on, each redraw whose selection or mesh state differs from the one before is written to the report.
void MirrorTraceToggle();

// What XSI should still draw itself, as wireframe: selected objects and everything that is not a polygon mesh.
XSI::CRefArray MirrorOverlayObjects();
