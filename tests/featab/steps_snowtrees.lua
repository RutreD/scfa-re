-- T11: snow on the trees of SCMP_009's pine forest while it snows (weather from the prefs), from above and low.
AB_PRESETS = {
    top = { 55, 1.0, 0, 0, 0 },
    low = { 30, 0.45, 30, 0, 10 },
    close = { 18, 0.6, 30, 0, 0 },
}
BASE = { 'ren_ModernLighting 1', 'ren_Hdr 1', 'ren_HdrCurve 1', 'ren_Grade 2', 'ren_Atmosphere 1', 'ren_HdrAutoExposure 0',
    'ren_ShadowFilter 3', 'ren_CloudShadows 0', 'ren_AmbientOcclusion 4', 'ren_RayAo 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Grass 1' }
AB_STEPS = {
    { 'warm', BASE, 'top' },
    { 'top', {}, 'top' },
    { 'low', {}, 'low' },
    { 'close', {}, 'close' },
}
