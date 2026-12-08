# XSI Vulkan Viewport 1.2: what changed since 1.1

Download `XsiVulkanViewport-1.2.xsiaddon` and install it over 1.1 as before: drag it into a Softimage 3D view, choose the User location, restart Softimage.

## New: true displacement

The surface now really moves, so the outline, shadows, occlusion and reflections follow the relief.

- **Cycles materials:** wire a **cycDisplacement** node to the material's **Normal (bump map) port**. Sycles does not read the Displacement port, and neither does the view. As in Cycles, a mesh is only split when its **CyclesMesh** property or its render subdivision level asks for it.
- **Vulkan PBR node:** set **Displacement** to 1. 0 (the default) is the old parallax effect.
- **Finer near the camera:** meshes are split by their size on screen, and again once a moved camera comes to rest.
- **On the graphics card** where it can ray trace; otherwise on the processor, which takes several times as long. On a test canyon (RTX 4070, 2,000,000 triangle setting) the pause after a camera move is about a tenth of a second.
- The effect settings switch displacement off and set the most triangles a mesh may have (1,000,000 by default). While in use the card holds about 340 MB per 1,000,000 triangles of that setting.
- Limits: splitting is linear (the shape is not rounded), height pictures are used with 8 bits at 2048 texels or less, and NURBS surfaces and procedural heights are not displaced.

## New: tiling and blending two textures with a mask

Both use standard Sycles nodes, so Cycles renders the same material.

- A **cycMapping** on an image's Vector tiles and shifts it (Scale and Location).
- A **Mix** with a black and white mask picture on its Factor blends two layers (black = A, white = B), for base colour, roughness, normal and displacement height. Each layer and the mask can have their own tiling.
- Limits: two layers; no Mapping rotation; UV coordinates only. What the view cannot follow is said in the Script Editor.

## New: contact shadows

Short screen space shadows where stones, creases and objects meet a surface, for the HDR's sun and the first two shadow casting lights. On by default; the switch is in the effect settings.

## Also in this version

- A **cycNormalMap**'s Strength is now read.
- **Megascans importer:** displacement goes to the port Sycles reads, displaced meshes get render subdivision, and the grid made for a surface gets UVs. Materials imported by an earlier version still have displacement on the wrong port: drag it to the bump map port and add a CyclesMesh property, or import again.

## Existing scenes may look different

Displacement and contact shadows are on by default, and normal map strength and Mapping tiling are now followed.

## Unchanged

Install, requirements (Softimage 2015 SP2, Sycles 2.4.1, a Vulkan GPU; tested only on an RTX 4070) and the rest of the README.
