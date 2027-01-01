-- Cloud shadows over snow close up (the UEF factories): snow at once with the clouds' shadows at 0, the Options' Light (0.25)
-- and Full (0.45) and 0.6; then the same shadows on bare ground.
AB_PRESETS = {
    mid = { 38, 1.0, 0, -36, -30 },
}
AB_STEPS = {
    { 'snow_c0', { 'ren_Ao 0', 'ren_CloudShadows 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'mid' },
    { 'snow_c0b', {}, 'mid' },
    { 'snow_c25', { 'ren_CloudShadows 0.25' }, 'mid' },
    { 'snow_c45', { 'ren_CloudShadows 0.45' }, 'mid' },
    { 'snow_c60', { 'ren_CloudShadows 0.6' }, 'mid' },
    { 'bare_c45', { 'ren_CloudShadows 0.45', 'ren_Weather 0' }, 'mid' },
    { 'bare_c45b', {}, 'mid' },
}
