-- Melting edges up close: full snow, a 20 s thaw filmed every 2 s, with the raised (tessellated) snow and then without.
AB_PRESETS = {
    close = { 20, 0.9, 0, -6, 4 },
    mid = { 34, 0.75, 20, 0, 0 },
}
AB_STEPS = {
    { 'full', { 'ren_CloudShadows 0', 'ren_TerrainTessellation 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 't0', { 'ren_WeatherRampSeconds 20', 'ren_Weather 0' }, 'close' },
    { 't1', {}, 'close' }, { 't2', {}, 'close' }, { 't3', {}, 'close' }, { 't4', {}, 'close' },
    { 't5', {}, 'close' }, { 't6', {}, 'mid' }, { 't7', {}, 'mid' },
    { 'refull', { 'ren_TerrainTessellation 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'f0', { 'ren_WeatherRampSeconds 20', 'ren_Weather 0' }, 'close' },
    { 'f1', {}, 'close' }, { 'f2', {}, 'close' }, { 'f3', {}, 'close' }, { 'f4', {}, 'close' },
    { 'f5', {}, 'close' }, { 'f6', {}, 'mid' }, { 'f7', {}, 'mid' },
}
