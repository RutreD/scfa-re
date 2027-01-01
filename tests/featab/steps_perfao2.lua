-- M8: one ambient occlusion level per run (from the prefs file), SCMP_009's dense forest, uncapped, grass on, full
-- snow: the middle and close views, then the middle view again (drift check).
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
    mid = { 90, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm1', { 'ren_MaxFps 1000', 'ren_RenderScale 1', 'ren_Grass 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'mid' },
    { 'mid', {}, 'mid' },
    { 'close', {}, 'close' },
    { 'mid2', {}, 'mid' },
}
