-- The stones on bare ground (ren_GrassStones): close, at a unit's height, from above and at play height, then without
-- them, then on snow; paused or not, on any map with bare ground.
AB_PRESETS = {
    near = { 5, 0.7, 0, 0, 0 },
    low = { 12, 0.5, 0, 0, 0 },
    top = { 14, 1.45, 0, 0, 0 },
    play = { 34, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm', { 'ren_Weather 0', 'ren_CloudShadows 0', 'ren_Grass 1', 'ren_GrassStones 1' }, 'near' },
    { 'near', {}, 'near' },
    { 'low', {}, 'low' },
    { 'top', {}, 'top' },
    { 'play', {}, 'play' },
    { 'play_none', { 'ren_GrassStones 0' }, 'play' },
    { 'snow_play', { 'ren_GrassStones 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'play' },
    { 'snow_low', {}, 'low' },
    { 'snow_near', {}, 'near' },
}
