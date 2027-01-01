-- The test flash (ren_DynLightsTest: a light 12 across for 2 seconds in the middle of the view) on snow, the scene
-- standing still but not paused, so the flashes keep coming; and the same with no light.
AB_PRESETS = {
    mid = { 32, 0.9, 0, 0, 0 },
    close = { 18, 0.8, 0, 0, 0 },
}
SNOW = { 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2', 'ren_CloudShadows 0', 'ren_DynamicLights 0', 'ren_DynLights 3',
    'ren_DynLightsTest 25' }
AB_STEPS = {
    { 'warm', SNOW, 'mid' },
    { 'lit_mid', SNOW, 'mid' },
    { 'lit_close', {}, 'close' },
    { 'off_close', { 'ren_DynLightsTest 0' }, 'close' },
    { 'off_mid', {}, 'mid' },
    { 'bare_mid', { 'ren_DynLightsTest 25', 'ren_Weather 0' }, 'mid' },
}
