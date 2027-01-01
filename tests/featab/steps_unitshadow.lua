-- Dark ground under units: close and mid views of the battle, then one darkening pass off per step (switches stay set
-- from step to step, so each step puts the previous one back).
AB_PRESETS = {
    close = { 24, 0.9, 0, 0, 0 },
    mid = { 45, 0.75, 0, 0, 0 },
}
AB_STEPS = {
    { 'all_close', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 0' }, 'close' },
    { 'all_mid', {}, 'mid' },
    { 'contact0', { 'ren_AoContact 0' }, 'mid' },
    { 'rayao0', { 'ren_AoContact 0.35', 'ren_RayAo 0' }, 'mid' },
    { 'gtao0', { 'ren_RayAo 1', 'ren_AmbientOcclusion 0' }, 'mid' },
    { 'shadow0', { 'ren_AmbientOcclusion 4', 'ren_Shadows 0' }, 'mid' },
    { 'none', { 'ren_AoContact 0', 'ren_RayAo 0', 'ren_AmbientOcclusion 0' }, 'mid' },
}
