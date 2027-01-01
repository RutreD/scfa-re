-- Frame rate with the High preset and every opt-in (the prefs set them), uncapped: a player's height, close and
-- strategic zoom at full size, then the same views at 75% and 50% render scale, from which each pass's cost per pixel
-- is fitted to estimate 4K.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
    mid = { 90, 1.0, 0, 0, 0 },
    strategic = { 700, 1.45, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm1', { 'ren_MaxFps 1000', 'ren_RenderScale 1', 'ren_Grass 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'mid' },
    { 'warm2', {}, 'mid' },
    { 'mid_100', {}, 'mid' },
    { 'close_100', {}, 'close' },
    { 'strategic_100', {}, 'strategic' },
    { 'mid_75', { 'ren_RenderScale 0.75' }, 'mid' },
    { 'strategic_75', {}, 'strategic' },
    { 'mid_50', { 'ren_RenderScale 0.5' }, 'mid' },
    { 'strategic_50', {}, 'strategic' },
    { 'back_100', { 'ren_RenderScale 1' }, 'mid' },
}
