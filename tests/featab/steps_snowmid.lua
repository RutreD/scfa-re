-- Full snow, no thaw, at the melt film's close and mid cameras: is the snow's brightness at mid the melt or the view?
AB_PRESETS = {
    close = { 20, 0.9, 0, -6, 4 },
    mid = { 34, 0.75, 20, 0, 0 },
}
AB_STEPS = {
    { 'full_close', { 'ren_CloudShadows 0', 'ren_TerrainTessellation 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'full_mid', {}, 'mid' },
    { 'full_close2', {}, 'close' },
}
