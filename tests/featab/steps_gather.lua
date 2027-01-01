-- Snow gathering around buildings at close zoom: no snow, then snow switched on with a 20 s ramp, a close view every
-- step (2 s each) while the cover builds up.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'bare', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 0' }, 'close' },
    { 'g0', { 'ren_WeatherRampSeconds 20', 'ren_Weather 2' }, 'close' },
    { 'g1', {}, 'close' }, { 'g2', {}, 'close' }, { 'g3', {}, 'close' }, { 'g4', {}, 'close' },
    { 'g5', {}, 'close' }, { 'g6', {}, 'close' }, { 'g7', {}, 'close' }, { 'g8', {}, 'close' },
}
