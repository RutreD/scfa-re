-- Snow melting around buildings at close zoom: full snow, then the snow switched off with a 20 s ramp, a close view every
-- step (2 s each) through the stretch where the cover breaks into patches.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'full', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'm0', { 'ren_WeatherRampSeconds 20', 'ren_Weather 0' }, 'close' },
    { 'm1', {}, 'close' }, { 'm2', {}, 'close' }, { 'm3', {}, 'close' }, { 'm4', {}, 'close' },
    { 'm5', {}, 'close' }, { 'm6', {}, 'close' }, { 'm7', {}, 'close' }, { 'm8', {}, 'close' },
}
