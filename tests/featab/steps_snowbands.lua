-- Hard-edged light and dark bands on fallen snow: which part of the picture draws them.
AB_PRESETS = {
    near = { 9, 0.7, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm', { 'ren_CloudShadows 0', 'ren_Grass 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'near' },
    { 'base', {}, 'near' },
    { 'noshadow', { 'ren_Shadows 0' }, 'near' },
    { 'notess', { 'ren_Shadows 1', 'ren_TerrainTessellation 0' }, 'near' },
    { 'filter0', { 'ren_TerrainTessellation 1', 'ren_ShadowFilter 0' }, 'near' },
    { 'cascades0', { 'ren_ShadowFilter 3', 'ren_ShadowCascades 0' }, 'near' },
    { 'noao', { 'ren_ShadowCascades 3', 'ren_AmbientOcclusion 0' }, 'near' },
}
