# XSI Vulkan Viewport 1.5: Softimage and Cycles materials, bump, transparency

Download `XsiVulkanViewport-1.5.xsiaddon` and install it over your old version as before: drag it into a Softimage 3D view, choose the User location, restart Softimage.

## Softimage's own materials

- Transparency of Phong, Lambert, Blinn and Strauss shaders, through several see-through surfaces.
- Reflectivity (value or picture, sharp or glossy) and refraction by `index_of_refraction`.
- Bump from pictures and procedural textures: the Bumpmap shader, the Bumpmap Generator and a texture's own Bump option. A picture wired straight into a bump port works too.
- XSINormalMap2 and XSINormalMap3.
- Texture tiling (repeats, alternate, min and max).
- Procedural textures, including Ripple, Snow, Terrain and Fabric, drawn with Softimage's own patterns; textures reached through mixers and other nodes.
- The Constant shader takes no light.

## Cycles materials

- Noise, Voronoi, Gradient, Checker, Brick, Wave and Magic textures, ColorRamp, Math nodes and a turned Mapping.
- Mix Closure and Add Closure of the common shaders.
- Object and Generated texture coordinates.
- Glass casts a full shadow, as in Cycles.

## Lights and transparency

- Light Falloff of Softimage's point and spot lights.
- Model instances carry their model's lights.
- Up to eight point lights cast shadows (before: one).
- Blended surfaces show one behind another, cast shadows in proportion to their alpha and show in ray traced reflections.

## Changed

- The settings group "Reflections (PBR materials)" is now "Reflections".

## Known

- Softimage's renderer draws flat with the Bumpmap Generator over a procedural texture; the viewport shows the bump. Use the Bumpmap shader or the texture's own Bump if the render is to show it.
- Procedural textures and mixed shaders are worked out into pictures on the UVs, so the mesh needs UVs and fine detail is limited by the picture's size.
- Cycles Bump nodes are not read yet.
