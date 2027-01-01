-- Roof snow against the snowed ground beside it, at the UEF factories (featab_scene.lua static): full snow at once,
-- then with the clouds' shadows and ambient occlusion on, then with HDR off; then rain at once, close and from a
-- player's height (the weather surface pass draws wet ground too).
AB_PRESETS = {
    close = { 38, 1.0, 0, -36, -30 },
    mid = { 90, 1.0, 0, -20, -20 },
}
AB_STEPS = {
    { 'snow', { 'ren_CloudShadows 0', 'ren_Ao 0', 'ren_Hdr 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'snow2', {}, 'close' },
    { 'clouds', { 'ren_CloudShadows 0.6' }, 'close' },
    { 'clouds_ao', { 'ren_Ao 1' }, 'close' },
    { 'hdr_off', { 'ren_CloudShadows 0', 'ren_Ao 0', 'ren_Hdr 0' }, 'close' },
    { 'hdr_off2', {}, 'close' },
    { 'rain', { 'ren_Hdr 1', 'ren_Weather 1' }, 'close' },
    { 'rain2', {}, 'close' },
    { 'rain_mid', {}, 'mid' },
}
