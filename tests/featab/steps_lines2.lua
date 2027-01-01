-- Thin lines on close snow: shadows on, then off.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'sh1', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'sh0', { 'ren_Shadows 0' }, 'close' },
    { 'sh1b', { 'ren_Shadows 1' }, 'close' },
}
