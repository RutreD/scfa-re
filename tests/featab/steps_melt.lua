-- Snow melting around buildings: full snow at close zoom, then the snow switched off with a 20 s ramp, watched from close
-- and from far; the fog of war off for the last far views.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
    far = { 260, 1.2, 0, 0, 0 },
}
AB_STEPS = {
    { 'full', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'full_far', {}, 'far' },
    { 'melt1', { 'ren_WeatherRampSeconds 20', 'ren_Weather 0' }, 'close' },
    { 'melt2', {}, 'close' },
    { 'melt3', {}, 'close' },
    { 'melt4', {}, 'far' },
    { 'melt4_nofow', { 'ren_FogOfWar 0' }, 'far' },
    { 'melt5', {}, 'close' },
}
