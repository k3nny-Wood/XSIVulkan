# XSI Vulkan Viewport

A modern viewport for **Autodesk Softimage 2015 SP2**. The add-on adds an **XsiVulkan** display mode that draws the
scene with Vulkan (PBR materials, HDR lighting, shadows, ray tracing, post effects) inside Softimage's own view, so
the grid, selection, manipulators and overlays keep working as usual.

## Features

- **Live scene:** polygon meshes follow modelling, component edits, deforming characters, subdivision levels and
  [model instances](#model-instances).
- **Materials:** Softimage materials with textures, normal maps and Phong highlights; a
  [Vulkan PBR](#pbr-materials-and-hdr-lighting) Render Tree node; [Cycles materials](#cycles-materials-sycles-add-on-subsurface-scattering-and-refraction)
  with subsurface scattering and refraction.
- **Lighting:** scene lights, [HDR environments](#pbr-materials-and-hdr-lighting) with [shadows from the HDR](#shadows-from-the-hdr),
  [shadows, ambient occlusion, reflections and bounce light](#shadows-occlusion-reflections-and-bounce-light).
- **[Match Cycles](#match-cycles):** the view uses the light units and colour management of a Sycles render.
- **[Post effects](#post-effects):** bloom, lens flare, depth of field, vignette, anti-aliasing, tone mapping and colour
  correction.
- **[Megascans](#megascans-quixel-bridge):** import straight from Quixel Bridge.
- **[Freeze workaround](#softimage-freeze-during-imports)** for a render core hang in Softimage 2015.

## Requirements

- Autodesk Softimage 2015 SP2, 64 bit, on Windows.
- A GPU and driver with Vulkan and the OpenGL external memory and semaphore extensions. Ray traced effects also need
  Vulkan ray queries. **Tested on an NVIDIA RTX 4070 and an AMD RX 6900 XT** (AMD uses a copy through system memory, see the 1.2.1 notes); Intel is untested.
- **Sycles 2.4.1 (the latest) must be installed** for the add-on to work correctly ([download page](https://ssoftadd.github.io/syclesSecondGenPage.html)): the Cycles materials, Match Cycles (light units and colour management), the Cycles environment and background, and the Megascans materials all depend on it, and the view is tuned to match its renders.
- To build: Visual Studio 2022 and the Softimage 2015 SP2 SDK.

## Install

**From a package (to share):** `python tools\package.py` builds `dist\XsiVulkanViewport-<version>.xsiaddon` (the Microsoft runtime is built in, so nothing else needs installing) and checks that it installs and loads in an empty user folder. To install it, drag the file into a Softimage 3D view (or File > Add-On > Install), choose the User location and restart Softimage. Then continue at step 3.

**From the source:**

1. Get this repository and [build it](#build-and-test).
2. Connect its `workgroup` folder, then restart Softimage. If the Plug-in Manager's **Connect** dialog fails, use the
   Script Editor (Python), with your own path:
   `Application.AddWorkgroup(r"C:\path\to\XSIVulkan\workgroup")`
3. In the Plug-in Manager, check that **XsiVulkanViewport** is listed as loaded.
4. In a viewport's display mode menu choose **Realtime Shaders > XsiVulkan**.

Meshes are drawn by the add-on; Softimage still draws its grid, wireframe highlight, manipulators, nulls, curves, bones
and cameras. If nothing shows, see the context report in `%TEMP%\XSI_Temp_<process id>\xsivk_report.txt` (also logged
in the Script Editor).

Close Softimage (or unload the add-on) before rebuilding, because it keeps the DLL open.

## Menu, hotkey and commands

**Menu:** a viewport's display mode menu has **Vulkan View Options**: the effects and environment settings, the frame
rate readout, flipping normal maps and re-reading the scene.

**Frame rate:** Vulkan View Options > **Frame rate on / off** (`Application.XsiVkFrameRate()`) shows in the bottom right
corner of every Vulkan view the redraws per second over the last second, the milliseconds between them, and the time
the Vulkan view itself took (reading the scene, rendering, Softimage's overlay; smoothed). A view that has nothing new
to draw does not redraw, so it says "still". Off when Softimage starts.

**Hotkey:** bind the command `XsiVkSetView` in Softimage's keyboard mapping; it puts the view under the mouse in the
XsiVulkan mode.

`Application.XsiVkRefresh()` re-reads the whole scene (also clears a renderer error).
`Application.XsiVkStats()` run twice, around playback or editing, reports redraws per second and where the time goes. It also lists the GPU time of each pass (shadow maps, depth, occlusion, shading, glass, the last pass, post effects and so on), averaged over the frames rendered in between, from Vulkan timestamps; a frame that did not change is not rendered and is not counted. Below the times it says how many shadow map layers were drawn and how many were kept from an earlier frame. It also counts the objects drawn and those left out by frustum culling, in the views and in the shadow maps (an object whose bounds lie outside the view, or outside a light's frustum, is not drawn there; ray tracing still sees it). Last, it says where the mesh buffers are: in video memory written directly (with Resizable BAR, or in its small window without it), in video memory filled through a staging copy (when the processor cannot write there, or the window is full), or in system memory (only when video memory has no room; the card then reads them over PCIe in every pass).
`Application.XsiVkTrace()` run twice logs selection and point movement, for diagnosis.
`Application.XsiVkInstances()` returns what the view would draw for model instances, one line per mesh.
`Application.XsiVkStale()` tells how many meshes in view differ from what Softimage has now (0 when up to date).

## PBR materials and HDR lighting

- **Node:** in the Render Tree, create **XsiVulkan > Vulkan PBR** and connect its output to the material's **Surface**.
  Connect Image nodes to Albedo, Roughness, Metallic, Normal map, Ambient occlusion and Displacement; a value is used
  where nothing is connected. Data maps are read from the red channel.
- **glTF 2.0:** the node follows glTF's metallic-roughness model (GGX, Schlick Fresnel, Lambert) and its input names:
  Albedo (base colour), Roughness, Metallic, Normal map with **Normal scale**, Ambient occlusion with **Occlusion
  strength**, **Emissive** (colour or image) with **Emissive strength** (KHR_materials_emissive_strength), and a
  **Packed map** for glTF's occlusion (R) / roughness (G) / metallic (B) picture (it fills what has no map of its own;
  the Roughness and Metallic values are then taken as 1). Extensions: **IOR** (KHR_materials_ior, 1.5 default),
  **Specular** and **Specular color** (KHR_materials_specular) and **Transmission** (KHR_materials_transmission, glass:
  the albedo tints it). **Layers on the base**: **Clearcoat** (KHR_materials_clearcoat: *Clearcoat*, *roughness*, *IOR*, *tint*; a second
  GGX highlight and mirror over the base, which is dimmed by what the coat reflects), **Sheen** (KHR_materials_sheen: *Sheen*, *colour*,
  *roughness*; a Charlie-distribution glow at grazing angles) and **Anisotropy** (KHR_materials_anisotropy: *Anisotropy* 0..1 and its
  *rotation* in turns; the direct highlights stretch along the surface's u direction, the mirrored environment stays round). The Cycles
  Principled BSDF's Coat, Sheen and Anisotropic inputs drive the same code. Pictures for these (clearcoat normal, sheen colour, anisotropy
  direction) are not read. **Albedo tint** multiplies a picture on Albedo (glTF's baseColorFactor; black: none). **Alpha** (glTF alphaMode): *Alpha mode* 0 opaque, 1 mask, 2 blend; the alpha is the albedo picture's alpha
  times *Opacity*. Mask cuts out texels under *Alpha cutoff* (also from shadows and occlusion). Blend mixes the surface
  over what is behind it, in layers: the nearest surface and, behind it, the other blended surfaces, both sides of
  each, farthest object first (the polygons of one mesh are drawn in their own order: list stacked cards farthest first).
  Layers with PBR materials among them are mixed as light, as a renderer does; Softimage materials alone in screen colours, as XSI does.
  What is seen straight through a blended surface keeps its own reflections.
  Blended surfaces cast a shadow in proportion to their alpha, ray traced reflections
  see through them; bounce light still sees masked and blended meshes as solid. A Cycles Principled BSDF blends when its Alpha is under 1, or when an image is wired to Alpha: the
  picture's alpha channel through its Alpha output, its grey through its Color output (so a picture of its own makes
  the surface transparent, and so does the albedo picture's own alpha when it is wired from the Alpha output). Mix, Invert,
  Bright/Contrast and curve nodes between a picture and Alpha (or the emission colour) are worked out, so a Multiply fades a mask.
  Not yet: volume attenuation, texture transforms. Note: Softimage leaves a new colour input at black, so set Albedo yourself; a black Specular color counts
  as white.
- **Displacement** has two modes (the node's **Displacement** setting). **0, parallax** (the default) shifts texture
  coordinates: the outline does not change. **1, true** moves the surface: see [True displacement](#true-displacement).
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
  other rotations, scale, mirror ball projection, mixes, ray visibility and transparent film.
- **Sky Texture:** a **cycSkyTexture** on the Background's Color gives a procedural sky, all four types (Preetham,
  Hosek-Wilkie, single and multiple scattering) as Cycles works them out, with the sun disc, Sun Size, Intensity,
  Elevation, Rotation, Altitude, Air, Dust and Ozone. The view bakes it to a 2048x1024 panorama (about a second the
  first time, then it is kept until a setting changes), so it lights the scene, shows behind it and gives the sun's
  shadow like an HDR picture does. Not read: a Mapping on the Sky's Vector, a sun object linked to the node (the
  "subsun" of Sycles; the node's own settings are used), and a Sky Texture used somewhere else than the Background.
- Viewport only: other renderers do not know this node yet. PBR output is tone mapped; Phong materials are not.

## Cycles materials (Sycles add-on), subsurface scattering and refraction

A material whose Surface is the Sycles **cycPrincipledBSDF**, **cycSubsurfaceScattering**, **cycGlassBSDF** or
**cycRefractionBSDF** is shown with PBR shading, so the same material renders in Cycles and displays here. The settings
of Sycles 2.1 and the renamed ones of 2.4 are both read.

- Read: base colour, metallic, roughness, IOR, specular level and tint, emission and its strength, subsurface weight,
  radius and scale (X, Y, Z, in scene units, times the weight), transmission weight, images wired to base colour,
  roughness, metallic and normal (through cycNormalMap, with its **Strength**), and displacement (see
  [True displacement](#true-displacement)).
- **Colour nodes** (cycMixColor, cycMixRGB, cycMixFloat, cycBrightContrast, cycInvert, cycColorCurves, cycRGBCurves) feeding base
  colour, roughness or metallic (also on the Vulkan PBR node) are worked out with Cycles' formulas into one texture,
  chains of them included; their inputs may be values or images, and a factor an image (by its brightness, or its
  alpha). The pictures inside one such chain share their texture coordinates, and changing a setting makes the texture
  again. (A Mix that blends two layers is treated differently: see below.)
  Softimage's Color to Scalar converter between a colour node and roughness or metallic is passed through; the colour
  counts by its brightness, as in Cycles.
- Also read: the Principled BSDF's **Coat**, **Sheen** and **Anisotropic** inputs (the same clearcoat, sheen and anisotropy as the Vulkan PBR
  node above), **Alpha** (below 1, or an image wired to it, blends), a picture on the **emission colour**, and the green or blue of a
  picture split by a **Separate Color** node for roughness or metallic (glTF's packed picture).
- **Tiling:** a **cycMapping** on an image's Vector, fed by the UVs (cycTextureCoordinate's UV output or cycUVMap),
  tiles and shifts the picture (Scale and Location; types Point and Texture).
- **UV sets:** a **cycUVMap** reads the UV set its Attribute names, also inside mixed and node-painted materials, so a
  mask or decal can lie on a second UV set. A name the mesh does not have reads 0 (said in the script log).
- **Blending two textures with a mask:** see [below](#blending-two-tiling-textures-with-a-mask).
- **Procedural textures and shader mixes:** Noise, Voronoi, Gradient, Checker, Brick, Wave and Magic textures, ColorRamp
  and Math nodes, a turned **cycMapping**, and Mix Closure and Add Closure of Principled, Diffuse, Glossy, Glass,
  Refraction, Emission and Transparent shaders are worked out into pictures on the UVs and shown as one surface. A
  texture with nothing on its Vector is read at the object's own coordinates, in object units, as Sycles renders it
  (its **Generated** output gives the same as **Object**); such a material gets a picture for each object. The mesh
  needs UVs, or none at all: a mesh without UVs is laid out automatically (each polygon flat on one side of its bounding box), which is enough for what is worked out from the object's own coordinates; parts of a concave mesh that hide behind others can overlap there. Detail is limited by the picture's size.
- **Vector Math** (all its operations), **Hue Saturation Value**, **Gamma** and **RGB** are worked out in the same way,
  as are Bright/Contrast and curve nodes inside such a chain.
- **Separate Color / RGB / HSV**, **Combine Color / RGB / HSV**, **Vector Map Range**, **Mix Vector**, **Vector Rotate**,
  **Float Curve** and **Blackbody** too. As Sycles renders them, Vector Rotate's angles are radians (Mapping's are
  degrees). Sycles renders **cycCombineHSV** white; the view shows the colour it should be.
- **Bump** on a material's Normal input: its height is painted as slopes over the UVs, with Strength, Distance and
  Invert, and chained Bump nodes are added up. A normal map on the Bump's own Normal input is kept. Very fine relief is
  limited by the picture's size.
- **Metallic**, **Translucent**, **Sheen** and **Holdout** shaders, on their own or in a Mix or Add Closure:
  - Metallic with either Fresnel model (edge tint, or index of refraction and extinction). No thin film.
  - Translucent shows light from the far side, so flat cards, leaves and paper lit from behind look as rendered. A
    closed object stays dim where Cycles brightens it with light bouncing around inside. A picture on its colour is
    mixed with the other shader's colour when both are in one material.
  - Sheen (microfiber) and the Principled BSDF's sheen are computed from Cycles' own table. Ashikhmin is approximated,
    and a picture on the sheen colour is not shown.
  - Holdout is black.
  - Anisotropy follows the UVs. With no Tangent connected Cycles goes around the object's Z axis instead, so the
    streaks can point another way.
  - A Mix Closure averages the colours of its two shaders, so a mix of a coloured Diffuse and a metal or Glossy looks
    paler than the render.
- **Volumes** on a material's Volume port are drawn as fog filling the object's bounding box: **Principled Volume**,
  **Volume Scatter**, **Volume Absorption**, and any mix of them through Add and Mix Closure. Density, colour and the
  Mix factor can have nodes on them. Up to 4 volumes are drawn at once. The Henyey-Greenstein and Draine phases follow
  Anisotropy and Rayleigh scatters evenly; Fournier-Forand and Mie are only approximated, as strong forward scattering.
- **Fresnel** and **Layer Weight** follow the angle of view, where they feed the colour, roughness, metallic, alpha or
  emission (through Mix Closure, ramps and maths too). What they feed is painted for eight angles and read between
  them, and needs no UVs when nothing else in it varies over the surface.
  - Reflections, bounce light and shadows see the surface face on.
  - A normal wired to the node is not read, and the back of a surface counts as its front.
  - Elsewhere (volumes, bump heights, sheen, translucent) they are still taken at the face-on value.
  - Pictures that depend on the angle are at most 512 pixels a side.
- **Raycast**: rays from each place of the surface against the object's own mesh (painted per object, like Bevel): Is Hit,
  Hit Distance, Hit Position and Hit Normal (facing the ray), with Length as the reach. Unwired, Position and Direction are the surface's
  own position and normal, as Cycles links them. Other objects are not hit (the viewport has only the one mesh to cast against), so
  Self Hit equals Is Hit and Only Local makes no difference. Matches a Cycles render on stretched spheres.
- **Bevel** and **Set Normal**, wired to a shader's Normal input: painted per object into a picture of world directions (like the
  other nodes that depend on where on the object a texel is) that the shader takes as its normal. Bevel follows Cycles' sampling
  (kernel/svm/bevel.h, `src/bevel.h`): rays across a disk of the Radius against the object's own mesh, their normals averaged by the
  cubic falloff, with a fixed set of samples (8 times the node's Samples) instead of the render's random ones, so edges come out
  smooth where the render is noisy. It needs UVs, the object's own mesh only, and a non-uniform scale is averaged. A radius or
  normal wired into Bevel is not read. Set Normal with a Direction wired to it is painted as that node gives it (a Geometry normal
  passes straight through, matching a render); a typed Direction is turned from Cycles' axes (z up) to the world's, which could
  not be checked: Cycles' own render of a typed Direction is garbage here.
- **Toon BSDF**: Diffuse and Glossy components with Size and Smooth, as Cycles' bsdf_toon.h: full strength within Size of the
  axis (the normal, or the mirror direction for Glossy), fading out over Smooth, spread over the cone with no cosine. Drawn for
  the scene's lights (matches a Cycles render with one point light); the surroundings' light is the plain diffuse or mirror
  one, a Glossy toon's mirror image is blurred by the cone's width, and in a Mix the toon shape is used for the whole surface
  with the toon's share as the weight.
- **Procedural resolution** (Effects settings, "Procedural materials"): materials made of procedural nodes (noise, wear, masks, Geometry
  and Bevel inputs) are painted onto each object's UVs; the side of those pictures is a setting, 1024 by default (it was a fixed 512, which
  looked soft up close). On the worn box test scene a change of a node value takes about 0.15 s at 512, 0.6 s at 1024, 2.3 s at 2048.
  A picture inside the node graph that is larger than the setting still sets the size (up to 2048).
  The pictures are painted at 512 while their nodes are new or being changed (so dragging a slider stays quick, about 0.15 s) and
  again at the setting's size once the nodes have stayed the same for about half a second; the view repaints by itself then.
- **IES Texture** (on a Cycles point or spot light): a cycIESTexture wired to the Strength of the light's cycEmission gives the light its
  IES profile. The file is read as Cycles reads it (same parsing, symmetry and angle handling, candela to watts, cubic lookup), baked to a
  256 x 128 picture per profile, and looked up in the light's own space, so a rotated light turns its pattern. Matched against Cycles
  renders (point and spot, a made-up profile that is bright to one side, a light turned about all three axes): within a grey level or two.
  Not followed: a wired Vector or Strength on the IES node (the light's direction and the node's number are used), area lights, and
  more than 16 different profiles in a scene. The node's Strength is a plain multiplier (any number of changes costs nothing); an edited file is read again.
- **Ray Portal BSDF**: drawn see-through (like a Transparent shader), as a ray tracer's portal that sends the ray on
  from where it was hit; the Position and Direction it sends the ray on with, and its Color, are not followed (a note says
  so). With them left alone, a plane with a portal shows the same as Cycles.
- **Hair BSDF** (Reflection or Transmission) and **Principled Hair BSDF**: Cycles' own formulas (bsdf_hair.h and the
  Chiang model of bsdf_principled_hair_chiang.h, checked number for number against the Cycles code), lit by the scene's
  lights; the surroundings light the strand as a diffuse surface of its colour. Area lights light a strand from 16 points over their surface (the strand's lobe is too narrow for one direction), and a Principled Hair strand gets hardly any fill in a world with no light. Meant for **hair and ICE strands**, which
  are drawn as tubes; their Cycles material is now used too (it was not read before). Direction along the strand as in
  Cycles. Not done: the Huang model (drawn as Chiang), Random Color / Random Roughness, a wired Tangent, pictures on
  the colours. On a plain mesh Cycles uses the triangles' own edge directions, which cannot be matched; the surface's
  UV directions stand in. The transmission lobe only lights from behind the strand's normal (Cycles' sampling adds noise
  to this that is not drawn).
- **Hair Info**, **Particle Info**, **Point Info** and **Volume Info**: a mesh has no hair, particles, points or volume grid, so their outputs
  are 0 as in Cycles (Particle Info's Random is the constant Cycles hashes from particle 0, 0.86), which lets a material that
  uses them draw the way its Cycles render does.
- **Light Path**, **Scene Time** and **Light Falloff**: the view is a camera ray, so Light Path gives Is Camera Ray 1 and every
  other output 0 (a mix by Is Shadow Ray, Is Diffuse Ray... shows its camera side). Scene Time gives the current frame and
  frame / the Play Control's rate as seconds, and the materials are read again when the frame changes. Light Falloff works
  on a light's shader, which the viewport does not read, so its Strength passes through.
- **Gabor Texture** in 2D and 3D, with Value, Phase and Intensity, as Cycles works it out (eight impulses in each cell
  of the neighbourhood; Sycles' 2D Orientation is in degrees). It is painted onto the UVs like the other textures.
- **Object Info**, **Geometry** and **White Noise**:
  - Object Info gives Location, Color (the object's wire colour), Object Index, Material Index, Alpha and Random.
    Random is the number Sycles gives the object. It depends on the order Softimage lists the scene's objects in, so it
    can change between renders; the view follows the order as it is now.
  - Geometry gives Position, Normal, True Normal, Tangent, Pointiness and Random Per Island. Incoming changes with the
    view, so the surface normal stands in for it; Backfacing and Parametric are taken as 0.
  - White Noise in all its dimensions. On coordinates that change from point to point the view shows the speckle
    itself, where a render averages it.
  - Values that vary over the surface are painted onto the UVs, so the mesh needs UVs, and parts that share UVs share
    values. Values that are one per object (Location, Color, Random) need none.
  - Instances show the values of their master. On subdivided meshes Pointiness and Random Per Island can differ from
    the render.
- **Vector Curves**, **Wavelength**, **Normal** and **Tangent** are worked out in the same way. As Sycles renders them,
  Normal's own normal input is the three numbers on its page (not the surface normal when nothing is wired), and
  **Vector Transform** hands the vector on unchanged whatever its Type and spaces say (tried with normal, point, world,
  object and camera in the renders), so it does here. Tangent follows the UV map's tangent or turns around an axis, as
  Cycles does.
- **Ambient Occlusion** is worked out at the mesh's own points (64 rays each, cosine weighted, as far as Distance, on the
  side the normal points to, or the other with Inside) against the object alone, so it needs a mesh with enough
  points where the occlusion changes. Other objects, a wired Normal and Samples are not read. It is the Cycles render's
  occlusion, not the screen space occlusion of the view. **Bevel** is not read: a Normal that comes from it is left
  as the surface's.
- **Vertex Color** and **Attribute** read the mesh's vertex colour sets by name, taken as sRGB like Sycles does. Fed
  straight into the base colour they need no UVs; in a chain (Color Ramp, Mix, roughness, alpha) they are painted onto
  the UVs. A missing or empty name is black, as in the render. Weight maps are black too: Sycles does not hand them to
  Cycles for meshes (turn one into vertex colours to render it). ICE attributes are not read.
- Not read: other texture coordinates than UVs, Object and Generated, thin film, pictures on the coat, sheen and anisotropy inputs, images on other settings.
  What cannot be followed in a tiled or blended setup is said in a line of its own in the script editor.
- Subsurface scattering (after ISX's) is screen space: diffuse light is spread with Burley's profile. On thin parts
  some of the light from the front leaves at the far side (so thin red parts look darker and bluer), and light falling
  on the far side comes through, red farthest. Both follow curves fitted to Cycles random walk renders of slabs, using
  the thickness measured to the farthest scattering surface behind each pixel (so overlapping scattering objects, and
  parts seen edge on, are estimates).
  The Vulkan PBR node has no subsurface input.
- **Refraction** (after ISX's): see-through surfaces bend what is behind them by their IOR, tinted by the base colour.
  With ray tracing, rays go into the object, out again and on into the scene, also finding what is off screen; without
  it, the picture behind is read at a bent position. Rough glass is blurred (rays: several per pixel, with noise).
  Glass casts a full shadow, as it does in Cycles (no light is focused through it), and shows in ray traced
  reflections as something seen through; it does not show in bounce light, and glass behind glass only shows with rays.
  Switches are in **Application.XsiVkEffectsSettings()**.

### Blending two tiling textures with a mask

Standard Sycles nodes, so Cycles renders the same material:

- Each stone picture gets its tiling from a **cycMapping** (Scale), one for the lower and one for the upper texture.
- A black and white **mask picture** says where which shows: **black = input A, white = input B**. It can have a
  Mapping of its own.
- One Mix node per input, each with the mask on its Factor: **cycMixColor** for base colour, **cycMixFloat** for
  roughness, **cycMixColor** into a **cycNormalMap**'s Color for the normals, and **cycMixFloat** into the Height of
  the **cycDisplacement**. The Mix's Type must be Mix.
- The viewport blends them while drawing and while splitting the surface, so neither tiling nor mask resolution is
  limited by a baked texture. Bounce light and reflections see the blended colour.

Limits: one mask and one tiling per layer for a material's colour, normals and roughness (displacement keeps its own);
two layers (a Mix feeding a Mix is worked out into one picture, tiled as its first picture); a normal layer must be a picture
or a plain value; metallic, alpha, emission and occlusion are not layered and follow the lower layer's tiling.

## True displacement

The mesh is split into smaller triangles and its points are moved along their normals by the height picture, so the
outline, shadows, occlusion and reflections follow the relief.

- **Cycles materials:** a **cycDisplacement** node wired to the material's **Normal (bump map) port** (not its
  Displacement port, which Sycles does not read). Height, Midlevel, Scale and Space are used. As in Cycles, a mesh is
  only split when its **CyclesMesh** property (Subdivision Type) or its render subdivision level asks for it; without
  either, its own points are moved. With the displacement method of the Cycles options set to Bump, the view shows no
  displacement (nor the bump Cycles makes of it).
- **cycVectorDisplacement:** wired the same way. Its Vector image gives where each point moves (colour minus
  Midlevel, times Scale) in the **object**, **tangent** (x along U, y along the normal, z along the bitangent) or
  **world** space. An image node left on Color is read as sRGB, as Cycles does; set it to Non-Color for true vectors.
  8-bit pictures only. Matches Cycles on moved planes in object and tangent space (world space is untested).
- **Vulkan PBR node:** set **Displacement** to 1. **Displacement depth** is then a distance in the object's units and
  **Height that does not move** is the midlevel.
- **How fine:** in a perspective view, finely near the camera (edges of about three pixels), coarsely far away and out
  of sight, and never finer than about three texels of the height picture. Once a moved camera comes to rest the meshes
  are split anew; moving the view itself is not slowed. The most triangles a mesh is set in the effect settings
  (1,000,000 by default; 2,000,000 suits a large landscape). The settings also switch displacement off.
- **Where it is done:** on the graphics card, where it can ray trace; a large ground is split anew in about a tenth of a
  second on an RTX 4070. Elsewhere, or if the card runs out of memory, the processor does it, which takes several times
  as long. While in use the card holds working lists of about 340 MB per 1,000,000 triangles of the setting.
- With several perspective views, meshes are split for the one last navigated. Meshes shown by model instances, and
  everything when only parallel views draw, are split evenly instead.
- Splitting is linear (the shape is not rounded). Height pictures are used with 8 bits, at 2048 texels or less. NURBS
  surfaces are not displaced, nor is a height from procedural nodes.

## Shadows, occlusion, reflections and bounce light

`Application.XsiVkEffectsSettings()` adds and opens the settings on the scene root. All are on by default except the
ground shadow and shadows by rays.

- **Shadows:** shadow maps for the first lights, up to eight of them (**Lights casting shadows**): spot, area and infinite
  lights have eight maps at 2048, point lights a set of their own, six maps each (2048 for one point light, 1024 for
  more: up to 192 MB at eight). Soft edges, and an optional ground shadow that darkens the background or HDR picture below
  the scene.
  A map is drawn again only when its light or an object that casts into it changes, so orbiting a still scene costs no
  shadow drawing.
- **Shadows by rays** (off by default; needs ray tracing): the lights that cast shadows are shadowed by rays against
  the scene instead of maps, per pixel in the shading pass, so a large set loses no detail and shadows stay sharp
  where objects touch. They are soft by the light's size: an area light by its rectangle or disc, a point or spot light
  matched to Cycles by its own size, other point, spot and infinite lights by *Size of lights without one* (degrees,
  as seen from the point lit; 0 is sharp). Each pixel sends *Rays to each light per pixel* (1 to 16, default 1) to
  points spread over the light, placed differently from pixel to pixel and from frame to frame, so refinement and
  temporal anti-aliasing average them into a smooth soft edge; without either, a soft edge is grainy. Rays stop at
  the first thing in the way. Alpha masked surfaces are cut out as in the maps, alpha blended ones let their share of
  the light through (on average), and Cycles glass casts a full shadow. Up to 64 lights may cast shadows this way (**Lights casting shadows**; maps stop at eight). These lights draw no maps,
  so a point light costs no more than another, and get no contact shadows (the rays find those). The ground
  shadow and volumes trace them too (one ray per light at each step through a volume). Off by default: a still
  scene's maps are kept and cost nothing while the camera orbits, whereas the rays cost every frame (about one ray per
  light per pixel), so it is a trade of speed for quality except where objects or lights keep moving and the maps are
  redrawn every frame. Smooth-shaded meshes with few polygons can show a faceted dark edge where the light grazes them
  (rays start from the flat triangles). XsiVkStats shows the shading pass as "shading, shadows by rays" while it is on.
- **Ambient occlusion:** screen space.
- **Bounce light:** ray traced (ray queries), traced at half resolution and filtered; replaces the ambient light, so it
  includes occlusion and the colour reflected by nearby surfaces.
- **Denoise** (bounce light settings, on by default): the bounce light and the shadows from the HDR settle while the
  camera or objects move, instead of crawling with grain until the view stops. Each frame's traced light is added to
  what the view kept from its last frames, each point looked for where it was a frame ago (a point that was hidden, off
  the screen or on another surface there starts again), and the result is filtered across the picture in four passes
  that stay on each surface and filter less where the light has settled (after SVGF). Light that changes, as when a lamp
  or an object moves, follows within a few frames, with a short trail. When the view stops and is refined, the average
  takes over over its first eight frames, so the finished still picture is the same as without the denoiser. Off: the
  bounce light is traced and blurred as before. It costs a little time while the bounce light or the HDR's shadows are
  on, and about 24 MB of graphics memory for each view (1920 x 1080). Ray traced reflections are not denoised (their
  smoothing is separate).
- **Reflections** (PBR materials, and Softimage's Reflectivity): ray traced; screen space reflections when ray tracing is off or unavailable.
- **Smooth rough reflections** (on by default): traced reflections on rough surfaces are blended with neighbouring
  pixels on the same surface, wider the rougher it is, which takes out their grain; mirrors stay sharp. Rough
  reflections lose some fine detail.
- **Rough reflections at half resolution** (on by default): traced reflections are worked out for one pixel in four and
  scaled up along the surface they lie on, so they do not bleed over edges. In a test scene their pass took half the time.
  Surfaces with a roughness under 0.1 are mirrors and are still traced for every pixel, so a scene of mirrors gains
  nothing. While the view moves, faint highlights in rough reflections can look a little more speckled; a still view
  refines to the same picture as at full resolution.
- **Refine when still** (on by default): while the camera, objects, lights and settings stay unchanged, the view keeps
  drawing and averages up to 64 frames, each with other rays and shifted by part of a pixel. Grain clears, the
  reflection smoothing fades out so rough reflections regain detail, and edges become smooth. Any change starts over.
  It uses about 120 MB more graphics memory for a large view. Depth of field is not refined.
- **Temporal anti-aliasing** (on by default): while the camera or the scene moves, each frame is shifted by one of
  eight parts of a pixel and blended into the view's average, the new frame counting for a tenth. Edges come out
  smooth without FXAA's blur, and FXAA is left out of those frames. The blend works on the linear light, before
  motion blur, depth of field, bloom, the FX Tree and the tone map, so bright highlights do not swamp it. The
  average is moved to where the camera sees it now, using the depth, and held to the colours around each pixel of
  the new frame. A pixel that was hidden or off screen before takes the new frame alone; a changed setting, a
  resize or the view drawn at another size in between start the average over. When the view comes to rest,
  refinement carries on from that blend with its own shifts. Softimage still gets a depth drawn without the shift
  (one more depth-only pass on those frames), so the grid, wireframe and selection do not shimmer against the
  picture. Only the camera's movement is followed: an object moving on its own is held in place by the colours
  around it, which can leave it a little softer, or with a faint trail on fast fine detail, while it moves. With
  refinement off, the view draws eight more frames once it is still, then stops.
- A reflected surface that is also on the screen is shown as it appears there. Others, and what bounce light hits,
  are simplified: base texture and colour, diffuse lighting with traced shadows. Smooth metal reflects rays on (up to
  three times), so mirrors show in mirrors.
- With Match Cycles, smooth surfaces (roughness below about 0.2) show the area lights themselves in their reflections,
  as sharp shapes; rougher ones get a highlight worked out from the light.
- **Contact shadows** (on by default): short shadows found from what is on screen, at full resolution, for the HDR's sun
  and for the first two lights that cast shadows: where stones, creases and objects meet a surface, which the shadow
  maps and the half size traced shadows miss. They reach 48 pixels and only know what the view sees. How much they show
  depends on the light: a low or side light shows them clearly, a high sun on rounded shapes hardly at all.
- **Many lights** (light culling, on by default): up to 1024 scene lights. Up to 16 are drawn as before, every pixel
  taking all of them. With more, the screen is cut into tiles (16 pixels, larger on very large views) and each frame
  lists the lights that may reach each tile; a pixel takes only those. A light that falls off with distance (Match Cycles'
  point, spot and area lights) is left out where it would add less than **Left out below** to the picture (a share of
  white after the exposure, 0.001 by default), fading to nothing there rather than stopping at an edge; each such light
  is that much darker everywhere it reaches, so where very many overlap, lower it (or switch culling off) if they look
  darker than without culling. Lights without falloff (Softimage's own lights outside Match Cycles, infinite lights) reach
  everywhere and are taken by every pixel, so culling only speeds up scenes of lights with falloff. Shadow maps still go
  to the first lights that cast shadows (**Lights casting shadows**, eight at most); the rest light without shadows. Volumes take the first four lights
  that may reach the pixel. Bounce light and traced reflections light what they hit with every light (with the same
  falloff cut-off), one shadow ray each, so a thousand lights there are slow. Off: every pixel takes every light.

## Debug views

**Debug view** at the top of the effects settings (`Application.XsiVkEffectsSettings()`) shows what the surfaces are made
of instead of the lit picture. Lighting, shadows, ray tracing, volumes, the HDR background and post effects are left out,
and see-through surfaces are drawn as opaque. **Off** brings the lit picture back.

- **Albedo:** the surface colour with its maps, vertex colours and second layer, before any light.
- **Normals (world space):** the normal with normal maps, as colour (x red, y green, z blue).
- **Roughness:** black smooth, white rough. Phong materials show their exponent as a roughness.
- **Ambient occlusion:** the material's occlusion map times the screen space occlusion (when that is on).
- **UV checker:** an 8 by 8 checker on each UV square, redder along u and greener along v, with dark lines where a
  square ends.
- **Texel density:** texels of the albedo picture across one pixel of the view. Green is about one, blue fewer (the
  picture is stretched and looks soft), red more (finer than the view shows). Surfaces without a picture are grey.

## Colour precision

Rounded straight to 8 bits a channel, as the picture used to reach Softimage's OpenGL view, dark gradients and smooth
HDR skies show bands. **Colour precision** in the effects settings (`Application.XsiVkEffectsSettings()`) sets how the
finished picture is handed over:

- **Automatic** (default): 16-bit float where Vulkan and OpenGL share the picture in video memory (NVIDIA and others),
  8-bit dithered on the host copy path (AMD), where every extra byte is copied down and up again each frame. On an
  ordinary 8-bit display both show the same smooth gradients.
- **8-bit, dithered:** the same 8 bits as before, with a triangular dither of one step added just before they are
  rounded (in the last pass, or the last post effect step). Bands become an even fine grain, fixed to the pixel so a
  still view stays still. No extra memory or copying. The coverage (alpha) is dithered too, but only inside 0..1.
- **10-bit:** RGB10_A2, the same 4 bytes a pixel as 8 bits, dithered to 10 bits. Its alpha has 2 bits, and the alpha is
  the coverage Softimage blends the picture by over its own background (anti-aliased edges, glass, fog, glow, the
  vignette and the ground shadow over Softimage's background): these get four levels. Good where the view shows the
  HDR background (every pixel fully covered); otherwise use 16-bit float or 8-bit dithered.
- **16-bit float:** RGBA16F; colour and coverage keep their precision up to Softimage's framebuffer, where the
  compositing quad dithers the colour to the framebuffer's own steps (8 bits normally, 10 on a 30-bit display, none on
  a float one). The colour image has twice the bytes: on the card that is a fraction of a millisecond even at 4K; on the
  host copy path it adds 4 bytes a pixel each way (8 MB a frame at 1080p, about 1 GB/s of bus traffic at 60 frames a
  second), which is why Automatic does not use it there.
- **8-bit (as before):** no dither: the picture exactly as it was.

A finer format is checked before it is used (`vkGetPhysicalDeviceImageFormatProperties2` with the Win32 external memory
handle, or the plain query on the host copy path; OpenGL's version, extensions and `glGetInternalformativ` where
offered). One that is not offered, or fails when the images are made, falls back to 8-bit dithered; the report's
`colour` line says which format is in use and why. Changing the setting makes the view's images again (refinement and
temporal anti-aliasing start over). Rendering frames to files reads its own 8-bit framebuffer back, so a finer picture
is dithered there too. The depth handed over stays `R32F`.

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
subsurface scattering are approximations (area light shadows come from the middle of the light, unless they are by rays, and its lighting
ignores the part of a light below a surface's horizon); textures on light shaders, IES and light groups are not read;
Softimage light area shapes other than rectangle and disc are shown as point lights; only the rectangle was compared.

## Post effects

**Application.XsiVkPostSettings()** (also in the **Vulkan View Options** menu) adds and opens them on the scene root,
after ISX's: **bloom** (glow), **lens flare**, **depth of field** and **bokeh**, **vignette**, **chromatic aberration**,
**anti-aliasing** (FXAA, the only one on by default; left out while temporal anti-aliasing runs), the **tone map** (ACES, AgX, standard) and **color correction**.

- Depth of field focuses on what is in the middle of the view, or at the distance you set; perspective views only.
- The effects work on this viewport's picture. Softimage's grid, wireframe and manipulators are not affected, and
  the effects do not change renders.
- Bloom and lens flare come from what is brighter than the threshold: emission, highlights, the HDR background. The
  tone map applies to PBR materials and the HDR background; Phong and constant colours keep theirs.

### Motion blur

Tick **MotionBlur** on the Camera tab of the post effects. Moving objects and a moving scene camera are blurred along their movement
during the shutter, with sharp objects in front not smearing over those behind. **MotionMatchCycles** takes the shutter and its position
(`film_motion_shutter`, `film_motion_position`) from the Cycles film; otherwise set **MotionShutter** (frames) and **MotionPosition**
(0 opens at the frame, 1 centred, 2 closes at the frame: a trail behind, the default). Deforming meshes (envelopes, shapes, deformers)
blur along the movement of their points: once a mesh's points have moved at a frame change, they are also read at the shutter time
(one more evaluation of that mesh per frame). Hair, ICE strands and ICE particles cannot be read at another time, so with
**MotionStrands** (on by default, under the other motion blur settings) they blur along their own movement worked out at the frame:
particles by their `PointVelocity` (per second, at the scene's frame rate); without one, and for hair and strands, by how each point
moved since the read at the frame before (particles matched by `ID` when they have one, otherwise when their count is unchanged;
strands when their layout is unchanged, else an ICE strand goes with its particle's `PointVelocity`). Each shape or tube ring keeps
its size and turn and moves with its particle or point. So after a jump of more than 4 frames, or at the first frame after switching
the blur on, they are sharp until the next frame step; things that stand still cost nothing. The later points take one more vertex
buffer of the mesh's size, and the last two reads of the points are kept on the processor. ICE instances of objects blur with
their cloud's movement and, under **MotionStrands**, their particles' in the same way (each instance moves with its particle and
keeps its size and turn; a particle's `AngularVelocity` is not followed); this needs **Instancing** on (see
[ICE particles](#ice-particles)). Not blurred: model instances, displaced meshes, NURBS surfaces, the sky, see-through surfaces and
orthographic views.

### FX Tree over the viewport

On the **FX Tree** tab of the post effects page: switch on *Show an FX Tree in the viewport*, give the tree's name (default `FxTree`) and, if
you want, the operator to show. The picture goes through the tree's operators before the other effects of the page (tone map and colour
correction come after, unless *Tone map and color correction after the tree* is off, then the result is only clipped).

- An input operator (an image clip) whose name contains **viewport** stands for the viewport's picture. Other image clips and file inputs
  with a JPEG, PNG or BMP file are read as pictures too (drawn at their own size in the bottom left of a 1920 x 1080 frame). The tree's
  output operator (`ClipOutOp`) is what is shown; with none, the viewport shows the operator you double-clicked or selected in the FX Tree
  view, else the end of the longest chain from the viewport input. Name an operator in the settings to override.
- The tree is read again when it changes (parameter edits, curves, connections, operators added or removed) and follows the frame for animated settings.
- Almost all operators run on the GPU, runs of per-pixel ones in a single pass. **All the maths are models of Softimage's, tuned by eye
  against the FX Viewer, not copies** (the exceptions are MathComposite's arithmetic and the meaning of settings, which come from Softimage's own
  settings files). The full list and what is left is in `docs/PLAN_FXTREE.md`; `Application.XsiVkFxTree(Tree, Output)` reports how a tree reads.
  - *Colour:* Invert, Grayscale, Exposure, Gamma, Tint, HSVAdjust, ColorCorrect, RGB/Luma/CMYAdjust (with their curves), Fade Color,
    Log2Lin, Lin2Log, SwapComponent, PreMultiply, BitDepth (passed through).
  - *Composite:* Over, Composite (all four FG types, Matte port), Dissolve, Wipe, MathComposite (all eight operations), ColorPaste.
  - *Extract:* Luma, Chroma, Color, Hue, Difference and Comp Extract, Cutout (the keyers are not done).
  - *Blur and filter:* the blurs (Gaussian, Box, Fast with its Blur Type, Quartic, Directional, Radial), Sharpen, Low/High/Band Pass,
    Edge Detect (Sobel, Prewitt, Nevatia approximated), Median, Rank, Min/Max (search mode and tolerance), Despeckle, Degrain,
    Video Noise Removal, Convolution (11 x 11 matrix), Depth of Field (uses the viewport's depth).
  - *Transform and distort:* Transform3D, Crop, Resize (point or smooth), Swirl, Twist, Pinch, Spherize, BumpShade, BumpDistort, TurbDistort.
  - *Generate:* Grad (stops, Directional / Radial / Angular / Flame), Noise, NewGrain, LensFlare, FlareRing.
  - *Painterly Effect 1, 2 and 3:* all of them (Charcoal ... Crosshatch, Glass, Grain, Stamp, Sumi-e). Add them from the FX Tree's Ops menu.
- **Obey Matte** is applied by per-pixel operators; blurs, filters, warps and the painterly effects ignore it.
- Not done: the keyers, Shape Paste / Cutter, Comp / Chroma Adjust, Peel, the parser and expression operators, time, tracking, Morpher and
  Warper. An operator the viewport cannot run is passed over (its first input goes through) and the add-on logs which ones.

## ICE particles

Point clouds are drawn with their particles' shapes: each particle's `PointPosition`, `Size` (times `Scale`), `Orientation`,
`Color` and `Shape` place a copy of a small shape, and a cloud's copies are one mesh with the cloud's material (the colour
multiplies it, like vertex colours). Shapes: sphere, box, cylinder, capsule, cone, disc, rectangle and blob; points and
segments are small octahedra. The shapes get coarser as a cloud grows, and a cloud stops at 3 million vertices (the report
says how many particles were left out). `Application.XsiVkStale()` lists each cloud with what was read. The capsule's length is
a guess.

ICE instances (Set Instance Geometry, Instance Shape: an object or a group) show the instanced object's own meshes with their own
materials, placed as Sycles renders them: the object's meshes keep their place relative to it, and it is scaled by the particle's
`Size` times `Scale`, turned by `Orientation` and put at `PointPosition` in the cloud. A branch reference brings the object's
children too. A hidden object is still instanced. As in Sycles, a cloud without a `Size` attribute shows no instances, and the
older instance shape type (an index without an object) is a sphere. Not followed: `ShapeInstanceTime` (animated instances show
the object as it is now), particle colour on instances.

With **Instancing** (on by default, in the effects settings under Volumes) all the instances of one mesh in a cloud are drawn
together: one draw a pass for each mesh and material of the instanced object, however many particles show it, with each
instance's place read on the graphics card. A mesh is then tested against the view and the lights once, by the box around
all its instances, so a cloud partly out of view still draws all of them (the graphics card drops the ones outside), and it
counts as one caster for the shadow maps. Ray tracing still sees every instance on its own, up to the card's limit of ray
tracing instances. The places take 112 bytes an instance, sent to the card with each frame drawn. Switched off, each instance
is an object of its own as before, without motion blur (worth trying if instances look wrong). A mesh whose material is a
volume is never instanced. `Application.XsiVkStats()` says how many of the items drawn were instanced and how many instances
each had on average.

## Hair and ICE strands

Hair objects and ICE strands are drawn as thin tubes, one mesh an object, lit and shadowed like any mesh.

- Hair: as many hairs as Cycles (Sycles) renders (Total Hairs times Strand Multiplicity), read through the render hair
  accessor, each as thick as its radius. A Hair Renderer shader is drawn the way Sycles renders it: a glossy hair tinted from
  Root to the tip colours A and B (Tip Balance decides how many get which), blended over the Crossover Center and Range.
  Hair is read again at a frame change only when its emitter changes shape with time (or the hair itself is animated).
- Strands: a particle with a `StrandPosition` array is a strand from its `PointPosition` through those positions, as thick as
  its `StrandSize` there (else its `Size`), in its `Color`; the particle's own shape is then not drawn.

Tubes have 6 sides, fewer when there are many strands; past 3 million vertices every k-th strand is drawn. The view reads
them again when they change (grooming, parameters, the emitter deforming).

## Model instances

Instances are drawn shaded, lit and shadowed like any mesh, reusing the model's geometry, so many of them cost little
memory. Their places follow Softimage's own rules, nested and unevenly scaled instances included (compared pixel for
pixel with Softimage's renderer). As in Softimage, an instance shows what is visible in its model: hiding an object hides
it in the instances too, while **Instance Master Hidden** hides only the model's own object. A selected instance shows
its wireframe. Materials are the model's.

A model's lights shine from each of its instances too, turned and placed with it (hiding the instance switches them off).
They count towards the scene's lights and the shadow-casting ones like any other light.

Not covered: visibility overrides set on an instance apart
from hiding the whole instance, the view menu's Instances switch, and geometry other than polygon meshes.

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
  20 unit (2 m) grid with a planar UV projection, tiled through a cycMapping node.
- Displacement is wired to the material's Normal (bump map) port, and the meshes get a **CyclesMesh** property with
  linear render subdivision so that Cycles has points to move. Materials imported by earlier versions have it on the
  Displacement port, where it does nothing: drag it to the bump map port and add the property, or import again.

## Render frames to files

Vulkan View Options > **Render frames to files (PNG, MP4)...** opens the settings: first and last frame (from the
render options' frame range), step, passes per frame, folder (default: the project's `Render_Pictures`), file name
(default: scene name + `_vulkan`) and *Make an MP4 (ffmpeg)*. **Render** draws each frame as the Vulkan view would, through
the current pass's camera, at the pass's picture size (the pass's own size when it overrides the format, else the
render options' size). Each frame is settled first: it is rendered again until its passes (soft shadows, occlusion,
anti-aliasing) are done, up to the set number. The pictures are `name.0001.png` and so on; with step 1 and two frames
or more, `ffmpeg` (if on `PATH`) also makes `name.mp4` (H.264, CRF 18) at the scene's frame rate. A Vulkan view must
be open; the progress bar can cancel. Scripting: `Application.XsiVkRenderFrames()` uses the `XsiVkRenderFrames`
property on the scene root (created by the menu entry).

## Softimage freeze during imports

Softimage 2015's render core can start a second render thread on the same object. The two then lock each other up, or,
when the core pauses (as when the FBX importer adds a material), one takes the "quit" signal meant for the other, and
Softimage freezes for good. Bridge imports ran into both, also with a render region open.

While the add-on is loaded no second thread is started, and as a fallback a pause that has not ended after half a second
sends the signal again; the script log says when either was needed. Three calls inside `rendercore.dll` are redirected in
memory (no file is changed). On a build whose code differs from 2015 SP2's it stays off, with a warning.

Test (calls the installed render core): add Softimage's `Application\bin` to `PATH`, then
`build\render_stall_test.exe "C:\Program Files\Autodesk\Softimage 2015 SP2\Application\bin"`.

## Isolate Selection

A view's isolation (**F5**, *Isolate Selected* and its related commands) hides the other objects in the Vulkan view too,
along with their shadows and reflections. Softimage does not tell add-ons what a view has isolated, so after an isolate
command the view finds out by asking Softimage what it would draw. This takes a moment on a heavy scene (about a second
for 96 meshes), and objects outside the camera's sight are settled as they come into view. An isolation changed without
one of the `Isolate...` commands (if a menu entry runs none) is not noticed until the next one.

## Current limits

- Materials come from XSI's own OpenGL translation of each one (what its Textured view uses): diffuse colour or the
  current image, per polygon cluster, with that material's current UVs. The Constant shader takes no light.
- **Texture shaders** wired into a surface's diffuse (or colour) input: the tiling they all have (repeats, alternate,
  min and max) as Softimage's renderer applies it, for the Image shader and for these procedural textures:
  Checkerboard, Grid and Gradient are worked out by the add-on; Cell, Cloud, Fabric, Flagstone, Fractal, Marble, Ripple,
  Rock, Snow, Terrain, Vein and Wood by Softimage's own shader, so the pattern is the renderer's (Snow lies on the faces
  that look up). Textures reached through mixers and other colour or scalar nodes are put together with Softimage's
  shaders and drawn into one picture over one square of the UVs; a node that needs more of the renderer than its own
  settings is named in the script editor. Tiled pictures used for bump, normals or transparency follow their tiling too. UVs outside 0..1 repeat
  the picture here; the renderer leaves them black.
- **Transparency** of Phong, Lambert, Blinn and Strauss shaders, as a value or a picture (with its scale, invert and
  use-alpha settings), mixed over what is behind as the renderer does it, through several see-through surfaces; a
  picture of plain holes is cut out instead and casts their shadows, other see-through surfaces cast a shadow in
  proportion to how solid they are.
- **Refraction:** a transparent surface's `index_of_refraction` above 1 bends what is behind it (with **Refraction** on
  in the effects settings). With ray tracing the view is bent going in and coming out, and the transparency applies at
  both, as in Softimage's renderer; without it, it is bent once. Such a surface shows in ray traced reflections as
  something seen through, and casts a shadow in proportion to how solid it is. Indices below 1 are treated as 1. With an index of 1, a closed object lets its transparency through once
  here and twice in the renderer, so it looks brighter here.
- **Reflectivity** of the same shaders, as a value or a picture (with its scale, invert and use-alpha settings): that
  share of the surface's own light gives way to what it mirrors, matched against Softimage's renderer. It uses the
  **Reflections** settings (ray traced, or found on the screen). Where there is nothing to mirror it mirrors black, or
  the environment when the view has one. The glossy spread (0 sharp, 1 and above fully blurred) is matched by eye.
- **Bump maps** from a picture or a procedural texture: the **Bumpmap** shader (strength by `scale`, in world units) and an Image shader's
  own **Bump** option and the **Bumpmap Generator** (both by `factor` and `step`, in UVs), matched against Softimage's
  renderer, including that an Image shader wired into a surface's Bump input adds its colour to the normal too. A normal map on the same material takes precedence. A picture used
  only for bump, transparency or normals is not painted on the surface.
  A procedural texture (or nodes over one) is drawn over one square of the UVs for this, and its own Bump follows its
  repeats. In one case the view differs from the render on purpose: Softimage's renderer draws flat with the
  **Bumpmap Generator** over a procedural texture, while the view shows the bump. Use the **Bumpmap** shader or the
  texture's own Bump if the render is to show it.
- A picture wired **straight into a bump port**, with no bump node, is read as Softimage's renderer reads it: its
  colour is a direction in world space (red, green, blue as x, y, z). In the material's Bump Map port it takes the
  place of the normal; in the shader's bump input it is added to it.
- **Normal map nodes** (XSINormalMap2/3) on either of those two ports; the bump input adds the map's normal to the
  surface's, as the renderer does. The viewport works out tangents from the UVs, so it needs no tangent property.
  It always reads the map as an ordinary tangent-space normal map. Softimage's renderer does so only with the node's
  **Unbiased Tangents** and **Unbiased Normal Map** boxes off; with them on (the default) its result is skewed, and
  the viewport does not copy that.
- Pictures are shown at their full size. Plain JPEG, PNG and BMP files are read from disk, several at once, which is
  much faster than going through Softimage; other file types, image sequences and clips with edits (crop, flip, colour
  correction and the like) are read through Softimage. Painting that has not been saved to the file does not show.
- Polygon mesh subdivision follows the viewport level (numpad + and -, up to 6). NURBS surfaces are drawn as XSI's own tessellation with smooth normals (no subdivision level, UVs only when XSI gives them).
- Normal maps connected to a material's `normal` port through a normal map shader (`XSINormalMap2`, also inside a
  compound), as tangent-space maps with per-triangle tangents taken from the UVs; those shaders' own settings are not
  read (a cycNormalMap's Strength and the Vulkan PBR node's Normal scale are). `Application.XsiVkFlipNormals()` turns the green channel over.
- Phong highlights for Phong and Blinn materials: XSI's specular colour and decay, or an image wired to the surface
  shader's `specular` input; the shader's "Enable Specular" switch is honoured.
- Up to 1024 scene lights (point, infinite, spot) with their colour, spot cone and **Light Falloff** (linear or light
  exponent, from Start to End, as Softimage's renderer does it; with Match Cycles, lights fall off as in Cycles
  instead), a fixed ambient; a
  headlight when the scene has none. Past 16, see [Many lights](#shadows-occlusion-reflections-and-bounce-light).
- Without bounce light the environment reaches surfaces even where they are hidden from the sky.
- Visibility is read from each object's visibility property; hiding by scene layer may not be honoured.
- A frame change, a transform or a visibility change looks at every visible mesh's points and updates those that moved.
  A parameter of a mesh (or of something under it) also reads that mesh again in full, and a shader parameter reads the
  materials again. Only changes to the scene root and to geometry approximation read everything. The object list is
  rebuilt only when objects are added or removed.
- A parameter that changes a mesh's shading without moving its points, set on another object, is not followed
  (`Application.XsiVkRefresh()` reads everything again).
- Deforming a dense mesh is limited by Softimage's own evaluation of it.
- Drags are followed only while a mouse button is held (and not while it is moving the view's camera).
- While a non-mesh object (bone, control, lattice, curve) is selected, every visible mesh is checked at each redraw so
  that drags show live. A mesh that deforms another mesh updates it only when XSI sends a change event.

## Build and test

`XSISDK_ROOT` overrides the default location of the Softimage SDK.

    .\build.bat
    build\interop_test.exe

When the Vulkan SDK's validation layer is installed, `interop_test` runs with it and with synchronization validation, and fails on any
warning or error it reports (`--no-validation` turns it off). In Softimage, `XSIVK_VALIDATE=1` turns the layer on and writes what it says
to the report.

After editing a shader: `python tools/mkshaders.py`.

## Layout

| Path | Contents |
|---|---|
| `src/interop.*` | Vulkan device matched to the GL context, shared colour and depth images, semaphores, composite quad |
| `src/gl_api.*` | OpenGL entry points and the context report |
| `src/plugin.cpp` | Softimage add-on: context audit, the `XsiVulkan` view mode, events and commands |
| `src/scene_mirror.*` | Copies the scene's polygon meshes into the renderer and keeps them current |
| `src/instance_place.*` | Where model instances put their meshes |
| `src/displace.*`, `src/displace_test.cpp` | True displacement on the processor: splitting and moving a mesh, and its tests |
| `src/gpu_split.inc`, `shaders/split.*`, `shaders/displace.comp` | The same on the graphics card (tested in `src/interop_test.cpp`) |
| `src/megascans.*` | The Quixel Bridge importer |
| `src/render_stall.*` | The render core freeze workaround |
| `src/match_cycles.*`, `src/color_lut.*` | Match Cycles: the render's light units and view transform |
| `src/xsi_definitions.cpp` | The "Vulkan PBR" Render Tree node and the environment settings property |
| `src/raytrace.inc` | Acceleration structures for the ray traced effects |
| `shaders/place.glsl`, `shaders/*_placed.vert` | Instanced items (ICE instances): each instance's place, read by the vertex shaders built with `PLACED` |
| `src/environment.*` | Reads .hdr panoramas and prepares diffuse and specular environment light |
| `src/scene_timing.*` | Spike 5: timing of geometry reads and counting of scene events |
| `src/interop_test.cpp` | Standalone pixel-checked test, no Softimage needed |
| `shaders/`, `tools/mkshaders.py` | GLSL and the SPIR-V generator (`src/spirv.h`) |
| `third_party/sky` | Blender's sky model for the Sky Texture (Hosek-Wilkie, BSD-3-Clause; Nishita single and multiple scattering, MIT), unchanged |
| `third_party/vulkan` | Khronos headers (Apache-2.0); `vulkan-1.dll` is loaded at run time |
| `workgroup/` | Build output, laid out as a Softimage workgroup |

No Autodesk SDK files are copied into this folder. The build reads the installed SDK.

The plan the project started from is in [docs/PLAN.md](docs/PLAN.md).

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
