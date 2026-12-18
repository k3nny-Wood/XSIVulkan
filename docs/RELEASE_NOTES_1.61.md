# XSI Vulkan Viewport 1.61: second UV sets, see-through layers, more shadow casting lights

Changes since 1.6. A small update.

Download `XsiVulkanViewport-1.61.xsiaddon` and install it over your old version as before: drag it into a Softimage 3D view, choose the User location, restart Softimage.

## Fixes

- **Second UV sets.** A Cycles UV Map node now reads the UV set it names. Before, every UV Map node used the material's main UV set, so a mask or a decal laid out on a second UV set showed in the wrong place in the viewport (Cycles renders were right). This works in plain picture materials and in materials mixed by a mask or worked out from nodes, such as a Mix Closure of two Principled BSDFs.
- **See-through layers.** Cards and other alpha blended surfaces no longer show their rectangle over reflections where they are clear. Layers with PBR materials among them are mixed as light, so a layer keeps its brightness when something passes in front of it.
- **Normal maps facing away.** A surface turned away from the sky no longer picks up sky light because its normal map tilts towards it.

## New

- **Lights casting shadows** goes up to 64 (was 8). Shadow maps still stop at eight; the others cast ray traced shadows.
- A Mix, Invert, Bright/Contrast or curve node between a picture and the Principled BSDF's **Alpha** or **emission colour** is worked out, so a Multiply fades a mask.
