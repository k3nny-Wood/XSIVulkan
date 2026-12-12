XSI Vulkan Viewport - a Vulkan realtime view for Autodesk Softimage 2015 SP2 (64 bit, Windows)

REQUIREMENTS
  - A GPU and driver with Vulkan and the OpenGL external memory and semaphore extensions. The ray traced effects
    (reflections, shadows, ambient occlusion) also need Vulkan ray queries.
  - Tested on an NVIDIA RTX 4070 and an AMD RX 6900 XT with Windows 11 (AMD works through system memory). Intel is untested.
  - Sycles 2.4.1 (the latest; Cycles for Softimage) must be installed for this add-on to work correctly. Download:
    https://ssoftadd.github.io/syclesSecondGenPage.html
    The Cycles materials, Match Cycles (light units and colour management), the Cycles environment and background and the
    Megascans materials depend on it, and the view is tuned to match its renders.

INSTALL
  Drag the .xsiaddon file into a Softimage 3D view (or File > Add-On > Install), choose the User location, and
  restart Softimage. Check in the Plug-in Manager that XsiVulkanViewport is listed as loaded.

USE
  In a view's display mode menu choose Realtime Shaders > XsiVulkan. Meshes are drawn by the add-on; Softimage still
  draws the grid, selection wireframe, manipulators, nulls, curves, bones and cameras. The add-on's menu
  (Vulkan View Options) opens the environment, post effect and effect settings, and renders animation frames to
  PNG files and an MP4 (the video needs ffmpeg on PATH). The full feature list is in the
  README at the address below.

  If nothing shows, look at %TEMP%\XSI_Temp_<process id>\xsivk_report.txt (it is also logged in the Script Editor).

REMOVE
  Close Softimage, then delete the XsiVulkanViewport folder from your Addons folder (or uninstall it in the Plug-in
  Manager and restart).

GOOD TO KNOW
  - No Softimage file is changed. Scenes keep their settings in properties on the scene root (XsiVk...); a scene
    opened without the add-on simply ignores them.
  - The add-on draws polygon meshes, NURBS surfaces, hair, ICE particles, ICE strands, ICE instances and model
    instances. Everything else is drawn by Softimage on top.
  - Provided as is, without warranty. Please report what looks wrong.

Source: https://github.com/k3nny-Wood/XSIVulkan
