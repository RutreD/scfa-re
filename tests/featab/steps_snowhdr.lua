-- The test flash on snow and on bare ground with HDR (film curve) on and off; then snow under cloud shadows with
-- automatic exposure off and on. The scene stands still but is not paused, so the flashes keep coming.
AB_PRESETS = {
    mid = { 32, 0.9, 0, 0, 0 },
    far = { 90, 1.0, 0, 0, 0 },
}
SNOW = { 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2', 'ren_CloudShadows 0', 'ren_DynamicLights 0', 'ren_DynLights 3',
    'ren_DynLightsTest 25', 'ren_HdrCurve 1', 'ren_Hdr 1', 'ren_HdrAutoExposure 0', 'ren_HdrBloom 0' }
AB_STEPS = {
    { 'warm', SNOW, 'mid' },
    { 'snow_hdr', {}, 'mid' },
    { 'snow_ldr', { 'ren_Hdr 0' }, 'mid' },
    { 'bare_ldr', { 'ren_Weather 0' }, 'mid' },
    { 'bare_hdr', { 'ren_Hdr 1' }, 'mid' },
    { 'cloud_off', { 'ren_DynLightsTest 0', 'ren_Weather 2', 'ren_CloudShadows 0.45' }, 'far' },
    { 'cloud_auto', { 'ren_HdrAutoExposure 1' }, 'far' },
    { 'cloud_auto2', {}, 'far' },
}
