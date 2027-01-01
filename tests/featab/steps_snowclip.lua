-- Rasty snow washed out: which stage after the snow pass pushes it to white (grade, HDR curve, atmosphere, lighting).
AB_PRESETS = {
    close = { 18, 0.6, 30, 0, 0 },
}
BASE = { 'ren_ModernLighting 1', 'ren_Hdr 1', 'ren_HdrCurve 1', 'ren_Grade 2', 'ren_Atmosphere 1', 'ren_HdrAutoExposure 0',
    'ren_ShadowFilter 3', 'ren_CloudShadows 0', 'ren_AmbientOcclusion 4', 'ren_RayAo 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Grass 1',
    'ren_Weather 2' }
AB_STEPS = {
    { 'warm', BASE, 'close' },
    { 'all', {}, 'close' },
    { 'grade0', { 'ren_Grade 0' }, 'close' },
    { 'atmo0', { 'ren_Grade 2', 'ren_Atmosphere 0' }, 'close' },
    { 'curve0', { 'ren_Atmosphere 1', 'ren_HdrCurve 0' }, 'close' },
    { 'hdr0', { 'ren_HdrCurve 1', 'ren_Hdr 0' }, 'close' },
    { 'classic', { 'ren_Hdr 1', 'ren_ModernLighting 0' }, 'close' },
    { 'auto1', { 'ren_ModernLighting 1', 'ren_HdrAutoExposure 1' }, 'close' },
}
