-- The world image's brightness ceiling: the snow debug view (raw green), then passes that run after it switched off
-- one more per step (they stay off), to find the one that scales the world down.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    { 'green', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2', 'ren_WeatherSnowDebug 2' }, 'close' },
    { 'ao0', { 'ren_Ao 0', 'ren_AmbientOcclusion 0' }, 'close' },
    { 'tshadow0', { 'ren_TerrainShadows 0' }, 'close' },
    { 'shadow0', { 'ren_Shadows 0' }, 'close' },
    { 'fow0', { 'ren_FogOfWar 0' }, 'close' },
    { 'skysim0', { 'ren_SkySim 0' }, 'close' },
    { 'atmo0', { 'ren_Atmosphere 0' }, 'close' },
    { 'water0', { 'ren_Water 0' }, 'close' },
}
