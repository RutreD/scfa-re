-- T11 check: snow on units and buildings (outlines, roofs) and hill crests at SCMP_009's base, full snow at once.
LOOK = {
    'ren_AmbientOcclusion 4', 'ren_ShadowFilter 3', 'ren_Grade 2', 'ren_Atmosphere 1', 'ren_Hdr 1', 'ren_HdrCurve 1',
    'ren_ModernLighting 1', 'ren_HdrAutoExposure 0', 'ren_Grass 1', 'ren_CloudShadows 0', 'ren_Weather 2',
    'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0',
}
AB_PRESETS = {
    near = { 10, 0.45, 0, -20, 4 },
    close = { 18, 0.5, 0, -20, 4 },
    low = { 22, 0.22, 200, -15, 10 },
}
AB_STEPS = {
    { 'warm', LOOK, 'close' },
    { 'close', {}, 'close' },
    { 'near', {}, 'near' },
    { 'low', {}, 'low' },
}
