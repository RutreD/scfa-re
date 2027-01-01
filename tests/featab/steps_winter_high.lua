-- Snow under the High preset's lighting: classic, then modern lighting, then modern with the HDR frame, then terrain
-- tessellation, each at a player's height and close, next to the bare ground under the same light.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
    mid = { 90, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'classic_bare', { 'ren_CloudShadows 0', 'ren_Weather 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_ModernLighting 0', 'ren_Hdr 0' }, 'mid' },
    { 'classic_snow', { 'ren_Weather 2' }, 'mid' },
    { 'modern_wait1', { 'ren_ModernLighting 1' }, 'mid' },
    { 'modern_wait2', {}, 'mid' },
    { 'modern_snow', {}, 'mid' },
    { 'modern_bare', { 'ren_Weather 0' }, 'mid' },
    { 'hdr_bare', { 'ren_Hdr 1' }, 'mid' },
    { 'hdr_snow', { 'ren_Weather 2' }, 'mid' },
    { 'hdr_snow_close', {}, 'close' },
    { 'tess_wait', { 'ren_TerrainTessellation 1' }, 'close' },
    { 'tess_snow_close', {}, 'close' },
}
