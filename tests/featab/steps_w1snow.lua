-- W1: the commander at its start (scene acu) while snow builds up from bare ground over 30 s: its shadow must not hold a
-- brighter patch of snow; the first dusting shows while it falls. Close from above and a little to the side, every 3 s.
AB_PRESETS = {
    close = { 26, 0.95, 30, 0, 0 },
    side = { 22, 0.6, 30, 0, 0 },
}
AB_STEPS = {
    { 'bare', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 0' }, 'close' },
    { 'f0', { 'ren_WeatherRampSeconds 30', 'ren_Weather 2' }, 'close' },
    { 'f1', {}, 'close' }, { 'f2', {}, 'close' }, { 'f3', {}, 'close' }, { 'f4', {}, 'side' },
    { 'f5', {}, 'close' }, { 'f6', {}, 'close' }, { 'f7', {}, 'side' }, { 'f8', {}, 'close' },
    { 'f9', {}, 'close' }, { 'f10', {}, 'close' },
}
