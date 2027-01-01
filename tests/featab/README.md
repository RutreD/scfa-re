Feature on/off capture scripts (see tests/lights/ingame for how the test hooks are installed): `featab_scene.lua` stages the scene
(`AB_SCENE = 'static'`), `featab_camera.lua` runs `AB_STEPS` (console commands per step, camera presets) with a numbered marker in the frame's corner,
`steps_*.lua` are step lists (shadow filter levels, ambient occlusion levels, filter-off comparison, the ray-traced features, the look at Balanced and with everything on), and `scfa_frames`
(`tools/frames`) takes the last picture of each step out of a `SCFA_GAL_DUMP_DIR` folder, cuts out a part, puts the steps side by side and says how far apart they are:

```
cmake -P tools/frames/Build.cmake
build/frames-tool/scfa_frames strip <folder of the pictures> tests/featab/steps_sf.lua out.png 400,300,900,700 2 <step> <step>
```

`scfa_frames light` measures how much light a lamp added around a point, against pictures of the same view without it.
