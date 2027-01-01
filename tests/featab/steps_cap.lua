-- The world image's brightness ceiling: snow at close zoom, then the snow debug view (pure green where used).
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'snow', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'green', { 'ren_WeatherSnowDebug 2' }, 'close' },
}
