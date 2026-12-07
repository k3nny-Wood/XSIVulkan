# XSI Vulkan Viewport 1.1: what changed since 1.0

Written for: people who have 1.0 installed and want to know what they get. The package is `dist\XsiVulkanViewport-1.1.xsiaddon`
(install it over 1.0 as before: drag it into a Softimage 3D view, choose the User location, restart Softimage).

## New: the FX Tree shows in the viewport

1.0 had no FX Tree support. In 1.1 the viewport can show your FX Tree live (Post effects page, **FX Tree** tab). It follows the
operator you select, re-reads when you edit the tree, and runs the operators on the GPU.

- **Colour:** Invert, Grayscale, Exposure, Gamma, Tint, HSV Adjust, Color Correct, RGB / Luma / CMY Adjust with their curves, Fade Color,
  Log2Lin, Lin2Log, Swap Component, PreMultiply.
- **Composite:** Over, Composite (FG types, Matte port), Dissolve, Wipe, MathComposite, ColorPaste, and image clips as extra inputs.
- **Extract:** Luma, Chroma, Color, Hue, Difference and Comp Extract, Cutout.
- **Blur and filter:** Gaussian, Box, Fast, Quartic, Directional and Radial blur, Sharpen, Low / High / Band Pass, Edge Detect, Median,
  Rank, Min / Max, Despeckle, Degrain, Video Noise Removal, Convolution, Depth of Field.
- **Transform and distort:** Transform3D, Crop, Resize, Swirl, Twist, Pinch, Spherize, BumpShade, BumpDistort, TurbDistort.
- **Generate:** Grad, Noise, NewGrain, LensFlare, FlareRing.
- **Painterly Effect 1, 2 and 3:** every effect in the three lists.
- **Obey Matte** works on the per-pixel operators.

Read this before trusting a picture: the maths is the add-on's own model of each operator, matched by eye to the FX Viewer. Expect
differences in detail, most of all in the painterly effects, Grad's Flame type and Convolution (its defaults could not be checked).

Not done: keyers, Shape Paste / Cutter, Comp / Chroma Adjust, Peel, parser / expression operators, time, tracking, Morpher, Warper, matte
for blurs / filters / warps.

## New: NURBS surfaces

NURBS surfaces are drawn with Softimage's own tessellation and smooth normals (also across the seam of an open surface), and follow the
curve or surface while you edit it. 1.0 skipped them.

## New: Vulkan PBR node follows glTF 2.0

The **Vulkan PBR** render tree node (XsiVulkan > Vulkan PBR) now uses glTF's metallic-roughness model and its input names.

- **Base inputs:** Normal map with *Normal scale*, Ambient occlusion with *Occlusion strength*, **Emissive** (colour or picture) with
  *Emissive strength*, and a **Packed map** for glTF's occlusion / roughness / metallic picture. *Albedo tint* multiplies a picture on Albedo.
- **Extensions:** IOR, Specular and Specular color, Transmission (glass).
- **Layers on the base:** **Clearcoat** (own roughness, IOR and tint: a second highlight and mirror over the base), **Sheen** (colour and
  roughness: a soft glow at grazing angles, for cloth) and **Anisotropy** (strength and rotation: highlights stretch along the surface, for
  brushed metal). Pictures for these three (clearcoat normal, sheen colour, anisotropy direction) are not read.
- **Alpha:** *Alpha mode* opaque, mask or blend, with *Opacity* and *Alpha cutoff*. Mask cuts out texels, also from shadows; blend shows
  the surface over what is behind it (one layer, shared with glass; blended surfaces cast no shadow). The alpha comes from the albedo
  picture or a picture of its own.
- Not done: volume attenuation, texture transforms.

## New: more of Cycles materials is read

- The Cycles **Principled BSDF's Coat, Sheen and Anisotropic inputs** now show in the viewport (the same clearcoat, sheen and anisotropy
  as above), and so does **Alpha**: below 1, or an image wired to it, the surface blends.
- A picture on the **emission colour** is read (it used to count as flat white, so whole models glowed).
- Roughness or metallic coming through a **Separate Color** node now reads the green or blue of the picture (glTF's packed picture),
  not its red.
- Still not read: other Cycles shaders and mixes, procedural textures, mapping nodes, bump, thin film, pictures on coat / sheen / anisotropy.

## Also in this version

- **Memory and speed:** clips that show the same picture file share one texture (a hallway of 186 materials over 24 pictures loads in
  2.6 s instead of 40 s and no longer runs the video memory out). The viewport frees its copy of the scene after 30 s with no XsiVulkan
  view drawing, and leaves no temporary files behind (the rewritten FBX copies for Quixel Bridge imports are deleted at once).

## Unchanged

Install, requirements (Sycles 2.4.1, a Vulkan GPU with ray queries, tested only on an RTX 4070) and the rest of the README.
