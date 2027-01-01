-- Day and night over water (docs/modding/MAP_ENVIRONMENT.md): the sun's glint, the water's own colour and the sky
-- should follow the hour as the land beside them does. From above with a shore in view, then from low down, where
-- the sky and the glint show.
AB_PRESETS = {
    near = { 300, 1.1, 0, -60, 166 },
    low = { 260, 0.42, 0, -60, 166 },
}
AB_STEPS = {
    { 'own_sun', { 'ren_DayNight 0', 'ren_DayNightHour -1', 'ren_Weather 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0',
        'ren_HdrAutoExposure 0', 'ren_CloudShadows 0' }, 'near' },
    { 'noon', { 'ren_DayNight 2', 'ren_DayNightHour 12' }, 'near' },
    { 'sunrise', { 'ren_DayNightHour 4.7' }, 'near' },
    { 'evening', { 'ren_DayNightHour 17.5' }, 'near' },
    { 'sunset', { 'ren_DayNightHour 19.2' }, 'near' },
    { 'night', { 'ren_DayNightHour 0' }, 'near' },
    { 'night_low', {}, 'low' },
    { 'sunset_low', { 'ren_DayNightHour 19.2' }, 'low' },
    { 'noon_low', { 'ren_DayNightHour 12' }, 'low' },
    { 'own_low', { 'ren_DayNight 0', 'ren_DayNightHour -1' }, 'low' },
    -- with automatic exposure, which meters the darker picture and must leave the night a night
    { 'noon_auto', { 'ren_DayNight 2', 'ren_DayNightHour 12', 'ren_HdrAutoExposure 1' }, 'near' },
    { 'noon_auto_settled', {}, 'near' },
    { 'sunset_auto', { 'ren_DayNightHour 19.2' }, 'near' },
    { 'sunset_auto_settled', {}, 'near' },
    { 'night_auto', { 'ren_DayNightHour 0' }, 'near' },
    { 'night_auto_settled', {}, 'near' },
    { 'end', { 'ren_DayNight 0', 'ren_DayNightHour -1', 'ren_HdrAutoExposure 0', 'ren_WeatherRampSeconds 60' },
      'near' },
}
