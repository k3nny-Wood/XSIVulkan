# Plan: Vulkan viewport mode for Softimage

Based on "Vulkan Viewport Mode for Softimage XSI: Implementation Plan" (Nov 28, 2026), with the review changes.

## Goal

A Graphic Sequencer viewport mode that renders the scene with a Vulkan engine and shows it inside XSI's
OpenGL viewport. Done means: lit PBR meshes at interactive rates; XSI selection, manipulators and wireframe
composite correctly including depth; edits update the view by themselves; shadows, image-based lighting, SSAO,
SSR, bloom and tone mapping.

## Phases

| Phase | Content | Exit | Estimate (weeks) |
|---|---|---|---|
| 0 | Spikes: toolchain, GL audit, interop, view mode and depth, **scene extraction cost** | all pass | 1-2 |
| 1 | Scene mirror: evaluated meshes, transforms, lights, camera, materials, visibility; dirty tracking; staged uploads | edits update the mirror; static scene costs near zero | 2-3 |
| 2 | Renderer core: PBR, shadows, IBL, HDR targets, glTF test harness without XSI | 60 fps standalone | 4-6 |
| 3 | Compositing in XSI: camera match, depth, resize, multi-viewport, device loss | correct overlays in 1 and 4 views | 2-4 |
| 4 | Render tree mapping, textures, fallback material; deformation by re-reading evaluated meshes | skinned textured character plays back | 4-8 |
| 5 | SSAO, SSR, bloom, soft shadows, TAA, tone mapping | toggles work; comparable to EEVEE | 3-5 |
| 6 | Profiling, settings page, packaging (.xsiaddon), GPU matrix | clean install works | 2-3 |

First milestone: all spikes, then one static mesh in the viewport with correct selection and manipulators.

## Changes from the review

- Add spike 5: time the extraction of a heavy deforming character during playback, and find out which changes
  actually notify the plug-in (edit events may not fire for animation or evaluated deformations).
- Share depth as an R32F colour image and write `gl_FragDepth` (implemented in the spike).
- Fallback order if interop fails: CPU read-back drawn with GL (keeps overlays), then a Custom Display Host.
- Match the Vulkan device to the GL context by device UUID, and restore GL state (both implemented).
- Test depth compositing with a multisampled viewport; force redraws for TAA; keep shared depth unjittered.
- Postpone GPU skinning until the evaluated-mesh path has been measured.
- Renderer: start from the ISX Vulkan renderer (G-buffer, lighting, AO, SSR, GI, subsurface, fog, bloom, tone
  mapping shaders exist) rather than Filament. It must be decoupled from ISX's scene data and made to export
  its output images. Expected total with reuse: roughly 3-5 months (a judgment, not a measurement).
- Limit material coverage for version one early.

## What earlier investigations say about the host

From `E:\CLAUDE PROJECTS\ISX\FINDINGS_XSI_UI_VIEWPORT.md` (static analysis; check each at run time):

- The viewer creates a legacy `wglCreateContext` context, double buffered, asking for 32-bit depth, with no
  multisample request in that path. Several modules create their own GL contexts, so GL objects are kept per
  context.
- Scene drawing is fixed-function GL with display lists and vertex arrays; the projection is set with
  `glFrustum` / `glOrtho`, so the matrices can be read from GL state inside the pass.
- Picking uses GL selection mode or an FBO/occlusion-query path, separate from display.
- Some 2D overlays are drawn with GDI, which does not depend on the depth buffer.

Other findings that will matter later, in `E:\CLAUDE PROJECTS\ISX` and `...\ISX\isx`:
`FINDINGS_XSI_RENDERTREE.md`, `FINDINGS_XSI_MATERIAL_MANAGER.md`, `FINDINGS_XSI_POLYGON_MATERIALS.md` (phase 4);
`FINDINGS_XSI_ANIMATION.md`, `FINDINGS_XSI_TOPOLOGY_JOURNAL.md`, `FINDINGS_XSI_CONSTRUCTION_MODES.md` (phase 1);
`FINDINGS_XSI_SUBDIVISION.md` (geometry approximation).

## SDK facts used

- `CGraphicSequencer` offers `RegisterViewportMode`, `RegisterViewportCallback`, `GetCamera`, `GetViewportSize`,
  `GetSceneDirtyFlag`. The spike uses the older `RegisterDisplayCallback`, which the SDK's own sample uses.
- I found no SDK example or bundled add-on that calls `RegisterViewportMode`.

## Open questions

- Which GL version and framebuffer format does the viewport really expose?
- Does a custom view mode keep XSI's selection outline and manipulators, and do they use the written depth?
- What triggers a redraw, and can the plug-in request one?
