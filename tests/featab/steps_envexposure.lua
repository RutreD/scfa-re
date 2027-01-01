-- Exposure controls (ren_Hdr on): the contrast row's four states, the colour strength, and the metering with and
-- without its darkest and brightest shares left out, close and from far out where the map's edge is in view.
AB_PRESETS = {
    close = { 40, 0.9, 0, 0, 0 },
    far = { 260, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'normal', { 'ren_HdrContrast 1', 'ren_HdrSaturation 1', 'ren_Weather 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0',
        'ren_HdrAutoExposure 0' }, 'close' },
    { 'soft', { 'ren_HdrContrast 0.85' }, 'close' },
    { 'strong', { 'ren_HdrContrast 1.15' }, 'close' },
    { 'strongest', { 'ren_HdrContrast 1.3' }, 'close' },
    { 'grey', { 'ren_HdrContrast 1', 'ren_HdrSaturation 0' }, 'close' },
    { 'vivid', { 'ren_HdrSaturation 1.4' }, 'close' },
    { 'meter_all', { 'ren_HdrSaturation 1', 'ren_HdrAutoExposure 1', 'ren_HdrAutoSkipDark 0',
        'ren_HdrAutoSkipBright 0' }, 'close' },
    { 'meter_trimmed', { 'ren_HdrAutoSkipDark 0.1', 'ren_HdrAutoSkipBright 0.05' }, 'close' },
    { 'meter_all_far', { 'ren_HdrAutoSkipDark 0', 'ren_HdrAutoSkipBright 0' }, 'far' },
    { 'meter_trimmed_far', { 'ren_HdrAutoSkipDark 0.1', 'ren_HdrAutoSkipBright 0.05' }, 'far' },
    { 'end', { 'ren_HdrAutoExposure 0', 'ren_WeatherRampSeconds 60' }, 'close' },
}
