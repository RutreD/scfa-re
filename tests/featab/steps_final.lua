-- Last checks of the weather surface pass's new place: rain under the clouds' shadows (Full), snow with grass on, and
-- snow at a very low HDR exposure, at the UEF factories close up and from a player's height.
AB_PRESETS = {
    close = { 38, 1.0, 0, -36, -30 },
    mid = { 90, 1.0, 0, -20, -20 },
}
AB_STEPS = {
    { 'rain_c45', { 'ren_Ao 0', 'ren_CloudShadows 0.45', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 1' }, 'close' },
    { 'rain_c45b', {}, 'close' },
    { 'rain_c45_mid', {}, 'mid' },
    { 'snow_grass', { 'ren_CloudShadows 0', 'ren_Grass 1', 'ren_Weather 2' }, 'close' },
    { 'snow_grass2', {}, 'close' },
    { 'rain_grass', { 'ren_Weather 1' }, 'close' },
    { 'snow_exp03', { 'ren_Grass 0', 'ren_Weather 2', 'ren_HdrExposure 0.3' }, 'close' },
    { 'snow_exp03b', {}, 'close' },
}
