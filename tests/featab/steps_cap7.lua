-- The world image's brightness ceiling: the snow debug view (raw green), then the same with the interface off.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'green', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2', 'ren_WeatherSnowDebug 2' }, 'close' },
    { 'ui0', { 'ren_Ui 0' }, 'close' },
    { 'ui1', { 'ren_Ui 1' }, 'close' },
}
