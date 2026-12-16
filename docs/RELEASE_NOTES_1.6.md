# XSI Vulkan Viewport 1.6: the rest of the Cycles nodes, IES lights, sharper procedural materials

Changes since 1.5.

Download `XsiVulkanViewport-1.6.xsiaddon` and install it over your old version as before: drag it into a Softimage 3D view, choose the User location, restart Softimage.

## Cycles nodes now drawn in the viewport

Every Cycles shader node is covered now except AOV Output and Camera Data, which have no meaning in a viewport.

- **Textures and colour:** Gabor, Sky (all four sky types, lights and shows like an HDR and casts the sun's shadow), White Noise, Vertex Color and Attribute (read by name), Separate and Combine Color, Vector Map Range, Mix Vector, Vector Rotate, Float Curve, Blackbody, Wavelength, Vector Curves, Hue Saturation Value, Gamma, RGB and Bright/Contrast.
- **Vectors and geometry:** Bump (on the Normal input), Vector Math, Normal, Tangent, Vector Transform, Object Info, Geometry, Hair, Particle, Point and Volume Info, Light Path (camera rays), Scene Time, Light Falloff, Ambient Occlusion, Bevel, Set Normal, Raycast.
- **Angle of view:** Fresnel and Layer Weight follow the view.
- **Shaders:** Metallic (both Fresnel models), Translucent, Sheen (also on the Principled BSDF), Holdout, Toon, Hair and Principled Hair, Ray Portal (drawn see-through), Volume Scatter and Volume Absorption (alone or mixed with Principled Volume).
- **Displacement:** Vector Displacement in object, tangent and world space.
- **Hair and ICE strands now read their Cycles material.** Before, they were plain grey.
- **Hair is lit by the scene's lights.** Area lights light a strand from several points over their surface, and a Principled Hair strand no longer glows with a flat brown fill in a world with no light.
- **Meshes without UVs** get generated UVs when a procedural material is on them, so Generated and Object coordinates show as in Cycles.

Most of these were checked against Cycles renders of the same scene.

## IES lights

- A cycIESTexture wired to the Strength of a Cycles point or spot light gives the light its IES profile. The file is read as Cycles reads it, and a rotated light turns its pattern. Matched against Cycles renders.

## Procedural materials

- New setting **Procedural resolution** (Effects settings, "Procedural materials"), 1024 by default; it was a fixed 512.
- The pictures are painted at 512 while the nodes are new or being changed, so dragging a slider stays quick, and sharpen to the setting's size by themselves about half a second after you stop.
- A change to a procedural value costs about half what it did.

## Speed

- Rough reflections are traced at half resolution (setting **HalfReflections**, on by default): about twice as fast, sharp reflections unchanged.

## Changed

- The frame rate readout moved from the top left of the view to the bottom right.

## Known

- Ray Portal: its Position, Direction and Color are not followed.
- IES Texture: a wired Vector or Strength on the node, area lights, and more than 16 different profiles are not followed.
- Hair: the Huang model is drawn as Chiang; Random Color, Random Roughness and a wired Tangent are ignored; hair on a mesh uses its UV directions.
- Vector Displacement in world space has not been compared with a render.
- A typed Direction on Set Normal has not been compared with Cycles.
