-- Dark patches under units: splats, decals and normal decals off one at a time (each step puts the previous one back).
AB_PRESETS = {
    close = { 24, 0.9, 0, 0, 0 },
    mid = { 45, 0.75, 0, 0, 0 },
}
AB_STEPS = {
    { 'all_close', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 0' }, 'close' },
    { 'all_mid', {}, 'mid' },
    { 'splats0', { 'ren_Splats 0' }, 'mid' },
    { 'decals0', { 'ren_Splats 1', 'ren_Decals 0' }, 'mid' },
    { 'normal0', { 'ren_Decals 1', 'ren_NormalDecals 0' }, 'mid' },
    { 'back', { 'ren_NormalDecals 1' }, 'mid' },
}
