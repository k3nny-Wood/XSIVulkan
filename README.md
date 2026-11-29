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
| `src/match_cycles.*`, `src/color_lut.*` | Match Cycles: the render's light units and view transform |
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

## Cycles materials (Sycles add-on), subsurface scattering and refraction

A material whose Surface is the Sycles **cycPrincipledBSDF**, **cycSubsurfaceScattering**, **cycGlassBSDF** or
**cycRefractionBSDF** is shown with PBR shading, so the same material renders in Cycles and displays here. The settings
of Sycles 2.1 and the renamed ones of 2.4 are both read.

- Read: base colour, metallic, roughness, IOR, specular level and tint, emission and its strength, subsurface weight,
  radius and scale (X, Y, Z, in scene units, times the weight), transmission weight, images wired to base colour,
  roughness, metallic and normal (through cycNormalMap).
- Not read: other Cycles shaders and mixes, procedural textures, mapping nodes, bump, coat, sheen, thin film, alpha,
  anisotropy, images on other settings, normal map strength.
- Subsurface scattering (after ISX's) is screen space: diffuse light is spread with Burley's profile. Thin parts
  return more light, and light falling on their far side comes through, by the thickness measured to the farthest
  scattering surface behind each pixel (so overlapping scattering objects, and parts seen edge on, are estimates).
  The Vulkan PBR node has no subsurface or transmission inputs.
- **Refraction** (after ISX's): see-through surfaces bend what is behind them by their IOR, tinted by the base colour.
  With ray tracing, rays go into the object, out again and on into the scene, also finding what is off screen; without
  it, the picture behind is read at a bent position. Rough glass is blurred (rays: several per pixel, with noise).
  Glass casts no shadow, does not show in reflections or bounce light, and glass behind glass only shows with rays.
  Switches are in **Application.XsiVkEffectsSettings()**.

## Shadows from the HDR

With ray tracing, the bright parts of an environment (sun, lamps, windows) cast shadows. They are split off the sky
into lights of about equal brightness (32; 8 to 64 in the effects settings), each traced against the scene, so a sun
gives a crisp shadow and a large window a soft one. The rest of the sky lights as before, and the brightness in the
open does not change. A sky without clearly bright parts has no such shadows. Switch: **Shadows from the HDR** in
**Application.XsiVkEffectsSettings()** (on by default; a settings panel saved by an older version is updated when
opened). Limits: traced at half resolution, so thin light or dark rims can show at edges; wide soft sources may show
faint overlapping shadows; reflections and bounced light judge the sky shadows from a few of the lights only.

## Match Cycles

When **Cycles Renderer** is chosen for a view's Render Region, for the current pass or in the scene's render options,
the view is lit, exposed and colour managed as a Sycles render is.
On by default; the switch is **Match Cycles render** in **Application.XsiVkEffectsSettings()**. With another renderer
it has no effect.

- **Colour management** (Cycles render options): film exposure; "Simple sRGB", or in OpenColorIO mode the display,
  view (Standard, Khronos PBR Neutral, AgX, Filmic, ...), look, exposure and gamma, made with the OpenColorIO library
  and configuration installed with Sycles. This replaces the tone map of the post effects and the environment page's
  exposure.
- **Cycles lights:** point, sun, spot and area lights with their power, the cycEmission colour and strength, spot angle
  and blend, area size, shape and spread. A light without a cycEmission shader is dark, as in the render.
- **Softimage lights**, as Sycles converts them: intensity times colour; point and spot lights are 250 watts per unit
  of intensity, with inverse-square falloff whatever their attenuation settings; an infinite light gives its intensity
  in watts per square metre; a spot's soft edge is its shader's `factor`; a light with Area on is an area light.
- Lights follow their **render** visibility.
- Without a Cycles background the world is the scene's **ambient colour** (shown behind the scene unless the render's
  film is transparent).

Measured with Sycles 2.4.1 renders: the standalone test compares lights with the formulas the renders follow, and view
transforms with rendered pixels, each within 3 levels of 255. Not matched: shadows, bounce light, reflections and
subsurface scattering are approximations (area light shadows come from the middle of the light, and its lighting
ignores the part of a light below a surface's horizon); textures on light shaders, IES and light groups are not read;
Softimage light area shapes other than rectangle and disc are shown as point lights; only the rectangle was compared.

## Megascans (Quixel Bridge)

Assets exported from Quixel Bridge arrive in Softimage (after ISX's importer; needs the Sycles add-on).

- **Bridge:** under **Export Settings**, choose a custom (socket) export to port **28888**, with **FBX** or **OBJ** meshes,
  then press Export. The add-on listens while Softimage runs; **File > Import > Megascans (Quixel Bridge)** switches the
  link off and on, and imports a saved asset description (`.json`). Only one program can listen: close ISX or other
  tools using the port.
- Binary FBX files of version 7500 and newer (what Bridge writes) cannot be read by Softimage 2015, so a copy
  rewritten as 7400 is made in the temporary folder and imported.
- Bridge's meshes are in centimetres and a Softimage unit is 10 cm, so what is imported is scaled by 0.1 (on the
  top object, normally the imported model): a 4 m wall comes in 40 units long.
- The meshes are imported and get a **cycPrincipledBSDF** made from the maps: albedo (times ambient occlusion),
  roughness or inverted gloss, metalness, specular, emission, opacity, translucency / transmission, normal, bump and
  displacement (1 cm of relief). Surfaces without a mesh go on the selected meshes or a
  20 unit (2 m) grid, tiled through a cycMapping node.

## Softimage freeze during imports

Softimage 2015's render core can start a second render thread on the same object. The two then lock each other up, or,
when the core pauses (as when the FBX importer adds a material), one takes the "quit" signal meant for the other, and
Softimage freezes for good. Bridge imports ran into both, also with a render region open.

While the add-on is loaded no second thread is started, and as a fallback a pause that has not ended after half a second
sends the signal again; the script log says when either was needed. Three calls inside `rendercore.dll` are redirected in
memory (no file is changed). On a build whose code differs from 2015 SP2's it stays off, with a warning.

Test (calls the installed render core): add Softimage's `Application\bin` to `PATH`, then
`build\render_stall_test.exe "C:\Program Files\Autodesk\Softimage 2015 SP2\Application\bin"`.

## Post effects

**Application.XsiVkPostSettings()** (also in the **Vulkan View Options** menu) adds and opens them on the scene root,
after ISX's: **bloom** (glow), **lens flare**, **depth of field** and **bokeh**, **vignette**, **chromatic aberration**,
**anti-aliasing** (FXAA, the only one on by default), the **tone map** (ACES, AgX, standard) and **color correction**.

- Depth of field focuses on what is in the middle of the view, or at the distance you set; perspective views only.
- The effects work on this viewport's picture. Softimage's grid, wireframe and manipulators are not affected, and
  the effects do not change renders.
- Bloom and lens flare come from what is brighter than the threshold: emission, highlights, the HDR background. The
  tone map applies to PBR materials and the HDR background; Phong and constant colours keep theirs.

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
- **The page drives Cycles:** with Sycles installed, changing the file, intensity or rotation on the environment page
  creates or updates a Cycles Background with that setup, so renders match; opening the page reads the background back.
  Exposure, the background switch and blur change the viewport only. Clearing the file leaves the background as it is.
- **Cycles background (Sycles add-on):** a **Cycles Background** object whose Surface is a **cycBackground** lights
  the viewport and shows behind it, with no viewport setting needed. Connect an image to a **cycEnvironmentTexture** and
  that to Color, or just pick a colour. Strength and, through a **cycMapping** on Vector, the Y rotation follow it. It
  takes the place of the file, intensity and rotation above; exposure, background switch and blur still apply.
  Render visibility switches it off. `.hdr` files keep their full range; other formats are read with 8 bits.
  The texture's **Color Space** is followed. Its default, `color`, makes Sycles read even an `.hdr` as sRGB, which
  lights far brighter than the file holds (bright parts most of all); choose `none` for the file's own light. The page
  without a Cycles background always uses the file's own light, and when it puts an `.hdr` or `.exr` file on a texture
  it chooses `none` (`color` for other pictures). Not read:
  other rotations, scale, mirror ball projection, mixes, sky textures, ray visibility and transparent film.
- Viewport only: other renderers do not know this node yet. PBR output is tone mapped; Phong materials are not.

**Menu:** a viewport's display mode menu has **Vulkan View Options**: the effects and environment settings, flipping
normal maps and re-reading the scene.

**Hotkey:** bind the command `XsiVkSetView` in Softimage's keyboard mapping; it puts the view under the mouse in the
XsiVulkan mode.

`Application.XsiVkRefresh()` re-reads the whole scene (also clears a renderer error).
`Application.XsiVkStats()` run twice, around playback or editing, reports redraws per second and where the time goes.
`Application.XsiVkTrace()` run twice logs selection and point movement, for diagnosis.

## Mesh renderer: current limits

- Materials come from XSI's own OpenGL translation of each one (what its Textured view uses): diffuse colour or the
  current image, per polygon cluster, with that material's current UVs. No
  reflectivity setting, transparency or bump (height) maps yet; no procedural textures or UV tiling settings.
- Polygon mesh subdivision follows the viewport level (numpad + and -, up to 6). No NURBS surfaces, ICE instances, hair or
  particles.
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
