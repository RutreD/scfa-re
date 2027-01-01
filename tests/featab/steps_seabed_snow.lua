-- W1: land units on the sea bed (scene 'seabed') with snow falling, as in the user's picture: which pass makes their
-- shadow paler than the bed around it.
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
    { 'snow', {}, 'above' },
    { 'snow_shadows0', { 'ren_Shadows 0' }, 'above' },
    { 'snow_filter0', { 'ren_Shadows 1', 'ren_ShadowFilter 0' }, 'above' },
    { 'snow_dyn0', { 'ren_ShadowFilter 3', 'ren_DynLights 0' }, 'above' },
    { 'snow_ao0', { 'ren_DynLights 3', 'ren_AmbientOcclusion 0' }, 'above' },
    { 'snow_water0', { 'ren_AmbientOcclusion 4', 'ren_Water 0' }, 'above' },
    { 'nosnow', { 'ren_Water 1', 'ren_Weather 0' }, 'above' },
}
