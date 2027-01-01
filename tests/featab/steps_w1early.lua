-- W1: the pale shadow-shaped patch on the water over an underwater commander (scene seabed, 6 deep, snow falling).
-- It shows in every run's first seconds, then the exposure adapts and the deep water goes dark: automatic exposure
-- stays off here so it remains visible. Each step switches one part off, then it comes back.
LOOK = { 'ren_HdrAutoExposure 0', 'ren_Weather 2', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_CloudShadows 0' }
AB_PRESETS = {
    above = { 30, 0.95, 30, 0, 0 },
    slant = { 26, 0.6, 30, 0, 0 },
}
AB_STEPS = {
    { 'warm', LOOK, 'above' },
    { 'base', {}, 'above' },
    { 'base_slant', {}, 'slant' },
    { 'shadows0', { 'ren_Shadows 0' }, 'above' },
    { 'sim0', { 'ren_Shadows 1', 'ren_WaterSim 0' }, 'above' },
    { 'detail0', { 'ren_WaterSim 1', 'ren_WaterDetail 0' }, 'above' },
    { 'caustics0', { 'ren_WaterDetail 1', 'ren_WaterCaustics 0' }, 'above' },
    { 'ssr0', { 'ren_WaterCaustics 3', 'ren_WaterSSR 0' }, 'above' },
    { 'rayrefl0', { 'ren_WaterSSR 1', 'ren_RayWaterReflections 0' }, 'above' },
    { 'absorb0', { 'ren_RayWaterReflections 1', 'ren_WaterAbsorb 0' }, 'above' },
    { 'weather0', { 'ren_WaterAbsorb 1', 'ren_Weather 0' }, 'above' },
    { 'modern0', { 'ren_Weather 2', 'ren_ModernLighting 0' }, 'above' },
    { 'ao0', { 'ren_ModernLighting 1', 'ren_AmbientOcclusion 0' }, 'above' },
    { 'dyn0', { 'ren_AmbientOcclusion 4', 'ren_DynLights 0' }, 'above' },
    { 'hdr0', { 'ren_DynLights 3', 'ren_Hdr 0' }, 'above' },
    { 'quality1', { 'ren_Hdr 1', 'ren_WaterQuality 1' }, 'above' },
    { 'water0', { 'ren_WaterQuality 3', 'ren_Water 0' }, 'above' },
}
