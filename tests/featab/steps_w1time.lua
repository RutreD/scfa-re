-- W1: the sea-bed scene's commander under falling snow, nothing switched: the same view every 3 s from the start (the
-- pale patch showed in a run's first frames, while the snow built up), then snow off, then full snow at once.
AB_PRESETS = {
    above = { 40, 0.95, 30, 0, 0 },
}
AB_STEPS = {
    { 'warm', {}, 'above' },
    { 's1', {}, 'above' }, { 's2', {}, 'above' }, { 's3', {}, 'above' }, { 's4', {}, 'above' },
    { 's5', {}, 'above' }, { 's6', {}, 'above' }, { 's7', {}, 'above' }, { 's8', {}, 'above' },
    { 'weather0', { 'ren_Weather 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'above' },
    { 'snowfull', { 'ren_Weather 2' }, 'above' },
    { 'water0', { 'ren_Water 0' }, 'above' },
}
