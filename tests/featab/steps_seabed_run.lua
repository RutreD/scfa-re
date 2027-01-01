-- W1: land units on the sea bed (scene 'seabed') with the game running and snow falling, as in the user's pictures:
-- which feature makes their shadow paler than the bed. Each step turns one off, then back on.
LOOK = {
    'ren_AmbientOcclusion 4', 'ren_ShadowCascades 3', 'ren_ShadowFilter 3', 'ren_Fxaa 0', 'ren_Taa 1', 'ren_Sharpen 0.5',
    'ren_Grade 2', 'ren_TextureAnisotropy 16', 'ren_Atmosphere 1', 'ren_BloomWide 1', 'ren_DynLights 3', 'ren_Hdr 1',
    'ren_HdrCurve 1', 'ren_ModernLighting 1', 'ren_SkySim 1', 'ren_Clouds 1', 'ren_CloudShadows 0',
    'ren_HdrAutoExposure 1', 'ren_Grass 1', 'ren_TerrainTessellation 1', 'ren_GrassWind 0', 'ren_SunTestElevation 0',
    'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2',
}
AB_PRESETS = {
    above = { 45, 0.95, 30, 0, 0 },
}
AB_STEPS = {
    { 'warm', LOOK, 'above' },
    { 'run', {}, 'above' },
    { 'shadows0', { 'ren_Shadows 0' }, 'above' },
    { 'filter0', { 'ren_Shadows 1', 'ren_ShadowFilter 0' }, 'above' },
    { 'sim0', { 'ren_ShadowFilter 3', 'ren_WaterSim 0' }, 'above' },
    { 'ao0', { 'ren_WaterSim 1', 'ren_AmbientOcclusion 0' }, 'above' },
    { 'dyn0', { 'ren_AmbientOcclusion 4', 'ren_DynLights 0' }, 'above' },
    { 'absorb0', { 'ren_DynLights 3', 'ren_WaterAbsorb 0' }, 'above' },
    { 'caustics0', { 'ren_WaterAbsorb 1', 'ren_WaterCaustics 0' }, 'above' },
    { 'nosnow', { 'ren_WaterCaustics 1', 'ren_Weather 0' }, 'above' },
    { 'water0', { 'ren_Weather 2', 'ren_Water 0' }, 'above' },
}
