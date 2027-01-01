-- M8: whole-frame cost with the prefs' ambient occlusion level, SCMP_009's dense forest, uncapped, grass on, full
-- snow: the middle view four times (runs alternate Off and High, so drift shows apart from the level).
AB_PRESETS = {
    mid = { 90, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm1', { 'ren_MaxFps 1000', 'ren_RenderScale 1', 'ren_Grass 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'mid' },
    { 'mid1', {}, 'mid' },
    { 'mid2', {}, 'mid' },
    { 'mid3', {}, 'mid' },
    { 'mid4', {}, 'mid' },
}
