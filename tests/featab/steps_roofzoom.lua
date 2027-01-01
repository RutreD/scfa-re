-- Roof snow at the UEF factories (featab_scene.lua static) at close, mid and far zoom, full snow at once: the shadows of
-- taller units on roof snow across the sun shadow's cascade tiles.
AB_PRESETS = {
    close = { 38, 1.0, 0, -36, -30 },
    mid = { 90, 1.0, 0, -36, -30 },
    far = { 180, 1.0, 0, -36, -30 },
}
AB_STEPS = {
    { 'snow', { 'ren_CloudShadows 0', 'ren_Ao 0', 'ren_Hdr 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'close', {}, 'close' },
    { 'mid', {}, 'mid' },
    { 'far', {}, 'far' },
}
