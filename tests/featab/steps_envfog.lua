-- Fog through a morning (ren_Atmosphere on, ren_DayNight 2): the mist that gathers before sunrise and clears in the
-- first hours of the day, and the fog and haze thickening under rain.
AB_PRESETS = {
    low = { 30, 0.6, 0, 0, 0 },
    mid = { 110, 0.9, 0, 0, 0 },
}
AB_STEPS = {
    -- no snow or rain left from the player's own setting, and the exposure fixed, so only the fog changes
    { 'noon', { 'ren_DayNight 2', 'ren_DayNightHour 12', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 0',
        'ren_HdrAutoExposure 0' }, 'low' },
    { 'before_sunrise', { 'ren_DayNightHour 5.6' }, 'low' },
    { 'sunrise', { 'ren_DayNightHour 6.5' }, 'low' },
    { 'sunrise_mid', {}, 'mid' },
    { 'clearing', { 'ren_DayNightHour 8' }, 'mid' },
    { 'rain_noon', { 'ren_DayNightHour 12', 'ren_Weather 1', 'ren_WeatherRampSeconds 4' }, 'mid' },
    { 'rain_noon_low', {}, 'low' },
    { 'end', { 'ren_Weather 0', 'ren_WeatherRampSeconds 60', 'ren_DayNight 0', 'ren_DayNightHour -1' }, 'low' },
}
