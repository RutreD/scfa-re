-- M8: High's ambient occlusion with and without the kernel's hand-over pass (ren_Ao 1 / 0), alternating step by step
-- in one run so the GPU's heating affects both alike; SCMP_009's dense forest, middle view, uncapped.
AB_PRESETS = {
    mid = { 90, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm1', { 'ren_MaxFps 1000', 'ren_RenderScale 1', 'ren_Grass 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'mid' },
    { 'k1a', { 'ren_Ao 1' }, 'mid' },
    { 'k0a', { 'ren_Ao 0' }, 'mid' },
    { 'k1b', { 'ren_Ao 1' }, 'mid' },
    { 'k0b', { 'ren_Ao 0' }, 'mid' },
    { 'k1c', { 'ren_Ao 1' }, 'mid' },
    { 'k0c', { 'ren_Ao 0' }, 'mid' },
}
