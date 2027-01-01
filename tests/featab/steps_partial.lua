-- Snow on buildings where the line between snow and bare ground crosses them: full snow, then the snow switched off with
-- a 20 s ramp (gone over 40 s), a view every 2 s alternating a nearer and a player's-height camera while the cover breaks
-- into patches, so some frames catch a building standing half on snow and half on bare ground.
AB_PRESETS = {
    near = { 50, 0.95, 0, 0, 0 },
    mid = { 90, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'full', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'near' },
    { 'p00', { 'ren_WeatherRampSeconds 20', 'ren_Weather 0' }, 'near' },
    { 'p01', {}, 'mid' }, { 'p02', {}, 'near' }, { 'p03', {}, 'mid' }, { 'p04', {}, 'near' },
    { 'p05', {}, 'mid' }, { 'p06', {}, 'near' }, { 'p07', {}, 'mid' }, { 'p08', {}, 'near' },
    { 'p09', {}, 'mid' }, { 'p10', {}, 'near' }, { 'p11', {}, 'mid' }, { 'p12', {}, 'near' },
    { 'p13', {}, 'mid' }, { 'p14', {}, 'near' },
}
