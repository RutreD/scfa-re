-- The stones before, under and after snowfall: each must keep its place, size and shape (compare by eye, still camera).
AB_PRESETS = {
    unit = { 14, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm', { 'ren_CloudShadows 0', 'ren_Weather 0', 'ren_Grass 1', 'ren_HdrAutoExposure 0' }, 'unit' },
    { 'dry', {}, 'unit' },
    { 'snow', { 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'unit' },
    { 'melting', { 'ren_WeatherRampSeconds 15', 'ren_Weather 0' }, 'unit' },
    { 'after', { 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'unit' },
}
