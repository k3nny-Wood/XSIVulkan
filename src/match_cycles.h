// The Sycles add-on's lights in the viewport's terms. The numbers were measured from its renders: see README.md.
#pragma once
#include "interop.h"

enum RenderLightKind { kRenderPoint, kRenderSun, kRenderSpot, kRenderArea };

struct RenderLight {
    RenderLightKind kind;
    float colour[3];       // linear
    float power;           // watts (point, spot, area); a sun: watts per square metre
    float matrix[16];      // the light object's, column major; it shines along -Z
    float radius;          // point, spot: the light's size
    float spotDegrees, spotBlend;        // spot: the whole cone angle, and the share of it that fades in
    float width, height;   // area: sides, along the object's X and Y before its scaling
    int ellipse;           // area: a disc or ellipse instead of a rectangle
    float spreadDegrees;   // area: 180 sends light everywhere in front
    int ies;               // point, spot: 1 + the place of its IES profile (InteropSetIes), 0 none
};

SceneLight ToViewportLight(const RenderLight& light);
