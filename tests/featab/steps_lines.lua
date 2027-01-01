-- Where the thin lines on close snow come from: ambient occlusion on, then off, then the snow debug view.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'ao1', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'ao0', { 'ren_AmbientOcclusion 0', 'ren_Ao 0' }, 'close' },
    { 'ao0dbg', { 'ren_WeatherSnowDebug 1' }, 'close' },
}
