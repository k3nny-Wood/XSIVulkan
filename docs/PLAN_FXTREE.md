# Plan: FX Tree effects live in the Vulkan viewport

Goal: the way Blender shows the compositor over the Eevee viewport, the Softimage FX Tree (the compositor the user already
knows) can be shown over the Vulkan viewport, in real time. Written 2026-12-04 after reading Blender's source
(projects.blender.org/blender/blender, `main`, 2026-12-04). Paths below are in that repository.

## 1. How Blender does it (what we copy)

| Idea | Where | What it means for us |
|---|---|---|
| The compositor is a library that only needs a **Context**: where to get passes, how big the picture is, where to write the result. The viewport is one Context, a final render another. | `compositor/COM_context.hh`, `draw/engines/compositor/compositor_engine.cc` | Keep the tree evaluator separate from Vulkan. A small `FxContext` interface (get pass, write viewer, shader cache) is all it needs. |
| The viewport **shares its own GPU textures** as the render-layer inputs: the engine's pass textures, or its colour texture as "Combined" (`get_pass_result`, `share_data`). No copy, no file, no CPU. | `compositor_engine.cc` lines ~258-340 | Our `hdr` image (RGBA16F) is the Combined/Image pass, `depth` is Z. We already have both on the GPU. |
| The node tree is **compiled into a stream of operations, evaluated eagerly** in schedule order. Results are **reference counted** and released when their last user has run. | `COM_node_tree_evaluator.hh`, `COM_result.hh`, `intern/scheduler.cc` | A small topological schedule plus a pool of temporary images with reference counts. The pool is what keeps memory flat. |
| **Pixel nodes are fused.** A contiguous run of per-pixel nodes (colour correction, exposure, gamma, invert, hue/sat, curves, mix, set alpha...) is compiled into one shader and run in one pass. A node that has to look at neighbours (blur, glow, lens distortion, filter) is its own operation with its own passes. | `COM_pixel_operation.hh`, `COM_shader_operation.hh`, `intern/node_tree_evaluator.cc` (`is_pixel_node`, `should_compile_pixel_compile_unit`) | Cheap nodes cost almost nothing. We do the fusing by **generating GLSL text** per fused run and compiling it to SPIR-V (see 4). Blender's list of fusable nodes: alpha convert, alpha over, brightness/contrast, channel/chroma/colour/difference/distance/luminance key, colour balance, colour correction, colour spill, combine/separate colour, exposure, hue correct, hue/sat/value, invert, normal, posterize, RGB curves, RGB to BW, set alpha. |
| Everything else is an **operation class** with hand-written compute shaders. | `nodes/composite/nodes/node_composite_*.cc`, `compositor/shaders/*.glsl`, `compositor/algorithms/` | Our "non-pixel" nodes: blur, glow, lens distortion, filter, tone map, defocus, etc. |
| Heavy stuff is **cached** (blur weight tables, bokeh kernels, LUT-like resources) per context. | `compositor/cached_resources/` | Cache by parameter hash; rebuild only when a parameter changes. |
| **Intermediate precision is half float** in the viewport (full only if the scene asks), which is what makes it cheap. | `compositor_engine.cc` `get_precision` | Our images are already RGBA16F. Keep it. |
| Effects that need data the viewport does not draw (a pass that is missing) **return an "invalid pass"** instead of failing; unsupported nodes are skipped. | `get_pass` / `get_invalid_pass` | Same rule: a missing pass becomes a black image, an unsupported operator passes its main input through, and we tell the user which. |
| Bloom = progressive **half-size down-sample chain, then up-sample and add** (not one big blur). Gaussian blur has several algorithms by size: separable weights, recursive (Deriche / van Vliet) for large radii, a down-sampled blur for very large. | `nodes/composite/nodes/node_composite_glare.cc` (`execute_bloom`), `shaders/compositor_glare_bloom_*.glsl`, `compositor_symmetric_separable_blur.glsl`, `algorithms/*gaussian*` | Reuse the same shapes. Our `fx_half`, `fx_blur`, `fx_bloom` passes are the beginnings of it. |
| Blender's **"scene compositor effects"** (a short list of effects on the scene, no node tree) is evaluated by the same engine. | `COM_scene_compositor_effects_operation.hh` | Our existing **XsiVkPostSettings** (bloom, flare, DOF, vignette, CA, FXAA, tone map, colour correction) is the same idea. It stays; the FX Tree is added next to it. |

Not copied: Blender's GPU-material compiler (it builds the fused shader out of Blender's own node graph); we write a small
generator instead. The CPU fallbacks (we have none; the GPU path only). Anything needing OpenColorIO at run time (we
already bake a colour table, `color_lut.cpp`).

## 2. What the Vulkan viewport already has

- Scene passes: `hdr` (RGBA16F), `depth` (R32F, also the D32 depth for the test), a G-buffer of RGBA16F attachments, glass depth.
- A fixed post chain: `fx_bright` -> `fx_half` -> `fx_blur` (5 levels, across/down) -> `fx_bloom` -> `fx_composite` (DOF, flare,
  vignette, CA, FXAA, tone map, colour table) -> `fx_present` (`src/interop.cpp` ~480-505, ~1450-1470, shaders `fx_*.frag`).
- A render-pass/pipeline builder (`MakePass`, `BuildPipeline`, `FullScreen`) that draws a full-screen triangle with a fragment
  shader. Fragment passes are enough for everything in the first steps; compute can be added later for the big blurs.
- Shaders are compiled offline to SPIR-V and embedded (`Code(k_*_frag)`, `spirv.h`).

So the missing pieces are: reading the FX Tree, a way to run a *variable* chain instead of the fixed one, and generated
shaders for fused nodes.

## 3. The Softimage side (unknown, to be checked first)

Everything depends on this; it is step 0 (section 6):

1. Can an FX Tree be walked from the object model? Expected: `Application.ActiveProject.ActiveScene.FxTrees`, each an
   `FxTree` with `FxOperators`, each operator with `Parameters`, `InputPorts`, and the ports' `Source`. Print the list and
   every operator's `Type` / `ProgID` / parameters for a tree that uses the operators we care about.
2. How does an operator say "I am the viewer / output"? Which operators are *inputs* (image clip, render pass, scene)?
3. Which operator types exist in 2015 SP2 and which are worth supporting (the list in section 5 is from memory).
4. Can a change be detected cheaply (a timer comparing a hash of all parameters, or a siOnValueChange event on the tree)?
5. Can we add our own operator type? (Only matters for the "GPU FX nodes" idea; not needed here.)

The viewport plugin runs inside Softimage's process, so it can read the object model on the main thread (as the scene
mirror, `scene_mirror.cpp`, already does for meshes and materials). The tree is **snapshotted** (a flat list of nodes with
types, parameter values and links) into the plugin's own structure whenever it changes; the render thread never touches the
object model.

## 4. Design

```
Softimage FX Tree --(main thread, on change)--> FxGraph snapshot (plain data)
                                                     |
                      render thread, every frame:    v
   hdr + depth --> [ scheduler: topological order, ref counts ] --> operations --> result image --> fx_composite/present
```

- **FxGraph**: nodes `{id, type, params, inputs[(node, output)]}`. A `Source` node kinds: `Scene` (the viewport picture:
  `hdr` colour + `depth`), `Image clip` (a file, loaded once as a texture), `Constant`.
- **Evaluator** (renderer side, no Softimage calls): schedule -> walk -> for each operation take or allocate output images
  from a **pool** keyed by (size, format), run, and release inputs when their reference count reaches zero. Same as Blender.
- **Pixel fusion**: consecutive pixel nodes whose inputs come from outside the run or from each other are merged. For a run
  we **emit one GLSL fragment shader** (each node contributes a small function body, parameters in a uniform buffer so a
  slider drag does not recompile), compile it (see below) and cache the pipeline by the run's structure hash.
- **Neighbourhood nodes** are hand-written passes: blur (separable weights up to a radius, down-sample chain beyond it),
  glow/bloom (the down/up chain), lens distortion, filter (3x3 kernels), tone map, defocus (reuse our DOF), crop/transform/scale
  (a sampling matrix, can usually be fused into the next sampler).
- **Output**: where the tree's final operator output goes. Mode A: replace the picture before the existing `fx_composite`
  (tone map etc. then apply on top, which is what a Blender user expects: tree first, then the view transform). Mode B: the
  tree result is final (a switch for people who put their own tone map in the tree).
- **Missing data**: an operator that needs a pass we do not make (cryptomatte, motion vectors, Z of other layers...)
  returns black/passes through, and the viewport shows a one-line note listing skipped operators (log + a read-only text
  parameter on the property).

### Compiling generated shaders

The plugin currently embeds precompiled SPIR-V. A generated shader needs a compiler at run time. Options, in order of
preference:

1. Ship **glslang** (or **shaderc**) as a small DLL next to the plugin; license is permissive; generating GLSL text and
   compiling takes milliseconds. It is the least work.
2. Write a tiny **SPIR-V emitter** for the fused subset (arithmetic, a few functions). More work, no dependency; only if (1)
   is unwelcome.
3. Avoid generation: one **uber-shader** with an array of node records interpreted per pixel (loops over a small program in a
   storage buffer). Slower per pixel and harder to keep in registers, but no compiler needed. Fallback only.

Recommendation: (1). The rest of the plan does not depend on the choice.

## 5. Operator coverage (first version)

The Softimage list is **to be confirmed in step 0**; names from memory. Mapped to Blender's equivalents and our shaders.

| FX Tree operator (likely) | Kind | Blender reference | Notes |
|---|---|---|---|
| Color Correct / Color Balance / Hue-Sat / Brightness-Contrast / Gamma / Invert / Posterize / Levels | pixel (fused) | `color_correction`, `color_balance`, `hue_saturation_value`, `brightness_contrast`, `gamma_correct`, `invert`, `posterize` | First step, all fusable. |
| Color Curves | pixel + 1D LUT texture | `rgb_curves` | Bake the curve to a 256-entry texture. |
| Mix / Composite / Add / Multiply / Over (alpha) | pixel, two inputs | `alpha_over`, `mix` | Needs the alpha convention decided once (premultiplied). |
| Blur (Gaussian, box, directional) | neighbourhood | `blur`, `directional_blur`, `compositor_symmetric_separable_blur.glsl` | Separable passes; down-sample chain for big radii. |
| Glow / Bloom | neighbourhood | `glare` (bloom), `compositor_glare_*.glsl` | Our existing chain, parameterised. |
| Lens Flare / Star / Streaks | neighbourhood | `glare` modes | Our flare, later. |
| Vignette-like masks (ellipse, box) | pixel | `ellipse_mask`, `box_mask` | Fusable. |
| Sharpen / Filter / Edge | neighbourhood | `filter` | 3x3 kernel pass. |
| Tone map / Exposure | pixel | `tone_map`, `exposure` | Overlaps with our tone map: decide ownership (mode A/B above). |
| Transform / Scale / Crop / Flip / Translate | geometry | `transform`, `scale`, `crop`, `flip`, `translate` | Fold into the next sampler where possible. |
| Defocus / Depth of field (needs Z) | neighbourhood | `defocus`, `bokeh_blur` | Reuse our DOF; uses the viewport depth. |
| Fog (Z-based), Depth combine | pixel + Z | `depth_combine`, our fog | Needs depth. |
| Anything else | passes through; listed as "not shown in the viewport" | | |

## 6. Steps

0. **Probe the FX Tree** (half a day). With the XSI MCP: list FxTrees, walk one with a typical chain (clip -> colour correct
   -> blur -> glow -> output), dump operator types, parameters, ports. Time one frame of the real FX Tree for comparison. Decide
   the Softimage-side snapshot format. Finish the operator table above from the real list.
1. **Evaluator skeleton, no Softimage** (1-2 days). `FxGraph` data + scheduler + image pool + one operator (exposure/gamma),
   run between `hdr` and `fx_composite` with a hard-coded two-node graph. Test with the existing viewport test harness
   (`interop_test.cpp`): compare against a CPU reference on a gradient image.
2. **Snapshot + live link** (1 day). Read an FX Tree through the object model into `FxGraph`, change detection, a toggle on
   the Vulkan view options ("FX Tree: <tree name>, on/off", mode A/B).
3. **Pixel fusion + generated shaders** (2-3 days). glslang, shader generator, pipeline cache, uniform-buffer parameters.
   The colour-type operators work.
4. **Neighbourhood operators** (2-4 days): blur, glow (re-parameterise ours), filter, transform, defocus.
5. **Polish**: skipped-operator report, a size guard (viewport smaller than the tree's expected resolution), timing log per
   operation, a handful of presets.
6. (Optional, later) **GPU nodes for real renders**: the same shaders behind a Softimage custom operator, if step 0 item 5
   says the SDK allows it. Separate project; shares the shader code.

Each step ends with a visual check in Softimage with a screenshot of the viewport (PrintWindow of the app only), as with the
rest of this add-on, and a side-by-side against the real FX Tree output for the supported operators.

## 7. Risks

- **The FX Tree object model may be thin** (step 0). Fallback: read the tree from its saved/exported form, or restrict the tree
  to what a script can reach.
- **Parity.** The real FX Tree is 8-bit/float CPU with its own filter shapes. Blurs and glows will match in character, not
  pixel-for-pixel. Colour operators can be made to match closely; test each against the real result and note the gaps.
- **Runtime shader compilation** adds a dependency (glslang). Acceptable; fallback is the uber-shader.
- **Memory**: a long tree with many full-size temporaries. The reference-counted pool bounds it to the widest cut of the graph.
- **Viewport-only data.** Grid, wireframe, manipulators are not in `hdr`; effects will not touch them (same as our current
  post effects).

## 8. Step 0 results (2026-12-04, Softimage 2015 SP2, probed through the XSI MCP; data in `fx_operators_2015sp2.json`)

The FX Tree object model is enough. Everything the snapshot needs can be read from a script, on the main thread.

| Question | Answer |
|---|---|
| Create / find a tree | `Application.CreateFxTree()` makes one named `FxTree`; find it with `Application.Dictionary.GetObject("FxTree")`. It is **not** a child of the scene root's `NestedObjects` (that list had no FxTree), so trees are found by name; listing every tree in a scene still needs a way (to try: `Application.FindObjects`, or the `Update FxTrees` command's data). |
| Walk the operators | `tree.FxOperators` (a collection). Each operator: `.Name`, `.Type` (the operator type, e.g. `GaussianBlur`, `ColorCorrect`), `.EffectID`, `.PositionX/.PositionY`, `.Parameters` (every parameter readable by `ScriptName`), `.Parameters("Active")`. |
| Read the links | `op.ConnectionCount`; for each index `op.GetConnectionName(i)` ("Input", "Background", "Foreground", "Matte", "Z Depth", "Obey Matte", "Output"), `op.IsInputConnection(i)`, `op.IsMaskConnection(i)`, `op.IsConnected(i)`, `op.GetConnectedOperator(i)` (an error when not connected). The **Output** port's `GetConnectedOperator` returned the *downstream* operator in the test (one of possibly several). So read links from the **input** side: for each operator's input ports, take `GetConnectedOperator`, and you have every edge. |
| Make a link | `Application.ConnectFxOp(upstream, downstream, 1)`; the port index argument picked "Input" of the downstream operator. |
| Make an operator | `Application.AddFxOp(tree, "<Type>")`; the type names are the 92 `*_IllFx.spdl` files in `Application\spdl` (listed in `fx_operators_2015sp2.json`; 85 of them were creatable by name, the 7 that were not are `Peel, Expression, FieldReverse, Push, ConvolutionFilter, CompositeKeyer, MatteExtractKeyer`). |
| Inputs | `Application.AddImageClipFxOp(tree, clip)` makes a `ClipInOp` ("FromClip_<name>"), one `Output` port. `Application.AddPassInputFxOp(tree, pass, "Main")` makes a `FileInputOp` ("Default_Pass_Main"): it reads the pass's rendered file, not the viewport. The viewport source will be a **new, virtual node** in our snapshot: any `ClipInOp`/`FileInputOp` that the user marks (a naming convention, or a property on the tree) is replaced by the viewport picture. |
| Change detection | `tree.HierarchicalEvaluationID` changed (2 -> 3) when one operator parameter was edited, and when operators or links change it should too. Polling it each timer tick is the cheap trigger; only re-snapshot when it moves. (`EvaluationID` stayed 0, do not use it.) Operator moves (`PositionX`) are irrelevant and do not matter to us. |
| Run the real tree for one frame | **Not solved.** `RenderFxOp` rejected every argument shape I tried (tree, operator, interactive true/false), `op.Render(...)` said "Invalid argument". It probably needs an output (file) operator and a particular call form. `op.EvaluateAt(frame)` returns an evaluation object immediately (0 ms, so it is lazy). Not needed for the live viewport (we compute on the GPU), only for the later parity comparison; find the right call when we get to step 5. |
| Custom FX operators | `FxOperator` has `AddCustomOp` / `AddScriptedOp` (these add ordinary custom operators to the operator object, not new FX types); I found no way to register a new FX operator *type*. So GPU-accelerated real FX nodes (step 6) look **unlikely** in 2015 SP2. Not pursued. |

### The real operator set (92 types) and what it changes in the plan

There is **no** Glow, Bloom or Tone Map operator. The FX Tree's own way to glow is blur + composite (`MathComposite`, `Over`, `Composite`); the viewport tree will do the same. So the glow/bloom in the plan's table is not a node; Blender's `glare` is only a reference for the *efficient* blur chain. The nodes that matter, with their ports and parameters as read from Softimage:

| Group | Operators (ports) | Kind |
|---|---|---|
| Colour | `ColorCorrect` (Input, Comparison, Obey Matte; shadows/midtones/highlights/master: gain, gamma, offset, contrast, hue shift, saturation, channel mixing matrix, curves, regions), `HSVAdjust`, `RGBAdjust` (curves), `CMYAdjust`, `ChromaAdjust`, `LumaAdjust`, `CompAdjust`, `Tint` (R,G,B, mode, mix), `FadeColor`, `Grayscale` (RWeight, GWeight, BWeight), `Invert`, `Lin2Log`, `Log2Lin`, `BitDepth`, `SwapComponent`, `PreMultiply` | pixel (fusable). `ColorCorrect` is the big one: ~200 parameters, but they are all per-pixel arithmetic and curves. |
| Compositing | `Over`, `Composite`, `MathComposite` (math op + mix), `ColorPaste`, `Dissolve`, `ZComp` (BG/FG + their Z) | pixel, two or four inputs |
| Blur | `GaussianBlur` (Width, Height in pixels, Accuracy %), `BoxBlur`, `FastBlur` (Size, type), `DirBlur` (direction, length), `RadialBlur` (centre, zoom, angle), `QuarticBlur`, `LowPassFilter`, `HighPassFilter`, `BandPassFilter`, `SharpenFilter`, `MedianFilter`, `RankFilter`, `MinMaxFilter`, `EdgeDetect`, `DespeckleFilter` | neighbourhood |
| Depth | `DepthOfField` (Input, **Z Depth**; flength, nearfocus, farfocus, scale, maxcoc, filter, maxz), `ZComp`, `Grad` | needs Z: our depth image (R32F) |
| Geometry | `Transform3D` (26 parameters), `Resize`, `Crop`, `Push`, `Pinch`, `Spherize`, `Swirl`, `Twist`, `TurbDistort`, `BumpDistort`, `Warper` | sampling |
| Generators | `Grad` (gradient with many stops), `Noise`, `NewGrain`, `GrainComp`, `LensFlare` (38 parameters), `FlareRing` | pixel / procedural |
| Time and fields | `LinearTimeBlur`, `GaussTimeBlur`, `LinearRetime`, `RetimingFilter`, `Interlace`, `Deinterlace`, `PullDown`, `FieldFilter`, `FieldReverse` | need frame history: **not supported** in the viewport |
| Keying/mattes | `Keyer`, `ChromaExtract`, `ColorExtract`, `HueExtract`, `LumaExtract`, `DifferenceExtract`, `CompExtract`, `MatteExtractKeyer`, `Cutout`, `ShapeCutter`, `ShapePaste` | later, per-pixel |
| Other | `Tracking`, `Morpher`, `Wipe`, `SmpteWipe`, `Peel`, `Expression`, `PixelParser`, `ComponentParser` | not supported at first |

The "Obey Matte" port exists on almost every operator (a mask input that limits where the effect applies, by the matte's channel: `Cnx*Select` / `Cnx*Invert` parameters pick which channels of which input). It must be honoured, because it is how people restrict a grade to a region; in the shader it is `mix(input, effect, mask)`.

### Consequences for the plan

1. **Step 1-2 stand** as written. The snapshot (`FxGraph`) is read exactly as described: operators by `Type`, parameters by `ScriptName`, input edges from `GetConnectedOperator` on each input port, plus `Active`.
2. The **operator table in section 5** is replaced by the table above. First implementation order: `ColorCorrect`, `HSVAdjust`, `Grayscale`, `Invert`, `Tint`, `FadeColor`, `Lin2Log`/`Log2Lin`, `Over`/`Composite`/`MathComposite` (fused pixel set); then `GaussianBlur`, `BoxBlur`, `FastBlur`, `DirBlur`, `RadialBlur`, `SharpenFilter`, `EdgeDetect`; then `DepthOfField`, `Transform3D`/`Resize`/`Crop`, `LensFlare`.
3. **Glow** is not a node, so a tree that wants a glow builds it the Softimage way (blur the bright parts, add back). It will then run as written. The efficient half-size chain from Blender is still the right way to implement the *big* Gaussian blurs.
4. **Parity checks** (step 5) are against the real FX Tree and need the correct render call (not found yet), or against files the user renders from the tree.
5. **Viewport source node**: how the user says "this is the viewport picture" is open. Proposal: an `ImageClip` named `VulkanViewport` (any placeholder image), and the add-on substitutes the live picture for every `ClipInOp` fed from that clip.
6. Step 6 (GPU nodes for real renders) is dropped from the plan for now (section 8, last row of the first table).

## 9. Step 1 done (2026-12-04): the evaluator skeleton

- `src/fx_graph.h/.cpp` (no Vulkan, no Softimage): `Graph` / `Node` (Softimage operator type, `active`, input node per port, parameters by script name),
  `Compile` (depth-first schedule from the output, bypass of inactive and unknown operators with a list of what was skipped, runs of
  `Kind::Pixel` nodes fused into one `Operation` with its outside inputs and the outputs that leave it, split at `PlanLimits`, loops and bad
  links reported, an unused matte port noted), `Evaluator` (reference-counted results, a pool of images by size, `Stats`), the `Backend`
  interface and `EvalPixel` (the per-pixel reference the generated shaders will be checked against).
- Operators so far: `Viewport` (source), `Exposure` and `Gamma` (own names, parameters `stops` / `gamma`), `Invert`, `Grayscale`, `Over`
  (Softimage's own parameter names and defaults), `GaussianBlur` (a neighbourhood stub for the scheduler tests). Their maths is
  provisional: parity with the real operators is step 3.
- `src/fx_test.cpp` (built and run by `build.bat`): order, fusing, bypass, black inputs, loops, the input limit, image counts (three steps
  with a blur need two images), pool reuse, and pixel values against formulas written out again in the test. All pass.
- Vulkan: `FxState` in `interop.cpp` is the backend (RGBA16F images with their own framebuffer and descriptor set, handle 0 is the
  viewport's `hdr`); `shaders/fx_pixel.frag` runs a chain of up to five Exposure/Gamma steps; `RecordPost` runs the graph first when
  `PostEffects::fxTest` is set (`fxExposure`, `fxGamma`) and points the bloom, depth of field and composite passes at its result (mode A of
  section 4: the tree first, then tone map and colour correction). `interop_test.exe` checks it on the GPU (neutral changes nothing,
  exposure darkens, gamma lightens, back to unchanged).
- Not yet: any other fused program (step 3 generates the shaders), a way to switch it on from Softimage (step 2), the picture's alpha
  channel carries the glass flag (see `fx_half.frag`), so blur-like operators will have to leave alpha out of their sums.

## 10. Step 2 done (2026-12-04): the live link, with one open check

- `src/fx_tree.cpp` reads the tree through a VBScript procedure (`Application.ExecuteScriptProcedure`): the C++ SDK has no FxTree class.
  `VkFxId` (tree name -> `HierarchicalEvaluationID:operator count`) is polled at most every 400 ms while frames are drawn, and the script
  `VkFxRead` runs only when it changed or an event marked the tree dirty (a value change under the tree's name, `*FxOp*` commands,
  objects added or removed, scene opened). The text it returns is parsed by `fx::ParseTreeText` (in `fx_graph.cpp`, tested in `fx_test`).
- **The tree's output operator is `ClipOutOp`** (Softimage adds it when a tree is made from a clip). It is the output when present; else
  the last operator nothing uses; or the operator named on the settings page. `ClipOutOp` is a pass-through in the evaluator.
- The viewport source is an input operator (`ClipInOp` / `FileInputOp`) whose name contains "viewport" (any case).
- Settings (`XsiVkPostEffects`, tab **FX Tree**): `FxTreeOn`, `FxTreeName`, `FxOutput`, `FxToneMap` (off: the tree's result is only clipped).
  `PostEffects::fxGraph` / `fxVersion` carry the graph to the renderer, which compiles it again when the version moves.
- The Vulkan program now knows `Invert`, `Grayscale` (Softimage's own parameter names), `Exposure`, `Gamma` and the output operator;
  everything else is passed over and logged ("not shown yet: ...").
- Verified: a real tree in Softimage 2015 SP2 (`Application.XsiVkFxTree`): clip input named VulkanViewport, Invert, Grayscale, ColorCorrect,
  and the automatic ClipOutOp read correctly (links, 17-222 parameters per operator); the plan fused Invert and Grayscale into one pass and
  reported ColorCorrect as skipped. The GPU side is checked by `interop_test.exe` with graphs built in the test (Grayscale, then Invert,
  and a changed version compiled again).
- **Not verified: the picture in a Softimage viewport.** In the test copy of Softimage the XsiVulkan view did not draw at all (even with the
  FX Tree off: the scene mirror reported 0 meshes and the viewport showed Softimage's wireframe), so the end-to-end look still needs a
  check in a Softimage where the viewport already draws (open the post effects page, FX Tree tab, switch it on).
- Not done: matte ("Obey Matte") ports are read but not applied; operators' parameter animation is read as the value at the current frame
  only when the tree is read again (a frame change does not mark the tree dirty yet).

## 11. Step 3 done (2026-12-04): fused colour operators, with a model instead of a reference

- **No glslang.** The fallback of section 4 was taken: one interpreter shader (`shaders/fx_pixel.frag`) runs a *program* that the host writes
  per run into a storage buffer (`t.fxProgram`, binding 9 of the scene set, 4096 vec4s, filled during recording and reused each frame).
  A run is up to 4 pictures in and 11 nodes (16 registers); each node is a step (kind, destination, sources) and its settings.
  Slider drags only rewrite the buffer; nothing is compiled. `PlanLimits` for the viewport are `kFxLimits` in `interop.cpp`.
- `fx::GpuProgramStep(node, out, capacity)` (in `fx_graph.cpp`) is the one place that turns a node into program vec4s, so the C++ reference
  (`EvalPixel`) and the shader read the same numbers. A run that wants several outputs is drawn once per output.
- New operators (Softimage's parameter names, real defaults read from 2015 SP2 with `AddFxOp`): `Tint` (mode 0), `HSVAdjust`,
  `ColorCorrect` (251 parameters: four sets Master/Shadow/Midtone/Highlight, each with a channel mix, hue shift, saturation, gain,
  offset, per-channel and luminance gamma/gain/offset/contrast and levels; sets at their defaults cost nothing), `Over` revised
  (coverage is the alpha, with the +2 "plain colour" marker decoded; `FGType` 0 = constant colour; the background's alpha stays).
  `OpDef::supported` lets an operator refuse settings it cannot show (Tint in modes other than 0 passes through and is reported).
- **What is a model, not a copy:** the order of operations inside a Color Correct set, the tonal weights of the three ranges (smoothstep
  of the luminance, since the region curves are not read), what `TintMode` 0 does, the order gain / offset / gamma in HSV Adjust.
  There is still no way to get one rendered frame out of the real FX Tree (`RenderFxOp` unsolved) to compare with, so these are the
  likeliest to differ from Softimage when compared side by side. FCurve parameters (curves, regions) are not read; "Obey Matte" is not applied.
- Checked: `fx_test` (identity, saturation, channel swap, hue shift, packing sizes, HSV, Tint, Over) and `interop_test.exe` on the GPU
  (Color Correct without saturation equals Grayscale, channel mix, HSV, Tint, Over, two fused branches). A real tree read by
  `XsiVkFxTree` in xsibatch: three connected operators come out as one fused run. Still not seen in a Softimage viewport.

## 12. Step 4, first part (2026-12-04): filters

- `shaders/fx_filter.frag` is one line filter (gaussian / box / quartic taps along a direction, at most 65 taps with a stride for big sizes,
  linear filtering fills the gaps); `fx::GpuFilter` (`fx_graph.cpp`) turns a node into one or two passes (+ an "add the original back"
  amount for `SharpenFilter`). The backend keeps one temp image between the two passes. The alpha (coverage) is never blurred.
- Operators: `GaussianBlur`, `BoxBlur`, `QuarticBlur` (Width, Height), `FastBlur` (Size), `DirBlur` (Direction, Length), `SharpenFilter`
  (Radius, EffectScale). A model again: gaussian sigma = size / 2, box radius = size / 2, quartic radius = size; sizes are viewport pixels
  (a render at 1080 and a viewport at 600 high will blur different amounts). Accuracy, filter types of `FastBlur` and `BlurMode` are not read.
- Not done: `RadialBlur`, `DepthOfField` (needs the viewport's depth as a second source), `Transform3D` / `Resize` / `Crop` (change the
  picture's geometry or size), `LensFlare`. Checked on the GPU in `interop_test` (blur bleeds across the red/green edge, flat areas stay,
  sharpen of nothing changes nothing); not yet seen in a Softimage viewport.

## 13. Step 4, second part (2026-12-04): depth of field

- `shaders/fx_dof.frag`: a gather blur on the picture with the viewport's depth (slot 2 of the pass's inputs, like the composite pass), 48 spiral
  taps, the radius of a pixel = 0 inside [nearfocus, farfocus], (near - z) / near in front, (z - far) / z behind, times `scale * flength * 0.3`
  pixels (24 at the defaults, scaled with height / 1080), limited by `maxcoc` (0 = none) and by 48; a sharp surface in front of a blurred one does not
  smear over it (as in the composite's own depth of field); the alpha is coverage-weighted and the +2 "plain colour" marker is kept.
- `fx::GpuDepthOfField` maps the node; the Z Depth port (and a node connected to it) is ignored without a note. The viewport's own
  "Depth of field" on the Camera tab is independent and still runs after the tree. Orthographic views have meaningless depth blur: not handled.
- Model, not a copy of Softimage's lens maths (`filter`, `maxz`, `preview` are not read). GPU-tested in `interop_test` (blurs across the edge
  outside the focus range, unchanged inside).

## 14. Step 4, third part (2026-12-04): Crop, Transform3D, RadialBlur

- `shaders/fx_geometry.frag` (one pass; the picture keeps the viewport's size): Crop shows the fill colour outside [Left, Right] x [Bottom, Top]
  (against 1920 x 1080), Transform3D moves / scales / turns about z with the first `posx`/`posy` as the position and the second (`posx#1`) as the pivot
  (a guess: the FX Tree has two parameters of each name), RadialBlur averages 32 taps from the picture to a copy zoomed by `Zoom` and turned by `Angle`
  about the centre. `fx::GpuGeometry` maps the nodes. Not done: perspective (FOV, rotx/roty), `Resize` and the size-changing parts of Crop,
  `LensFlare`. GPU-tested in `interop_test` (crop half, move half a picture, radial pull over an edge). Models again, not compared with Softimage.

## 15. Step 5, first part (2026-12-04): animation, Resize, clean-up

- A frame change marks the tree dirty (at most ten re-reads a second), so animated FX Tree parameters follow the timeline. The re-read is skipped
  when nothing changed (the text of the tree and the clicked operator are compared).
- `Resize` keeps the viewport's size: SclWidth / SclHeight (percent) scale about the centre, FlipHorz / FlipVert mirror, SclOffX / SclOffY move;
  a size in pixels (UsePixelSize) is not shown. The temporary selection log line and the views listing are gone from the selection poll.
- Open: LensFlare, curve parameters (RGBAdjust, LumaAdjust, CMYAdjust, the graphs of HSVAdjust and the curves of ColorCorrect: an FCurve can be baked
  into a 1D table), "Obey Matte" inputs, FadeColor, a way to compare with the real FX Tree's output.

## 16. Step 5, second part (2026-12-04): curves

- An FCurve parameter is read through the object model (`FCurve.Eval`, time 0..30 is input 0..1, values 0..1) as 64 samples: `name=@v0,v1,...` in the
  tree text; the untouched default straight line is sent as `@id` and left out. `Node::curves` holds them.
- GPU: a curve is 16 vec4s in the program buffer after its operator's settings, in the order of the bits of a mask vec4 (so only the curves that
  exist cost room); `curveAt` interpolates linearly. Program room per frame is 16384 vec4s.
- Operators: `RGBAdjust` (out = curve(in) per channel), `LumaAdjust` (the colour is scaled so its luminance becomes curve(luminance); `Mode` is not read),
  `CMYAdjust` (the complements go through the curves), `HSVAdjust` (R/G/B graphs after gain/offset/gamma, then L, then hue -> hue and saturation ->
  saturation in HSV), `ColorCorrect` (R/G/B curves after the contrast, L after its contrast, before the levels; the three region curves are the real
  weights of the shadow / midtone / highlight sets, the smoothstep guess is only a fallback).
- Still models: where in the chain a curve sits, what the L curve and the HSV graphs index. Not applied: Suppress / HR..LB graphs of HSV Adjust, Obey Matte.
- Checked: `fx_test` (curve parsing, RGB / Luma / HSV adjust values, packing size), `interop_test` (flipping curves equal Invert, through RGB Adjust and
  through Color Correct), and a real tree read in xsibatch (curves counted per operator).

## 17. Step 5, third part (2026-12-04): display mode, curve domain, timer, FadeColor

- The tree runs on display-referred values (setting FX Display, default on): the viewport picture is tone mapped first, the composite then does not tone map again.
- A curve is sampled over its real key range; a default curve (two keys, 0 -> 1, straight) is left out. `?dump` shows `name@t0/@t1/@v0/@v1`.
- A 300 ms timer re-reads the shown tree (curve edits raise no event) and redraws when it changed.
- `FadeColor`: the picture towards (R, G, B) by FadeLevel (GPU kind 12). `FadeUpDown` is not read.
- Open: LensFlare, "Obey Matte" inputs, HSV Suppress / HR..LB graphs, comparison with the real FX Tree.
- LensFlare (2026-12-04): GPU only, additive, kind 13 of fx_pixel.frag. The preset .pic picture is not read: a procedural flare (core, ring, ghosts, glow, star) stands in. Lights 1-3 (colour, position against 1920x1080), Intensity, FlareScale, FlareAspect, Star*, Glow* are read; CompMode is not.
- Compositing (2026-12-04): Composite (as Over, the Matte port is not used), Dissolve (kind 14), Wipe (kind 15: an edge crosses the picture at Angle, softness in pixels of 1080; Direction not read). A model.
- Image clips (2026-12-04): a `ClipInOp` that is not the viewport is an `ImageInput` source: the VBS reads the clip's `Source.FileName` (`@file=`, `;` and `%` escaped), the plug-in decodes it (`InteropSetPictureLoader`, WIC), keeps one texture per file and stretches it over the view (display values as stored). A pass input (`FileInputOp`) is preferred as the viewport when none is named "viewport". Not read: image sequences / movies (the first frame of the file), clip trimming, a pass input that is not the viewport. NOTE: build.bat does not run interop_test; run build\interop_test.exe (prints "interop test OK").
- Composite Matte port (2026-12-04): the foreground's coverage is multiplied by the matte's luminance (a model; its alpha too). The Obey Matte ports of other operators are still not applied.
- SwapComponent, Log2Lin, Lin2Log (2026-12-04): GPU kinds 16-18. Swap: each output channel from the source channel its setting names (1 R, 2 G, 4 B, 8 A). Log2Lin / Lin2Log: Cineon code curve (refblack, refwhite, FilmGamma) then the display Gamma; a model. Values below the reference black clamp to 0 in Log2Lin.
- Swirl, Twist, Pinch, Spherize (2026-12-04): fx_geometry.frag kind 3, models: Swirl turns the picture about the centre (Amount in degrees, strongest at the centre, zero at the Diameter), Twist turns it by an angle that grows along the Axis, Pinch scales towards / away from the centre, Spherize is a bulge. Interpolate is not read; the real strengths are unchecked.
- Filters (2026-12-04): EdgeDetect (Sobel on the luminance, Scaling, MinLevel; DetectType not read), MedianFilter / RankFilter / MinMaxFilter / MinMaxChanFilter (window up to 5 x 5 from Width / Height, per channel; Tolerance and SearchMode not read), LowPassFilter (gaussian of Radius), HighPassFilter ((original - blur) * EffectScale + 0.5 * Bias). Not done: BandPassFilter, DespeckleFilter. All models.
- Obey Matte (2026-12-04): for per-pixel operators (colour operators, Over, Dissolve, Wipe, FadeColor, LensFlare, curves, swaps...) a connected Obey Matte port limits the effect to where the matte is: result = mix(input, effect, matte luminance * coverage). The matte is another input of the fused run; the kind field carries its register (kind + 100 * (register + 1)). Neighbourhood operators (blurs, filters, warps) still ignore it and note it.
- Pictures at their own size (2026-12-04): an image input keeps its pixel size on the 1920 x 1080 frame, in the bottom left corner (as the FX Viewer draws it); the rest is empty (alpha 0 = transparent). Obey Matte treats the empty part of a matte picture as no mask (the effect shows there), the picture itself as luminance * alpha. Scale or move a matte with a Transform3D / Resize node after the image input. Transform3D and Resize still fill outside the picture with an opaque colour.
- Extracts (2026-12-04): LumaExtract / ChromaExtract / ColorExtract / HueExtract put a matte in the alpha (graph of the luminance, the chroma (max - min), the likeness to the colour (R,G,B) or to its hue; the graph is read when it is not the default line; PreMultiplyRGB multiplies the colour); Cutout (the matte's luminance becomes the alpha); PreMultiply (Operation 0 multiplies by the alpha, 1 divides). Models. Combine Matte inputs are not used. The alpha is shown as coverage, so a matte made here makes the viewport transparent where it is 0. Not done: DifferenceExtract, CompExtract, MathComposite, Keyer.
- Matte from an extract (2026-12-04): when the matte picture comes from an extract / Cutout operator its alpha is the matte (not its brightness; MatteIsAlpha walks the first inputs). Fixed a step size mismatch of the extract operators (one vec4 too many in the program) that corrupted the operators fused after them.
- Alpha shown over black (2026-12-04): when the tree's result carries an alpha made by an extract (MatteIsAlpha), the viewport shows colour * alpha over black (composite mode 5), as the FX Viewer does, instead of blending with the scene behind.
- Painterly set (2026-12-05): BumpShade (relief lit from LightDirection, tinted R G B), BumpDistort (picture moved along the bump matte's slope), TurbDistort (smooth lattice noise moves the picture; the attenuation matte is not used yet). Geometry kinds 5-7, second input = bump matte (unconnected = black = flat). All maths are models; the 2015 SP2 list has no Oil Paint / Cartoon node. Tests in interop_test (flat inputs give the picture back).
- Mosaic (2026-12-05): first painterly plugin effect (painterlyfx.dll, menu Ops > Painterly Effect 1/2/3, ~45 Photoshop-style filters; AddFxOp cannot create them in XSIBatch, add by GUI). Geometry kind 8; params TileSize/GroutWidth/LightenGrout/Opacity (names guessed from labels, unverified).
- Painterly batch 2 (2026-12-05): own models of Emboss, PosterEdges, Ripple, FilmGrain, HalftoneScreen, NeonGlow (geometry kinds 9-14; type/param names guessed from plugin labels, spaced and unspaced both accepted; defaults are Photoshop-like guesses).
- Painterly batch 3 (2026-12-05): own models of Charcoal, Chalk and Charcoal, Chrome, Craquelure, Dark Strokes, Dry Brush, Fresco, Watercolor, Graphic Pen, Smudge Stick, Spatter (geometry kinds 15-23; names/defaults guessed; type compared lower-case without spaces). Emboss/Poster Edges tuned against FX Viewer screenshots.
- Painterly batch 4 (2026-12-05): own models of Accented Edges, Angled Strokes, Bas Relief, Colored Pencil, Conte Crayon, Diffuse Glow, Glowing Edges, Ink Outlines, Note Paper, Paint Daubs, Palette Knife, Patchwork, Photocopy, Plaster, Plastic Wrap, Reticulation, Rough Pastels, Sponge, Sprayed Strokes, Stained Glass, Torn Edges, Underpainting, Water Paper, Texturizer (kinds 24-44, Kuwahara finishes 3-6). Names/defaults guessed. Fresco retuned from a comparison screenshot.
- MathComposite (2026-12-05): ops from MathComposite_IllFx.spdl (0 Add, 1 Sub, 2 Multiply, 3 Screen, 4 Xor, 5 Min, 6 Max, 7 Difference; A = Background, B = Foreground), MixLevel mixes with A. Pixel kind 22; CPU + GPU tests. Real arithmetic, not a model (clamp / alpha handling still guessed). The SPDLs in Application\spdl\*_IllFx.spdl list every operator's settings and enum choices.
- SPDL batch (2026-12-05): from Application\spdl\*_IllFx.spdl: DifferenceExtract (types RGB/R/G/B/HSV/Hue/Sat/Val, Gain, graph; pixel kind 23), CompExtract (R G B C M Y, graph; kind 24), ColorPaste (colour through the Matte port; kind 25), Noise + NewGrain (kind 26), FlareRing (kind 27), BandPassFilter (geo 47), VideoNoiseRem (geo 48), DespeckleFilter/Degrain (median, image mode only), Push (slide with border colour, geo kind 0); BitDepth/Interlace/Deinterlace pass through. Still open: Grad, ConvolutionFilter (11x11 matrix), ShapePaste/ShapeCutter, CompAdjust/ChromaAdjust (graphs), Peel, ComponentParser/PixelParser/Expression, time nodes, Keyer family (skipped by request).
- SPDL audit (2026-12-05): the painterly effects have *_PFx.spdl files in Application\spdl (exact setting names, ranges, enums). Fixed from them: Light Position enum is 0 Bottom,1 Bottom Left,2 Left,3 Top Left,4 Top,5 Top Right,6 Right,7 Bottom Right (was wrongly guessed); texture controls are TexType (0 Brick,1 Burlap,2 Canvas,3 Sandstone), TexLightPos, TexScaling, TexRelief; common Bg/Fg colours (BgR.. FgR..) used by Photocopy, Torn Edges, Reticulation, Halftone, Graphic Pen (bright = Fg, dark = Bg); Graphic Pen / Sprayed Strokes StrokeDirection enum. Non-painterly: Over/Composite FGType is 0 not pre-multiplied, 1 pre-multiplied, 2 on backing colour R G B, 3 on black (was wrongly 'constant colour when 0': that is why Composite needed 'premultiply on'); Wipe Direction enum (0 right to left, 1 left to right, 2 up, 3 down, 4 angle); FastBlur BlurType (- | \ / + X all); FadeUpDown and DissolveInOut now read (models). Remaining SPDL-vs-code checks still to do: MedianFilter/RankFilter/MinMax SearchMode + Tolerance, EdgeDetect DetectType, Resize filtering, Swirl range (-1..1), Cutout/Glass/Grain/Stamp/Sumi-e painterly nodes not done.
- 2026-12-07 painterly batch 5 (last of the Painterly Effect 1/2/3 list): Crosshatch, Cutout (painterly, registered as "PainterlyCutout" / "Painterly Cutout" because "Cutout" is the matte extractor), Glass (Blocks/Canvas/Frosted/Tiny Lens), Grain (all 10 grain types), Stamp, Sumi-e. Geometry kinds 49-54, settings names from the *_PFx.spdl files, all maths are own models (not compared with the FX Viewer yet). Stamp: bright = foreground colour, dark = background colour (as Photocopy; unconfirmed). If the real painterly Cutout arrives with the type name "Cutout" it will be read as the matte extractor: needs a user check.
- 2026-12-07 filter settings from the SPDLs: Median/Rank/MinMax now read Search Mode (Red/Green/Blue/Alpha/Luminance: the whole pixel with the picked rank of that value is taken; MinMaxChan keeps per-channel sorting) and Tolerance (model: a pixel within the tolerance of the result keeps its own colour); EdgeDetect reads Detect Type (Sobel, Prewitt, Nevatia approximated by a wider gradient); Resize Filtering Point = nearest pixel, the other filters stay bilinear. Swirl Amount unit cannot be taken from the SPDL (no range): left as degrees. Resize Fill Color not read yet.
- 2026-12-07 Grad and Convolution: Grad is a generator on the pixel interpreter (kind 28): up to 16 stops sorted by Pos (Pos below 0 = unused; names R/G/B/A with #n for stops 1..15, posx/posy start, posx#1/posy#1 end in pixels, y up), Linear/Cubic, Directional/Radial/Angular/Flame (Flame is my own noise model, no time), Repeat, Pixel Type RGB/RGBA/RGBA Premult. Defaults read from a real Softimage Grad: black to white, cubic, (0,0) to (359.5,287.5). Convolution (kind 29, 11 x 11 matrix Matrix<row>_<col>, only MatrixSize x MatrixSize about the centre used, row 0 at the top, Normalise divides by the sum): could NOT be created through AddFxOp headless, so defaults and the meaning of MatrixSize/symmetry are unverified.
