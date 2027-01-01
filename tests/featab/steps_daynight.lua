-- Day and night (ren_DayNight, %s): one view held at hours round the clock, close and
-- from far out. Noon should be the map as its author lit it; the low sun warm with long shadows; the night dim, with
-- units still easy to read; no hour may flicker or jump as it is held.
AB_PRESETS = {
    close = { 40, 0.9, 0, 0, 0 },
    far = { 200, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    -- with the exposure fixed, so each hour shows the light it has
    { 'own_sun', { 'ren_DayNight 0', 'ren_DayNightHour -1', 'ren_Weather 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0',
        'ren_HdrAutoExposure 0' }, 'close' },
    { 'noon', { 'ren_DayNight 2', 'ren_DayNightHour 12' }, 'close' },
    { 'morning', { 'ren_DayNightHour 8' }, 'close' },
    { 'sunrise', { 'ren_DayNightHour 4.7' }, 'close' },
    { 'evening', { 'ren_DayNightHour 17.5' }, 'close' },
    { 'sunset', { 'ren_DayNightHour 19.2' }, 'close' },
    { 'night', { 'ren_DayNightHour 0' }, 'close' },
    -- with automatic exposure, which must not turn the night into day
    { 'night_auto', { 'ren_HdrAutoExposure 1' }, 'close' },
    { 'sunset_auto', { 'ren_DayNightHour 19.2' }, 'close' },
    { 'noon_auto', { 'ren_DayNightHour 12' }, 'close' },
    { 'night_far', { 'ren_DayNightHour 0' }, 'far' },
    { 'sunset_far', { 'ren_DayNightHour 19.2' }, 'far' },
    { 'noon_far', { 'ren_DayNightHour 12' }, 'far' },
    { 'running', { 'ren_DayNightHour -1', 'ren_DayNightMinutes 2' }, 'far' },
    { 'end', { 'ren_DayNight 0', 'ren_DayNightMinutes 0', 'ren_WeatherRampSeconds 60', 'ren_HdrAutoExposure 0' },
      'close' },
}
