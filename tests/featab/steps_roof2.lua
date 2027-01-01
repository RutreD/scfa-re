-- Snow settling on the UEF factories' flat roofs (first structures of the UEF row, featab_scene.lua static): no snow,
-- while the ground breaks from bare into patches and then fills in.
AB_PRESETS = {
    close = { 38, 1.0, 0, -36, -30 },
}
AB_STEPS = {
    { 'bare', { 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 0' }, 'close' },
    { 'r00', { 'ren_WeatherRampSeconds 60', 'ren_Weather 2' }, 'close' },
    { 'r01', {}, 'close' }, { 'r02', {}, 'close' }, { 'r03', {}, 'close' }, { 'r04', {}, 'close' },
    { 'r05', {}, 'close' }, { 'r06', {}, 'close' }, { 'r07', {}, 'close' }, { 'r08', {}, 'close' },
    { 'r09', {}, 'close' }, { 'r10', {}, 'close' }, { 'r11', {}, 'close' }, { 'r12', {}, 'close' },
    { 'r13', {}, 'close' }, { 'r14', {}, 'close' }, { 'r15', {}, 'close' }, { 'r16', {}, 'close' },
}
