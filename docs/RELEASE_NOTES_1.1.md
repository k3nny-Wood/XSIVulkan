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

## Also in this version

- The viewport frees its copy of the scene when no view draws, and leaves no temporary files behind.
- Alpha mask and blend, glTF 2.0 inputs on the Vulkan PBR node, one texture shared between clips using the same file, Separate Color
  channels and emission pictures in Cycles materials, and clearcoat, sheen and anisotropy in the PBR shader.
  (Several of these were added after the 1.0 tag on 2 December, so your copy of 1.0 may already have some of them.)

## Unchanged

Install, requirements (Sycles 2.4.1, a Vulkan GPU with ray queries, tested only on an RTX 4070) and the rest of the README.
