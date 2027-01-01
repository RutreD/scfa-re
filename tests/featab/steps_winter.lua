-- Snow (ren_Weather 2) on a green map: bare ground, then full snow cover at once, from close, a player's height and
-- strategic zoom; then the snow switched off with a 10 s ramp (gone over 20 s), watched melting from strategic zoom.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
    mid = { 90, 1.0, 0, 0, 0 },
    far = { 350, 1.35, 0, 0, 0 },
    strategic = { 700, 1.45, 0, 0, 0 },
}
AB_STEPS = {
    { 'bare_mid', { 'ren_CloudShadows 0', 'ren_Weather 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'mid' },
    { 'bare_far', {}, 'far' },
    { 'snow_far', { 'ren_Weather 2' }, 'far' },
    { 'snow_far2', {}, 'far' },
    { 'snow_strategic', {}, 'strategic' },
    { 'snow_mid', {}, 'mid' },
    { 'snow_close', {}, 'close' },
    { 'debug_normal', { 'ren_WeatherSnowDebug 1' }, 'mid' },
    { 'debug_used', { 'ren_WeatherSnowDebug 2' }, 'mid' },
    { 'debug_used_far', {}, 'strategic' },
    { 'snow_far3', { 'ren_WeatherSnowDebug 0' }, 'far' },
    { 'melt1', { 'ren_WeatherRampSeconds 10', 'ren_Weather 0' }, 'far' },
    { 'melt2', {}, 'far' },
    { 'melt3', {}, 'far' },
    { 'melt4', {}, 'far' },
    { 'melt5', {}, 'far' },
    { 'bare_close', { 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'close' },
}
