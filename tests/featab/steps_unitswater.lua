-- W3: units on the sea bed (scene 'seabed') with snow: the share of the map's depth tint units take
-- (ren_ModernUnitsUnderWater) at 1 (the map's own), 0.5 (the default) and 0.3.
LOOK = {
    'ren_AmbientOcclusion 4', 'ren_ShadowCascades 3', 'ren_ShadowFilter 3', 'ren_Fxaa 0', 'ren_Taa 1', 'ren_Sharpen 0.5',
    'ren_Grade 2', 'ren_TextureAnisotropy 16', 'ren_Atmosphere 1', 'ren_BloomWide 1', 'ren_DynLights 3', 'ren_Hdr 1',
    'ren_HdrCurve 1', 'ren_ModernLighting 1', 'ren_SkySim 1', 'ren_Clouds 1', 'ren_CloudShadows 0',
    'ren_HdrAutoExposure 1', 'ren_Grass 1', 'ren_TerrainTessellation 1', 'ren_GrassWind 0', 'ren_SunTestElevation 0',
    'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2',
}
AB_PRESETS = {
    above = { 45, 0.95, 30, 0, 0 },
    slant = { 40, 0.5, 30, 0, 0 },
}
AB_STEPS = {
    { 'warm', LOOK, 'above' },
    { 'u100', { 'ren_ModernUnitsUnderWater 1' }, 'above' },
    { 'u50', { 'ren_ModernUnitsUnderWater 0.5' }, 'above' },
    { 'u30', { 'ren_ModernUnitsUnderWater 0.3' }, 'above' },
    { 'u100_slant', { 'ren_ModernUnitsUnderWater 1' }, 'slant' },
    { 'u50_slant', { 'ren_ModernUnitsUnderWater 0.5' }, 'slant' },
    { 'u30_slant', { 'ren_ModernUnitsUnderWater 0.3' }, 'slant' },
}
