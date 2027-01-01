-- W1: the sea-bed scene's commander under snow (scene seabed, snow kept on): which pass makes their shadow paler than the bed around it. Each step
-- turns one feature off, then back on; 'water0' shows the bed with no water drawn over it.
LOOK = {
    'ren_AmbientOcclusion 4', 'ren_ShadowCascades 3', 'ren_ShadowFilter 3', 'ren_Fxaa 0', 'ren_Taa 1', 'ren_Sharpen 0.5',
    'ren_Grade 2', 'ren_TextureAnisotropy 16', 'ren_Atmosphere 1', 'ren_BloomWide 1', 'ren_DynLights 3', 'ren_Hdr 1',
    'ren_HdrCurve 1', 'ren_ModernLighting 1', 'ren_SkySim 1', 'ren_Clouds 1', 'ren_CloudShadows 0', 'ren_Weather 2', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0',
    'ren_HdrAutoExposure 1', 'ren_Grass 1', 'ren_TerrainTessellation 1', 'ren_GrassWind 0', 'ren_SunTestElevation 0',
}
AB_PRESETS = {
    above = { 28, 0.95, 30, 0, 0 },
    slant = { 24, 0.6, 30, 0, 0 },
}
AB_STEPS = {
    { 'warm', LOOK, 'above' },
    { 'base', {}, 'above' },
    { 'base_slant', {}, 'slant' },
    { 'shadows0', { 'ren_Shadows 0' }, 'above' },
    { 'filter0', { 'ren_Shadows 1', 'ren_ShadowFilter 0' }, 'above' },
    { 'absorb0', { 'ren_ShadowFilter 3', 'ren_WaterAbsorb 0' }, 'above' },
    { 'caustics0', { 'ren_WaterAbsorb 1', 'ren_WaterCaustics 0' }, 'above' },
    { 'ssr0', { 'ren_WaterCaustics 1', 'ren_WaterSSR 0' }, 'above' },
    { 'modern0', { 'ren_WaterSSR 1', 'ren_ModernLighting 0' }, 'above' },
    { 'dyn0', { 'ren_ModernLighting 1', 'ren_DynLights 0' }, 'above' },
    { 'ao0', { 'ren_DynLights 3', 'ren_AmbientOcclusion 0' }, 'above' },
    { 'weather0', { 'ren_AmbientOcclusion 4', 'ren_Weather 0' }, 'above' },
    { 'weather2', { 'ren_Weather 2' }, 'above' },
    { 'water0', { 'ren_Water 0' }, 'above' },
    { 'water0_shadows0', { 'ren_Shadows 0' }, 'above' },
    { 'shadowdbg', { 'ren_Water 1', 'ren_Shadows 1', 'ren_WaterSSRDebug 2' }, 'above' },
}
