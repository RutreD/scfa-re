-- M8: what ambient occlusion costs in a dense forest, uncapped, grass on, full snow: High (GTAO, full resolution),
-- High with the forest settings at their old values, Medium (GTAO at half resolution), Standard (the kernel), Off.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
    mid = { 90, 1.0, 0, 0, 0 },
}
local OLD = { 'ren_AOThin 0', 'ren_AoFoliage 0', 'ren_AoSunShare 0' }
local NEW = { 'ren_AOThin 2', 'ren_AoFoliage 0.75', 'ren_AoSunShare 0.75' }
AB_STEPS = {
    { 'warm1', { 'ren_MaxFps 1000', 'ren_RenderScale 1', 'ren_Grass 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0',
                 'ren_AmbientOcclusion 4' }, 'mid' },
    { 'warm2', {}, 'mid' },
    { 'ao4_mid', {}, 'mid' },
    { 'ao4_close', {}, 'close' },
    { 'old_mid', OLD, 'mid' },
    { 'old_close', {}, 'close' },
    { 'ao3_mid', { NEW[1], NEW[2], NEW[3], 'ren_AmbientOcclusion 3' }, 'mid' },
    { 'ao3_close', {}, 'close' },
    { 'ao1_mid', { 'ren_AmbientOcclusion 1' }, 'mid' },
    { 'ao1_close', {}, 'close' },
    { 'ao0_mid', { 'ren_AmbientOcclusion 0' }, 'mid' },
    { 'ao0_close', {}, 'close' },
}
