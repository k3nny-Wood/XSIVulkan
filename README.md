# XSI Vulkan Viewport

A Softimage 2015 SP2 add-on that renders a viewport with Vulkan and composites it into XSI's own OpenGL
viewport, so XSI keeps drawing its selection, manipulators and overlays. Separate from ISX.

Current stage: Phase 0 spikes done; **first mesh renderer** built (Phases 1-3 in a basic form). The plan and the changes to it are in [docs/PLAN.md](docs/PLAN.md).

## Layout

| Path | Contents |
|---|---|
| `src/interop.*` | Vulkan device matched to the GL context, shared colour and depth images, semaphores, composite quad |
| `src/gl_api.*` | OpenGL entry points and the context report |
| `src/plugin.cpp` | Softimage add-on: context audit, the `XsiVulkan` view mode, events and commands |
| `src/scene_mirror.*` | Copies the scene's polygon meshes into the renderer and keeps them current |
| `src/xsi_definitions.cpp` | The "Vulkan PBR" Render Tree node and the environment settings property |
| `src/raytrace.inc` | Acceleration structures for the ray traced effects |
| `src/environment.*` | Reads .hdr panoramas and prepares diffuse and specular environment light |
| `src/scene_timing.*` | Spike 5: timing of geometry reads and counting of scene events |
| `src/interop_test.cpp` | Standalone pixel-checked test, no Softimage needed |
| `shaders/`, `tools/mkshaders.py` | GLSL and the SPIR-V generator (`src/spirv.h`) |
| `third_party/vulkan` | Khronos headers (Apache-2.0); `vulkan-1.dll` is loaded at run time |
| `workgroup/` | Build output, laid out as a Softimage workgroup |

No Autodesk SDK files are copied into this folder. The build reads the installed SDK.

## Build and test

Needs Visual Studio 2022 and the Softimage 2015 SP2 SDK (`XSISDK_ROOT` overrides the default location).

    .\build.bat
    build\interop_test.exe

After editing a shader: `python tools/mkshaders.py`.

## Try it in Softimage

1. Connect this project's `workgroup` folder, then restart Softimage. The Plug-in Manager's **Connect** dialog
   fails on this install, so use the Script Editor (Python):
   `Application.AddWorkgroup(r"E:\CLAUDE PROJECTS\XSI_VulkanViewport\workgroup")`
2. In the Plug-in Manager, check that **XsiVulkanViewport** is listed as loaded.
3. Look at any 3D view. The first redraw writes the context report to `%TEMP%\XSI_Temp_<process id>\xsivk_report.txt` (also logged
   in the script editor).
4. In a viewport's display mode menu choose **Realtime Shaders > XsiVulkan**. Create a cube and orbit the camera.

Expected in step 4: polygon meshes drawn grey and lit from the camera, on top of XSI's grid; selected objects with
XSI's wireframe highlight; manipulators, nulls, curves, bones and cameras drawn by XSI.

## Shadows, occlusion, reflections and bounce light

`Application.XsiVkEffectsSettings()` adds and opens the settings on the scene root. All are on by default except the
ground shadow.

- **Shadows:** shadow maps for the first lights (a point light uses six of the eight maps), soft edges, and an optional
  ground shadow that darkens the background or HDR picture below the scene.
- **Ambient occlusion:** screen space.
- **Bounce light:** ray traced (ray queries), traced at half resolution and filtered; replaces the ambient light, so it
  includes occlusion and the colour reflected by nearby surfaces.
- **Reflections (PBR materials):** ray traced; screen space reflections when ray tracing is off or unavailable.
- Hit surfaces in reflections and bounce light are simplified: base texture and colour, diffuse lighting with traced
  shadows. Noise shows with few rays; the picture does not accumulate over frames.

## PBR materials and HDR lighting

- **Node:** in the Render Tree, create **XsiVulkan > Vulkan PBR** and connect its output to the material's **Surface**.
  Connect Image nodes to Albedo, Roughness, Metallic, Normal map, Ambient occlusion and Displacement; a value is used
  where nothing is connected. Data maps are read from the red channel.
- **Displacement** is faked by shifting texture coordinates (parallax occlusion): the outline does not change.
- **HDR:** `Application.XsiVkEnvironmentSettings()` adds and opens the settings on the scene root: a `.hdr` file,
  intensity, rotation and exposure. It lights PBR materials (diffuse and reflections) and replaces the ambient level of
  the others. Perspective views show it as the background (switch and blur in the same panel); the grid stays on top.
- Viewport only: other renderers do not know this node yet. PBR output is tone mapped; Phong materials are not.

`Application.XsiVkRefresh()` re-reads the whole scene (also clears a renderer error).
`Application.XsiVkStats()` run twice, around playback or editing, reports redraws per second and where the time goes.
`Application.XsiVkTrace()` run twice logs selection and point movement, for diagnosis.

## Mesh renderer: current limits

- Materials come from XSI's own OpenGL translation of each one (what its Textured view uses): diffuse colour or the
  current image, per polygon cluster, with that material's current UVs. No
  reflectivity setting, transparency or bump (height) maps yet; no procedural textures or UV tiling settings.
- No geometry approximation (subdivision) and no ICE instances, hair or particles.
- Normal maps connected to a material's `normal` port through a normal map shader (`XSINormalMap2`, also inside a
  compound), as tangent-space maps with per-triangle tangents taken from the UVs; the shader's own settings are not
  read. `Application.XsiVkFlipNormals()` turns the green channel over.
- Phong highlights for Phong and Blinn materials: XSI's specular colour and decay, or an image wired to the surface
  shader's `specular` input; the shader's "Enable Specular" switch is honoured.
- Up to 16 scene lights (point, infinite, spot) with their colour and spot cone, a fixed ambient, no falloff; a
  headlight when the scene has none.
- Without bounce light the environment reaches surfaces even where they are hidden from the sky.
- Visibility is read from each object's visibility property; hiding by scene layer may not be honoured.
- A frame change reads the visible meshes and updates those whose points moved; a parameter change re-reads every
  visible mesh; the object list is rebuilt only when objects are added or removed. Triangles are read again only when
  element counts change (or a selected mesh is edited).
- Drags are followed only while a mouse button is held.
- While a non-mesh object (bone, control, lattice, curve) is selected, every visible mesh is checked at each redraw so
  that drags show live. A mesh that deforms another mesh updates it only when XSI sends a change event.

If something fails, the report file says why. Close Softimage (or unload the add-on) before rebuilding,
because it keeps the DLL open.

## Measure scene reading (spike 5)

In the Script Editor (Python). Results go to the report file and the log.

    Application.XsiVkSceneTiming()   # reads the selected meshes (all when none) at every frame of the play range
    Application.XsiVkLiveTiming()    # start; play the timeline with a view in XsiVulkan; run again to stop

## Status

| Spike | State |
|---|---|
| 1. Toolchain | **Passed**: built with VS 2022, loads in XSI 2015 SP2 and its callback fires |
| 2. GL context audit | **Passed** in XSI on an RTX 4070: GL 4.6, all four interop extensions, 24-bit depth, no multisampling |
| 3. Vulkan to GL interop | **Passed** standalone and in XSI (2000x1125 view) |
| 4. View mode and depth | In XSI: camera matches, grid and wireframe occlude correctly against the shared depth, selection and manipulators draw. Coplanar lines z-fight, as expected. Four views (including the orthographic front view), resizing and an animated character work. Not yet reported: switching back, picking |
| 5. Scene data extraction cost | Measured during playback: 4,747-vertex character 8.0 ms (3.8 triangles, 2.1 evaluate, 1.9 normals); 74 small rig meshes about 4.3 ms. Playback rate and edit events not yet examined |

Only tested on one NVIDIA GPU. AMD and Intel are untested.

## Notes

- Command and event callbacks must take `CRef&`. Taking `CRef` by value crashed XSI in its event dispatcher.
  Display callbacks do take `CRef` by value, as in the SDK sample.
- XSI clears the frame and draws the grid before the pass, so the pass must not clear (checked in XSI).
- A loaded DLL can be renamed and a new one built in its place; XSI 2015 picked up the rebuilt add-on in the same
  session.
- Keep a `glGetError` (a sync point) between importing a Win32 handle into GL and closing it. Without it the
  NVIDIA driver failed the memory import with `GL_OUT_OF_MEMORY` on every run.
- Vulkan renders with GL clip conventions and no Y flip, so the images map directly onto the GL viewport.
- Depth is shared as an `R32F` colour image and written with `gl_FragDepth`.
