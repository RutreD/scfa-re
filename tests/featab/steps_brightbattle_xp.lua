-- steps_brightbattle.lua on a map with its own lighting composite (TTerrainXP, whose light pass draws the ground again
-- with the lights over it), plus modern lighting with the lights and the screen-space lights at a lower render scale.
AB_PRESETS = {
    mid = { 32, 0.9, 0, 0, 0 },
    close = { 18, 0.8, 0, 0, 0 },
}
OFF = { 'ren_DynLights 0', 'ren_DynamicLights 0', 'ren_RayBounce 0', 'ren_CloudShadows 0' }
AB_STEPS = {
    { 'warm', OFF, 'mid' },
    { 'off_mid', OFF, 'mid' },
    { 'dyn3_mid', { 'ren_DynLights 3' }, 'mid' },
    { 'dyn4_close', { 'ren_DynLights 4' }, 'close' },
    { 'off_close', OFF, 'close' },
    { 'ss_close', { 'ren_DynamicLights 1' }, 'close' },
    { 'modern_dyn4', { 'ren_DynamicLights 0', 'ren_ModernLighting 1', 'ren_DynLights 4' }, 'mid' },
    { 'modern_off', { 'ren_DynLights 0' }, 'mid' },
    { 'rs70_ss', { 'ren_ModernLighting 0', 'ren_RenderScale 0.7', 'ren_DynamicLights 1' }, 'mid' },
    { 'rs70_off', { 'ren_DynamicLights 0' }, 'mid' },
    { 'rs100_off', { 'ren_RenderScale 1' }, 'mid' },
}
