-- Day and night over lying snow (ren_DayNight, ren_Weather 2): snow is drawn as a display colour, so it has to take
-- the hour's light itself. It should be white at noon, warm at a low sun and dim blue at night, on the ground and on
-- units alike, and never brighter than the ground beside it allows.
AB_PRESETS = {
    close = { 40, 0.9, 0, 0, 0 },
    far = { 200, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'own_sun', { 'ren_DayNight 0', 'ren_DayNightHour -1', 'ren_Weather 2', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0',
        'ren_HdrAutoExposure 0' }, 'close' },
    { 'noon', { 'ren_DayNight 2', 'ren_DayNightHour 12' }, 'close' },
    { 'sunrise', { 'ren_DayNightHour 4.7' }, 'close' },
    { 'sunset', { 'ren_DayNightHour 19.2' }, 'close' },
    { 'night', { 'ren_DayNightHour 0' }, 'close' },
    { 'night_auto', { 'ren_HdrAutoExposure 1' }, 'close' },
    { 'night_far', { 'ren_HdrAutoExposure 0' }, 'far' },
    { 'noon_far', { 'ren_DayNightHour 12' }, 'far' },
    { 'end', { 'ren_DayNight 0', 'ren_WeatherRampSeconds 60' }, 'close' },
}
