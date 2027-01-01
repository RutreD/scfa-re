-- W3: units on a deep sea bed (scene 'seabed', 29.7 deep on Seton's) with snow: how far the water's real-depth tint
-- hides them, against the shipped tint (ren_WaterAbsorb 0) and longer absorption depths.
LOOK = {
    'ren_AmbientOcclusion 4', 'ren_ShadowCascades 3', 'ren_ShadowFilter 3', 'ren_Fxaa 0', 'ren_Taa 1', 'ren_Sharpen 0.5',
    'ren_Grade 2', 'ren_TextureAnisotropy 16', 'ren_Atmosphere 1', 'ren_BloomWide 1', 'ren_DynLights 3', 'ren_Hdr 1',
    'ren_HdrCurve 1', 'ren_ModernLighting 1', 'ren_SkySim 1', 'ren_Clouds 1', 'ren_CloudShadows 0',
    'ren_HdrAutoExposure 1', 'ren_Grass 1', 'ren_TerrainTessellation 1', 'ren_GrassWind 0', 'ren_SunTestElevation 0',
    'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2',
}
AB_PRESETS = {
    above = { 22, 0.95, 30, 0, 0 },
}
AB_STEPS = {
    { 'warm', LOOK, 'above' },
    { 'absorb_d10', {}, 'above' },
    { 'absorb_off', { 'ren_WaterAbsorb 0' }, 'above' },
    { 'absorb_d20', { 'ren_WaterAbsorb 1', 'ren_WaterAbsorbDepth 20' }, 'above' },
    { 'absorb_d40', { 'ren_WaterAbsorbDepth 40' }, 'above' },
    { 'foam0', { 'ren_WaterAbsorbDepth 10', 'ren_WaterSimFoam 0', 'ren_WaterOceanFoam 0' }, 'above' },
    { 'nosnow', { 'ren_WaterSimFoam 1', 'ren_WaterOceanFoam 1', 'ren_Weather 0' }, 'above' },
}
