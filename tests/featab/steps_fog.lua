-- Is the brightness ceiling the fog of war? Snow at close zoom with ren_FogOfWar on, then off.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'fog1', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'fog0', { 'ren_FogOfWar 0' }, 'close' },
    { 'fog0debug', { 'ren_WeatherSnowDebug 2' }, 'close' },
}
