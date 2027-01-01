-- W3: units on a deep sea bed (scene 'seabed', 29.7 deep on Seton's): our additions one by one off, down to the
-- original look, to find which one hides them.
LOOK = {
    'ren_AmbientOcclusion 4', 'ren_ShadowCascades 3', 'ren_ShadowFilter 3', 'ren_Fxaa 0', 'ren_Taa 1', 'ren_Sharpen 0.5',
    'ren_Grade 2', 'ren_TextureAnisotropy 16', 'ren_Atmosphere 1', 'ren_BloomWide 1', 'ren_DynLights 3', 'ren_Hdr 1',
    'ren_HdrCurve 1', 'ren_ModernLighting 1', 'ren_SkySim 1', 'ren_Clouds 1', 'ren_CloudShadows 0',
    'ren_HdrAutoExposure 1', 'ren_Grass 1', 'ren_TerrainTessellation 1', 'ren_GrassWind 0', 'ren_SunTestElevation 0',
    'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 0',
}
AB_PRESETS = {
    above = { 22, 0.95, 30, 0, 0 },
}
AB_STEPS = {
    { 'warm', LOOK, 'above' },
    { 'all', {}, 'above' },
    { 'dyn0', { 'ren_DynLights 0' }, 'above' },
    { 'modern0', { 'ren_ModernLighting 0' }, 'above' },
    { 'hdr0', { 'ren_Hdr 0', 'ren_HdrAutoExposure 0', 'ren_Grade 0' }, 'above' },
    { 'atmo0', { 'ren_Atmosphere 0', 'ren_SkySim 0', 'ren_Clouds 0' }, 'above' },
    { 'ao0', { 'ren_AmbientOcclusion 0' }, 'above' },
    { 'absorb0', { 'ren_WaterAbsorb 0', 'ren_WaterSSR 0', 'ren_WaterCaustics 0' }, 'above' },
    { 'legacy_water0', { 'ren_Water 0' }, 'above' },
}
