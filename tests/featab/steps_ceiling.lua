-- Where the world image's brightness ceiling (187 of 255) comes from: snow at close zoom with one suspect off per step.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'base', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'hdr0', { 'ren_Hdr 0' }, 'close' },
    { 'hdr1', { 'ren_Hdr 1' }, 'close' },
    { 'taa0', { 'ren_Taa 0' }, 'close' },
    { 'taa1', { 'ren_Taa 1' }, 'close' },
    { 'grade0', { 'ren_Grade 0', 'ren_Sharpen 0' }, 'close' },
    { 'modern0', { 'ren_ModernLighting 0' }, 'close' },
    { 'modern1', { 'ren_ModernLighting 1' }, 'close' },
    { 'atmos0', { 'ren_Atmosphere 0' }, 'close' },
    { 'snow0', { 'ren_Weather 0' }, 'close' },
}
