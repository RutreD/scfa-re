# Virtualized geometry: what was measured, what was kept

The question: would a Nanite-like system (automatic levels of detail, clusters of triangles chosen per frame, drawing driven from the GPU) give Forged Alliance more detail up close and a higher frame rate in large battles, on Direct3D 12 and Vulkan?

The short answer for this game's models: triangles are not what a large battle's frame is spent on. With 8,000 units in view the frame is CPU-bound in the code that prepares each model for each draw, and cutting triangles by 90 % does not shorten it. What does is doing that per-model work once a frame instead of once per pass. So the parts that were built are small and separate, each behind its own switch, and the cluster system was not built. The one that shortens the frame, `ren_MeshBoneTexture`, is on by default on Windows, and so are the coarser lists for wrecks (`ren_WreckLod`); the others are off. Everything here is render only: nothing the sim reads or writes changed, and models, blueprints and replays are used as they are.

| Part | Switch | Result | State |
|---|---|---|---|
| Coarser triangle lists made from each model at its first draw | `ren_MeshAutoLod`, `ren_MeshAutoLodPixels` | up to 91 % fewer triangles drawn (2.34 M to 0.22 M at the widest zoom); the frame is as long as before at every zoom; tangent space is not fully kept | built, off by default |
| Wrecks drawn at every zoom, with those lists | `ren_WreckLod`, `ren_WreckLodPixels` | wrecks no longer end along a line when the camera is far out; 4,000 wrecks in view at zoom 450 add about 6 ms to a 28 ms frame, and 39 % of the models' triangles are saved there | built, on by default |
| Trees drawn at every zoom | `ren_FarTrees`, `ren_FarTreesPixels` | forests no longer vanish at one step of the zoom; at zoom 800 to 1,000, where they used to be gone, a frame of a map full of trees takes 1.8 to 3.4 ms longer on a TITAN RTX and less than 1 ms on a GTX 1060 | built, on by default |
| Bones once a frame, in a texture the shaders read | `ren_MeshBoneTexture` | the 8,000-unit battle's frame on Direct3D 12: 24.3 to 16.9 ms at zoom 90, 57.9 to 35.7 ms at zoom 160, 35.6 to 26.6 ms at zoom 260; on Vulkan 27.4 to 19.5, 53.5 to 33.1 and 30.3 to 24.9 ms; same picture | built, on by default on Windows |
| Ground mesh finer near, coarser far | `ren_TerrainNearDetail`, `ren_TerrainFarDetail` | at 2 near and 0.5 far: 74 % more ground triangles at zoom 160, 12 % fewer at zoom 450; the ground's passes stay under half a millisecond | built, defaults keep the original mesh |
| Debug view | `ren_GeometryDebug`, Ctrl+Shift+F10 | shows the above at work | built |
| Clusters of triangles with a per-frame cut (the Nanite core) | none | a typical unit is 9 clusters; nothing to cut | measured offline, not built |
| GPU-driven culling and indirect draws, visibility buffer | none | the GPU side is a few milliseconds; a per-model buffer kept on the GPU would remove the 16 ms of per-model CPU work left at zoom 160 and is the next step | assessed, not built |
| Generated levels cached on disk | none | generating takes 0.27 ms for a typical model, up to 30 ms for the largest, once; 0.36 s for the whole test run | not built |

## The models

All 2,306 `.scm` files of the game and FAF (`tmp` script over the unpacked archives):

| | models | triangles, median | 90th percentile | largest |
|---|---|---|---|---|
| Units, their most detailed file | 672 | 814 | 3,244 | 18,904 |
| Units, the blueprint's second file | 536 | 124 | 394 | 1,493 |
| Props, most detailed | 629 | 137 | 1,010 | 7,420 |

Half of the units' most detailed files have 256 triangles or fewer. A model's vertex is 68 bytes with one bone index, indices are 16-bit, and a blueprint's levels of detail are separate files chosen by camera distance.

## Where a large battle's frame goes

The test scene (`tools/scenarios/1p-meshlod-d3d12.yaml`): 8,000 land units of 28 kinds two units apart, 600 buildings and 48 experimentals, game paused, a 1600x1000 window, each camera held for four seconds per setting in two rounds. `SCFA_GPU_PROFILE` gives CPU and GPU time per render pass and per named region.

Direct3D 12, every switch off (the frame is capped at the display's 60 Hz, 16.1 ms):

| Camera | Frame, ms | GPU, ms | Models drawn, all passes | Draw calls for them | Triangles | Preparing the models' records and bones, CPU ms |
|---|---|---|---|---|---|---|
| Battle, zoom 30 | 16.4 | 6.9 | 2,845 | 264 | 1.43 M | 1.1 |
| Battle, zoom 90 | 24.3 | 8.9 | 23,050 | 1,299 | 9.64 M | 11.5 |
| Battle, zoom 160 | 57.9 | 12.2 | 66,072 | 2,324 | 9.39 M | 32.9 |
| Battle, zoom 260 | 35.6 | 7.4 | 62,320 | 816 | 4.25 M | 19.7 |
| Battle, zoom 450 | 16.2 | 3.4 | 15,519 | 56 | 2.34 M | 3.9 |
| Buildings, zoom 200 | 16.3 | 3.6 | 4,043 | 407 | 3.32 M | 1.6 |
| Experimentals, zoom 40 | 16.3 | 2.4 | 150 | 66 | 0.40 M | 0.1 |

At zoom 160 the GPU needs 12 ms of a 58 ms frame, and 33 ms of it is the CPU filling in each model's record and bones for each draw. Buildings and experimentals sit on the frame cap with every setting (48 experimentals at zoom 140: 1,618 model draws, 16.3 ms), so there is nothing to gain there.

Every unit is drawn through the skinned path (its turret, legs and barrels are bones). For each draw of each pass the original computes every model's bone transforms again and sends them as two arrays of 80 shader constants. So a draw carries 80 / bones models, and a frame with shadows draws each unit several times (the main view, and up to four shadow tiles).

## Coarser triangle lists (`ren_MeshAutoLod`)

When a model file is first drawn with the switch on, up to six coarser index lists are made from its own vertices with meshoptimizer 1.3 (`meshopt_simplifyWithAttributes`). Each has about half the triangles of the one before. Both texture coordinate sets and the normal weigh into the error, vertices on a texture seam or hard edge stay doubled, and a vertex where triangles of two bones meet is locked so no triangle changes bone. The vertex buffer is reused; the lists are appended to the model's index buffer. A model draws the coarsest list whose error, projected at its distance, stays under `ren_MeshAutoLodPixels` pixels of the view's width. The blueprint's own files are chosen as before; each gets lists of its own. Shadow maps use the view camera's choice.

Offline, over every model file: 604 of 672 units' most detailed files get at least one list, no triangle changed bone, no degenerate triangle was produced, and generation took 0.27 ms for the median model and 47 ms for the slowest. That is why there is no disk cache.

The lists are made on another thread since the wrecks use them (next section): a model is drawn with its own triangles until its lists are ready, a few frames later. Before that they were made in the frame that first drew the model, which is what the next numbers are from. The profile of the test run showed 0.2 to 6.5 ms a model averaged over a window of frames and 30.5 ms for the slowest single model (an experimental). So the frame that first showed a large model was one or two frames late, once a session per model file.

The profile sums 30 frames at a time, so the longest single frame is not known: the worst 30 frames, right after the switch was turned on in the battle at zoom 30, held 45 builds and 132 ms of them. Over the whole test run (nine scenes: 28 kinds of unit, 16 of building, 6 of experimental, with their own lower levels of detail) the lists were made 146 times and that took 0.36 s in all. They are made for each loaded mesh level, so a file two meshes share is processed twice.

The lists of the first four levels add 0.61 times a model's own triangles in 16-bit indices: 5.1 MB if every one of the game's 2,305 model files were loaded at once. Video memory in the game was not measured.

Tangent space is not fully kept, and neither are the edges of mirrored texture islands. Tangent and binormal do not weigh into the error.

Over all model files, the triangle corners whose stored tangent lies more than 60 degrees from the direction the texture gives on that triangle are 8.2 % in the models' own triangles and 10.7 %, 13.1 %, 16.6 % and 20.8 % in the first to fourth list. Corners whose handedness (normal, tangent, binormal) disagrees with their triangle's, which is what a triangle reaching across the edge of a mirrored island looks like, are 3.2 % in the models' own and 4.8 %, 6.4 %, 8.0 % and 9.5 % in the lists.

Weighing tangent and binormal into the error at 0.25, 0.5 and 1 moved these by less than a point, so that was not added. Locking the corners of every triangle whose corners differ in handedness was tried offline and does keep the islands apart. None of the 209,876 triangles the first list makes then reaches across a mirrored edge (12,228 of 229,532 without the lock), and none in the coarser lists.

It costs lists: 1,735 model files keep a first list instead of 1,766, 1,167 a second instead of 1,240, 606 a third instead of 724 and 243 a fourth instead of 312. The corners more than 60 degrees off fall only to 10.4 %, 11.6 %, 13.8 % and 16.7 %. The generator in the game does not have that lock yet, so with the switch on normal-mapped shading is slightly off on those triangles.

A model switches lists at a fixed distance with no band between going coarser and going finer, and each list is made from the model's own triangles, not from the list before it. A model at the threshold can therefore change lists from one frame to the next while the camera moves; no run moved the camera with the switch on.

In the engine, Direct3D 12, `ren_MeshAutoLodPixels 1`:

| Camera | Triangles, off | Triangles, on | Frame off, ms | Frame on, ms |
|---|---|---|---|---|
| Battle, zoom 30 | 1.43 M | 1.35 M | 16.4 | 16.3 |
| Battle, zoom 90 | 9.64 M | 7.89 M | 24.3 | 25.2 |
| Battle, zoom 160 | 9.39 M | 6.89 M | 57.9 | 55.1 |
| Battle, zoom 260 | 4.25 M | 1.95 M | 35.6 | 35.8 |
| Battle, zoom 450 | 2.34 M | 0.22 M | 16.2 | 17.2 |

Triangles fall by 6 % to 91 %, the frame does not get shorter: the differences are inside the spread between two measurements of the same setting. The mesh pass's GPU time at zoom 450 falls from 0.61 to 0.11 ms, which a frame capped at 16 ms does not show. Against the same camera without the switch, 0.4 % to 1.3 % of the screenshot's pixels differ by more than 8 of 255 at the battle's zooms up to 260 (small models' outlines and shading): not visible at a glance, but not the same picture. With 48 experimentals at zoom 140, 34 model draws took a coarser list and 2 % of the pixels differ: one experimental's outline, and the shield domes, whose moving pattern is drawn over fewer triangles. Off by default for both reasons. Vulkan gives the same triangle counts and the same answer: 27.4 against 27.4 ms at zoom 90, 53.5 against 52.7 ms at zoom 160, 30.3 against 31.9 ms at zoom 260.

## Wrecks at every zoom (`ren_WreckLod`)

A blueprint gives each level of detail the distance up to which it is drawn, and past the last one the model is dropped. For a unit that is right: its strategic icon has taken over by then. A wreck has no icon, and FAF's `Wreckage` shader does not read the value that fades a model out, so wrecks ended along a line across the ground that moved with the zoom (#1109). Of FAF's 599 unit blueprints with such distances, 245 stop at 215, and the wreckage that maps place stops at 70; the camera goes much farther out than either. Big wrecks end the same way, only later: a CZAR's at 1500, where it is still about 27 pixels across on a view 1920 wide. On Seton's Clutch a row of CZAR wrecks lost its far end at zoom 1500 and was gone at 1700. With the switch on the whole row stays at both.

With the switch on (the default) a wreck keeps its last level of detail past that distance until it is less than `ren_WreckLodPixels` pixels across (1), and it is drawn with the coarser lists of `ren_MeshAutoLod`, chosen the same way. A model counts as a wreck by its `Wreckage` shader, by a blueprint name that ends in `_wreck`, or by coming from `/env/wreckage/`. Everything else is drawn as before. `ren_WreckLod 0` brings the old distance back.

With 4,000 units and 4,000 wrecks at zoom 450 on Direct3D 12, 21 rounds of one-second windows gave a median of 27.9 ms with the switch off and 31.8 ms with it on. Compared round by round the difference is 5.8 ms, give or take 3.2, on a machine that ran other work too. That is about 1.5 microseconds a wreck, nearly all of it preparing the models on the CPU, so the coarser lists do not make up for it. They save triangles for the GPU: 0.79 of 3.02 million at zoom 260 and 0.23 of 0.59 million at zoom 450. At zoom 30 and 90 the pictures with and without them look the same side by side.

The scene that ray-traced effects see leaves out those wrecks that only this switch keeps in view and that are under 16 pixels across; bigger ones stay in it. Before the switch it held no wreck past that distance; with all of them in it the same comparison came to about 20 ms. At zoom 260, where shadow maps are drawn too, the difference was smaller than the noise of a busy machine (8 ms, give or take 18), so it is not known. The topographic view and the minimap follow the switch too, but FAF turns models off in both (`cam_DefaultMiniLOD 0`), so it shows only when that is set back to 1.

The coarser lists do not thin the wrecks out. Counting the pixels that differ from the picture without far wrecks, zoom 450 shows with coarser lists 99 % of what the wrecks cover with all their triangles on Direct3D 12, 100 % on Vulkan and 104 % on Direct3D 11.

## Trees at every zoom (`ren_FarTrees`)

Most trees share the farthest distance of their blueprints: of the original game's 109 descriptions of trees 37 have 700 and 31 have 750. Looking down, all trees of a map are nearly equally far away, so the forests of the whole screen vanished between two steps of the mouse wheel (#1189).

With the switch on (the default) a tree keeps its last level of detail past that distance until it is `ren_FarTreesPixels` pixels wide (1). Between three times that width and that width the trees of a forest go one after another. The turn of each comes from its place, so it leaves and returns at the same zoom. A tree that stands still keeps the record that its draws read; which trees to draw is chosen anew for each frame. A model whose trees are all nearer than its last distance is skipped as a whole, so near zooms pay nothing for it. Water does not mirror these trees, they throw no shadow (the shadow map ends at zoom 250, `ren_ShadowLOD`), and the ray-traced effects do not see them. They are drawn with all triangles of that level, also with `ren_MeshAutoLod` on, and `ren_GeometryDebug` does not tint them. 24 of the 109 descriptions have a limit of 175 to 300; those trees are now drawn at the zooms after it too. The trees of previews in the interface and the clutter on the ground keep their old limits. The original look is one switch away: `ren_FarTrees 0`, or the option Far trees.

One frame on SCMP_005, a map of 40 km with forests everywhere, at 1920x1080, no units but the commander and the game paused. Each value is the median of rounds in which the switch went off and on in turns; the difference is the median of the rounds' own differences, with the lowest and highest round in brackets:

| Zoom | TITAN RTX, Direct3D 12: off | on | difference | GTX 1060, Direct3D 12: off | on | difference |
|---|---|---|---|---|---|---|
| 300 | 4.5 ms | 4.6 ms | +0.2 (-0.6 to +1.0) | 4.6 ms | 4.6 ms | +0.1 (0.0 to +0.2) |
| 600 | 7.5 ms | 8.3 ms | +0.6 (+0.3 to +1.8) | 7.0 ms | 7.9 ms | +1.0 (-0.6 to +1.4) |
| 700 | 7.5 ms | 9.2 ms | +1.2 (+0.8 to +2.3) | 6.7 ms | 7.3 ms | +0.6 (+0.4 to +1.1) |
| 800 | 5.8 ms | 7.8 ms | +2.0 (-1.2 to +4.8) | 6.2 ms | 6.5 ms | +0.3 (0.0 to +0.7) |
| 1000 | 2.3 ms | 4.2 ms | +2.0 (+1.8 to +2.4) | 6.2 ms | 6.1 ms | +0.3 (-0.7 to +0.4) |
| 1300 | 2.4 ms | 4.3 ms | +1.9 (+1.5 to +2.4) | not usable | | |
| 1700 | 2.3 ms | 3.6 ms | +1.2 (+0.8 to +1.7) | not usable | | |

The TITAN's values are from two runs: 600, 700 and 800 from the first, the others from the second. The first gave +3.4 at 1000 and +0.9 (-3.2 to +2.3) at 1300. Zooms are left out of a run where other programs held the card, which shows in frames of 47 to 230 ms with the switch off too: 1300 and 1700 on the GTX 1060, 600 and 700 in the TITAN's second run, 1700 in its first. On Direct3D 11 the TITAN gave +1.0 at 600, +0.6 at 700, +1.8 at 800, +3.1 at 1000 and +1.8 at 1700, and at 1300 its frames took 16.7 ms with the switch off too; the GTX 1060 gave +0.2 at 1000 and nothing usable elsewhere. On Vulkan the picture is the same; its frames were held to 60 a second in that run, so its times say nothing. On the GTX 1060 the lowest and highest rounds lie on both sides of zero at 800 and 1000, so all that can be said is that it costs less than a millisecond there. No computer with a weak processor and no phone was measured.

## Bones once a frame (`ren_MeshBoneTexture`)

mesh.fx is patched in memory when it is built: its two constant arrays become reads of a texture, two texels to a bone. A model's bones are computed the first time a pass of the frame needs them and written to the texture; every later pass and shadow tile of that frame finds them there, and also reuses the model's formatted vertex record. A draw then carries as many models as fit its vertex stream instead of 80 / bones. A mesh.fx the patch does not recognise is left alone (a `Mesh bones:` warning says why), and so is one whose patched form does not compile.

Limits: the texture holds 262,144 bones a frame, eight times what the largest scene wrote (32,876). Beyond that it starts over within the frame. Forced in a test build with room for half the scene's bones, the picture stayed the same on Direct3D 12 and Vulkan. But every draw then sends the texture again (216 uploads, 221 MB a frame) and the frame took 127 ms against 58 ms with the switch off: past its capacity the switch costs more than it saves. Every upload sends the whole texture, so a frame that adds bones in several passes sends it several times; the test scenes sent it once a frame. A model's kept record serves a later pass only when that pass fades the model by the same amount, so a model fading out at the edge of its level of detail in one view is formatted again for another.

Direct3D 12, the 8,000-unit battle:

| Camera | Frame off, ms | Frame on, ms | Draw calls off | on | Records and bones, CPU ms, off | on | Pixels that differ, of 709,956 |
|---|---|---|---|---|---|---|---|
| Zoom 30 | 16.4 | 16.3 | 264 | 215 | 1.1 | 0.9 | 0 |
| Zoom 90 | 24.3 | 16.9 | 1,299 | 385 | 11.5 | 5.9 | 0 |
| Zoom 160 | 57.9 | 35.7 | 2,324 | 435 | 32.9 | 16.7 | 130 |
| Zoom 260 | 35.6 | 26.6 | 816 | 298 | 19.7 | 13.5 | 856 |
| Zoom 450 | 16.2 | 17.0 | 56 | 56 | 3.9 | 3.8 | 3,644 |

"Records and bones" is the per-draw preparation plus, with the switch on, the once-a-frame bone pass. At zoom 160 the frame rate goes from 17 to 28 a second: 32,876 bones of about 6,000 models are computed once and found again 17,037 times by later passes, and the texture upload is 2 MB once a frame (0.4 ms).

Pixels count as differing above 8 of 255, outside a pulsing interface button. The ones that differ are the glow of map markers and small lights on the interface's frame, which pulse with time (seen in the difference pictures), so over the models the screenshots match. At zoom 450 the models are far enough to be drawn without bones, so the switch changes nothing. With `ren_MeshAutoLod` on top the frame is the same as with bones alone (35.6 ms at zoom 160).

The slowest frames follow the average: the 99th-percentile frame at zoom 160 goes from 86.8 to 47.5 ms, at zoom 90 from 33.3 to 25.0 ms, at zoom 260 from 48.3 to 35.1 ms. The texture is 2 MB at this scene's 32,876 bones and 8 MB when full.

Vulkan, the same battle and window (the draw calls are the same as on Direct3D 12; the 99th-percentile frame at zoom 160 goes from 67.9 to 42.1 ms):

| Camera | Frame off, ms | Frame on, ms | Records and bones, CPU ms, off | on | Pixels that differ, of 709,956 |
|---|---|---|---|---|---|
| Zoom 30 | 17.9 | 17.8 | 1.1 | 0.8 | 0 |
| Zoom 90 | 27.4 | 19.5 | 13.4 | 6.6 | 0 |
| Zoom 160 | 53.5 | 33.1 | 31.0 | 15.7 | 689 |
| Zoom 260 | 30.3 | 24.9 | 17.2 | 12.8 | 1,012 |
| Zoom 450 | 16.5 | 16.7 | 3.4 | 3.5 | 218 |

The switch was turned on and off more than 30 times in each run (mesh.fx is built again each time) without a failed build, a lost device or a crash on either renderer.

It is on by default on Windows, where these runs were made; on the other platforms it is off until the scene has been drawn there. Three cases were run to decide that. With shadows off no later pass reuses a model's bones, and the model code still takes less CPU time a frame with the switch on: 12.3 ms against 15.5 to 18.2 ms at zoom 160, 5.8 against 7.1 to 7.8 ms at zoom 90, 1.3 against 1.5 to 1.6 ms at zoom 30, because a draw still carries more models.

In the split view, with the right half at about half the left's zoom, up to 939 models a frame are formatted again for the other view's fade and the picture is the same as with the switch off (0 pixels differ at zoom 90).

With every switch off, the model passes cost what they cost on the commit before this change: 46.8 ms (44.9 to 49.9 over twelve samples) against 47.7 and 46.6 ms at zoom 160, and inside the earlier commit's own spread at the other zooms. That comparison ran under the profiler, for which this change adds two timers a draw call.

The gain does not come from the profiler. With it off, on a machine that was also building, the frames of one four-second window a setting took 38 to 40 ms at zoom 90 with the switch off and 25 to 29 ms with it on, 78 to 82 against 53 to 55 ms at zoom 160 and 45 to 47 against 38 ms at zoom 260. Zoom 30 and zoom 450 showed no clear difference (17.8 against 19.3 ms, 24.1 against 22.7 ms).

Direct3D 11 was run once, at zoom 160 only: the frame went from 35.5 to 26.1 ms and the models' draw calls from 1,366 to 228, with 1,028 of 709,956 pixels differing. It draws the models in fewer passes there (5,464 reuses of a frame's bones instead of 17,037), so its numbers do not compare with the tables above. Direct3D 9 keeps the shader constants: mesh.fx is not patched there and the switch changes nothing (1,340 model draws at zoom 160 either way), while `ren_MeshAutoLod` works on it as on the others (6.10 M to 4.01 M triangles, 0.2 % of the pixels differ).

What is left at zoom 160 is 11 ms of copying records for 66,072 model draws and 5 ms of sorting them into draws; a record kept on the GPU across passes would be the next step.

## The ground (`ren_TerrainNearDetail`, `ren_TerrainFarDetail`)

The ground already has continuous detail. A quadtree over the height map splits a cell while the height error it would show exceeds a share of its view depth, cracks between cells of different sizes are stitched, and the mesh is made again when the camera moves. The two switches scale that error bound near the camera and far from it (blended between 100 and 400 world units of view depth). The finest mesh is one vertex per height sample; a mesh that would exceed its 65,000 vertices is made again coarser.

Direct3D 12, `ren_TerrainNearDetail 2`, `ren_TerrainFarDetail 0.5` against 1 and 1, ground triangles drawn a frame (all passes; Vulkan draws the same counts):

| Camera | 1 / 1 | 2 / 0.5 | Ground passes, CPU + GPU ms |
|---|---|---|---|
| Zoom 30 | 6,300 | 8,892 | 0.3, unchanged |
| Zoom 90 | 16,776 | 32,232 | 0.4, unchanged |
| Zoom 160 | 18,048 | 31,464 | 0.4, unchanged |
| Zoom 260 | 41,562 | 49,836 | 0.5, unchanged |
| Zoom 450 | 33,102 | 29,106 | 0.4, unchanged |

The ground costs so little either way that the switches are about looks, not speed. A finer near mesh follows small bumps and craters more closely (1 % to 13 % of the pixels change by more than 8 of 255), and the far mesh loses an eighth of its triangles without a visible change at zoom 450. The defaults are the original mesh. The mesh is made again when the camera moves; in the battle views one rebuild took 0.2 to 3.1 ms with either setting. The test cameras stood still, so what the two switches cost while the camera moves, and values above 2, were not measured.

`ren_TerrainTessellation` (Options, Ground depth) is separate and works with these. It splits the near ground's triangles on the GPU and sinks the new points by the ground texture, while the two switches here change the mesh the CPU makes from the height map, which is the mesh the GPU then splits. With it on, the battle at zoom 30 ran with every setting and the bone switch's picture was identical; the debug view's tint and counts show the CPU's mesh, not the GPU's split. That was one run and a look, not a measurement.

## The debug view (`ren_GeometryDebug`, Ctrl+Shift+F10)

Each model's team colour shows the triangle list it is drawn with: white for all of its own triangles, then green, yellow, orange and red for the first to fourth coarser list. The ground is tinted in the same five colours by the width of its mesh cells, with the cells' edges drawn: white where a cell is one height sample wide, then 2, 4, 8, and red for 16 or more. So the finer ground near the camera and the coarser ground far away show as bands.

Strategic icons are hidden while the view is on, because at a battle's zooms they cover the models; a paused unit keeps its icon and paused sign, as it does whenever icons are off. A panel on the left repeats both keys with the number of models at each level and of ground cells at each width, and lists triangles drawn and saved, draw calls and models per draw, and how the bones reach the shaders. `ren_ShowWireframe 1` adds the triangles' edges. Not built: a texture-coordinate checkerboard, cluster colours and an error heat map, which belong to the cluster system below.

In the test scene at zoom 160 the panel read: 62,292 models with all their triangles, 3,071 at level 1, 279 at level 2, 430 at level 3; 6.89 M triangles drawn of 9.39 M; 462 draw calls for 66,072 models; 32,876 bones of 6,055 models computed once and reused 17,037 times; ground 5,244 triangles from 2,706 vertices, drawn 6 times.

## Not built, and why

**Clusters with a per-frame cut.** meshoptimizer's `clusterlod.h` was run offline over every model at 128 triangles a cluster. A typical unit comes out as 9 leaf clusters (90th percentile 38), a typical prop as 2, and because clusters must not span bones a unit's clusters split further (median 4 of its 9 are cut by bone boundaries). With so few clusters per model there is nothing for a per-frame cut to choose between that the per-model lists above do not already give, while each cluster becomes its own draw range or needs a new GPU-driven path. Only the 27 models above 6,000 triangles would have a meaningful hierarchy.

**GPU-driven culling, indirect draws, vertex pulling, a visibility buffer.** The engine has the building blocks (`src/scfa/gal/GpuDriven.h`: buffers shaders read, compute dispatches, indirect draws; many passes use its buffers and compute dispatches, and the grass, the strategic icons and the range field draw with indirect draws). The GPU side of the mesh passes is a few milliseconds, so culling on the GPU or a visibility buffer would not shorten the frame. The per-model CPU work is another matter.

With the bone switch on, zoom 160 still spends about 11 ms a frame copying the records of 66,072 model draws and 5 ms sorting them. A per-model buffer kept on the GPU from frame to frame, drawn with indirect draws, is what would remove that.

It is the next step these numbers point to and it was not built. The vertex shaders of mesh.fx would have to fetch a model's record by index instead of receiving it with the vertices (a second patch of the kind `ren_MeshBoneTexture` applies), and the sorted order would have to last across frames. `ren_MeshBoneTexture` is the first part of that design, kept within the existing effect files so that FAF's own mesh.fx and every mod's shaders keep working.

**A disk cache for generated lists.** Not justified by what was measured: 0.27 ms for the median model offline, and 0.36 s for all the lists of the test run made in the game. The slowest single model took 30 ms, which no longer holds up a frame because the lists are made on another thread.

## Also checked, and not checked

Checked on the final code:

- One replay (26930624) on the Linux headless build of this tree: no mismatch at any of its 164 checkpoints. The headless program compiles none of the changed files.
- The game running, with the 48 experimentals and 1,000 of the battle's units walking a patrol (game option `MeshLodMove 1`, `/meshlodnopause`): no crash on Direct3D 12 with every setting in turn, and the walking models are whole in the screenshots with the bone switch on. With `ren_ModernLighting 1` as well, mesh.fx takes both patches and the frame at zoom 90 goes from 61 to 36 ms. Screenshots taken at different moments cannot be compared pixel by pixel, so this is a look, not a measurement.
- The Linux client builds and passes its 92 tests. The Windows x86 build drew the battle at zoom 160 on Direct3D 12 with every setting; with the bone switch on 421 of 709,956 pixels differ.
- A second game in one process: started straight into the test map with the bone switch on by default, the scenes ran under every setting, the session was restarted, and they ran again to the end with mesh.fx patched both times and no crash.
- Wrecks: with every seventh battle unit killed (game option `MeshLodWrecks 1`), the pictures at zoom 30 and zoom 90 are the same with the bone switch on and off (0 pixels differ). The same with ten kinds of aircraft and eight of ships added to the battle (`MeshLodMix 1`): 0 pixels differ at both zooms. The aircraft stood on the ground and the ships on land.

Not checked:

- a pixel comparison of animated models in motion;
- a lost device;
- a real multiplayer game or a replay with the switches on;
- props on their own: the map's trees are in every picture, but no camera looked at props alone;
- aircraft in flight, ships on water (their reflections), units under construction, and another army's units entering and leaving the fog of war: the test scene is one army's finished land units and buildings;
- a moving camera with `ren_MeshAutoLod` or the ground switches on;
- `ren_MeshAutoLod` together with the ray-traced options, whose rays are traced against a model's own triangles while a coarser list is drawn;
- a replay played in the game itself with the switches on (the replay above ran on the headless program, which has none of the changed code);
- a texture-coordinate checkerboard or an error view of the generated lists on real models: only whole-frame pixel counts and one synthetic seam test stand behind them;
- video memory and loading time in the game;
- Direct3D 11 and the x86 build beyond zoom 160, and building for macOS and Android;
- Direct3D 10: it stops at startup on the commit before this change as well (cartographic.fx does not build there), so nothing was drawn with it;
- a GPU-bound frame (a 4K window or a weak GPU): every run was a 1600x1000 window on one machine;
- what the switches cost while off, against a build without this change, with the profiler off (the comparison above ran under it).

## Reproducing

`tools/scenarios/1p-meshlod-d3d12.yaml` and `1p-meshlod-vulkan.yaml` describe the setup; `tools/scenarios/mesh-lod/analyze.py <run folder>` prints the tables and compares each setting's screenshots with the first setting's.
