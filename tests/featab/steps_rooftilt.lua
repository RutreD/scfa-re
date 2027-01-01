-- Roof snow at the UEF factories (featab_scene.lua static) from a low, tilted camera, where the sun shadow's finer cascade
-- tiles are drawn: full snow at once.
AB_PRESETS = {
    tilt = { 60, 0.45, 0, -36, -40 },
    tilt2 = { 45, 0.35, 0.6, -36, -40 },
}
AB_STEPS = {
    { 'snow', { 'ren_CloudShadows 0', 'ren_Ao 0', 'ren_Hdr 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'tilt' },
    { 'tilt', {}, 'tilt' },
    { 'tilt2', {}, 'tilt2' },
}
