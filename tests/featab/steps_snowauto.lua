-- Snow with automatic exposure off and on (the High preset's HDR and modern lighting), at the UEF factories: roof and
-- ground snow up close, then from a player's height.
AB_PRESETS = {
    close = { 38, 1.0, 0, -36, -30 },
    mid = { 90, 1.0, 0, -20, -20 },
}
AB_STEPS = {
    { 'off', { 'ren_CloudShadows 0', 'ren_Hdr 1', 'ren_HdrAutoExposure 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'off2', {}, 'close' },
    { 'off_mid', {}, 'mid' },
    { 'on', { 'ren_HdrAutoExposure 1' }, 'close' },
    { 'on2', {}, 'close' },
    { 'on_mid', {}, 'mid' },
}
