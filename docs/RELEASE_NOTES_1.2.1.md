# XSI Vulkan Viewport 1.2.1: AMD graphics cards, and fewer redraws

Download `XsiVulkanViewport-1.2.1.xsiaddon` and install it over 1.2 as before: drag it into a Softimage 3D view, choose the User location, restart Softimage. (Softimage shows the version as 1.2; the first lines of the report file `xsivk_report.txt` say `build 1.2.1`.)

## Fixed: crash on AMD graphics cards

On an AMD Radeon (tested on an RX 6900 XT) Softimage crashed as soon as a view was switched to XsiVulkan. The cause was AMD's OpenGL driver, which fails when it is given memory that Vulkan has made.

- On AMD cards the add-on no longer shares memory with OpenGL. Vulkan writes each picture into ordinary system memory and OpenGL reads it from there. Where the driver offers it, AMD's pinned memory is used, so the processor does not copy the picture.
- NVIDIA cards keep the shared-memory path as before.
- If something goes wrong the first lines of `xsivk_report.txt` (in your `%TEMP%\XSI_Temp_<number>` folder) say which mode is used (`sync`) and whether pinned memory is used.
- Switches, for testing: the environment variable `XSIVK_INTEROP` set to `semaphores`, `cpu` or `copy` forces a mode; `XSIVK_COPY_PINNED=0` turns pinned memory off.

## Faster: a picture that has not changed is not drawn again

Softimage redraws a view for many small reasons. When the view, the scene and the settings are the same as the last frame (and the still-view refinement is finished) nothing is rendered any more: the picture already held is shown again. This applies to every graphics card. `XSIVK_ALWAYS_RENDER=1` switches it off.

## Fixed: a possible flicker of depth

The Vulkan frame now waits for OpenGL at all stages. The depth picture was written earlier in the frame than the wait, so it could be overwritten while OpenGL was still reading the last frame's.

## Known

- AMD is tested by one user (RX 6900 XT); Intel is still untested.
- The Vulkan validation layer reports two things in the test scene that do not change the picture on the cards tried: an image read before anything has been drawn into it, and a descriptor set changed while a command buffer using it is being recorded.
- A picture that changes only with the timeline frame and not through any setting (for example an image sequence in an FX Tree) might not refresh if the rest of the view is still. If a view ever looks frozen, set `XSIVK_ALWAYS_RENDER=1` and tell us.
