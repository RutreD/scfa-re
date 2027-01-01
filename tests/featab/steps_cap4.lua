-- The world image's brightness ceiling: the snow debug view (raw green), then the same with bloom off.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'green', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2', 'ren_WeatherSnowDebug 2' }, 'close' },
    { 'nobloom', { 'ren_Bloom 0' }, 'close' },
    { 'bloom', { 'ren_Bloom 1' }, 'close' },
}
