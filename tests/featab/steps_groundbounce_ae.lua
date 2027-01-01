-- T10c check (automatic exposure on): the ground's light on the undersides of units (ren_ModernGroundBounce 0 against 1), bare and under snow.
LOOK = {
    'ren_AmbientOcclusion 4', 'ren_ShadowFilter 3', 'ren_Grade 2', 'ren_Atmosphere 1', 'ren_Hdr 1', 'ren_HdrCurve 1',
    'ren_ModernLighting 1', 'ren_HdrAutoExposure 1', 'ren_Grass 1', 'ren_CloudShadows 0', 'ren_Weather 0',
    'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_ModernGroundBounce 1',
}
AB_PRESETS = {
    near = { 10, 0.45, 0, -20, 4 },
    low = { 22, 0.22, 200, -15, 10 },
}
AB_STEPS = {
    { 'warm', LOOK, 'near' },
    { 'near_on', {}, 'near' },
    { 'low_on', {}, 'low' },
    { 'low_off', { 'ren_ModernGroundBounce 0' }, 'low' },
    { 'near_off', {}, 'near' },
    { 'snowwarm', { 'ren_Weather 2' }, 'near' },
    { 'snow_near_off', {}, 'near' },
    { 'snow_low_off', {}, 'low' },
    { 'snow_low_on', { 'ren_ModernGroundBounce 1' }, 'low' },
    { 'snow_near_on', {}, 'near' },
}
