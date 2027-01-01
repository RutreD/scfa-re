-- The world image's brightness ceiling: the snow debug view (raw green), then FXAA off, then grading and sharpening off
-- (they stay off).
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'green', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2', 'ren_WeatherSnowDebug 2' }, 'close' },
    { 'fxaa0', { 'ren_Fxaa 0' }, 'close' },
    { 'post0', { 'ren_Grade 0', 'ren_Sharpen 0' }, 'close' },
    { 'bounce0', { 'ren_BounceLight 0' }, 'close' },
}
