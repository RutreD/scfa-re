-- Snow colour under the HDR curve at the UEF factories (featab_scene.lua static): full snow at once, then the clouds'
-- shadows alone, ambient occlusion alone, and a low and a high exposure, each against the snowed ground beside the roofs.
AB_PRESETS = {
    close = { 38, 1.0, 0, -36, -30 },
}
AB_STEPS = {
    { 'snow', { 'ren_CloudShadows 0', 'ren_Ao 0', 'ren_Hdr 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'close' },
    { 'snow2', {}, 'close' },
    { 'clouds', { 'ren_CloudShadows 0.6' }, 'close' },
    { 'ao_only', { 'ren_CloudShadows 0', 'ren_Ao 1' }, 'close' },
    { 'exp_low', { 'ren_Ao 0', 'ren_HdrExposure 0.1' }, 'close' },
    { 'exp_high', { 'ren_HdrExposure 4' }, 'close' },
}
