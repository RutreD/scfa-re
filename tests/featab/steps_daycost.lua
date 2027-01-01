-- What a running day costs (docs/modding/MAP_ENVIRONMENT.md, "What it costs"): the paused battle with the day off,
-- held at an hour, running at the default 30 minutes a day and at the fastest 2 minutes, where the sun's direction
-- steps about twelve times a second and everything worked out per direction is redone as often. Run with a frame
-- dumped only every ten minutes, so the frame times are the game's own.
AB_PRESETS = {
    mid = { 120, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm', { 'ren_DayNight 0', 'ren_DayNightHour -1', 'ren_Weather 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'mid' },
    { 'off', {}, 'mid' },
    { 'held_10', { 'ren_DayNight 2', 'ren_DayNightHour 10' }, 'mid' },
    { 'running_30', { 'ren_DayNightHour -1', 'ren_DayNightMinutes 30' }, 'mid' },
    { 'running_2', { 'ren_DayNightMinutes 2' }, 'mid' },
    { 'off_again', { 'ren_DayNight 0', 'ren_DayNightMinutes 0' }, 'mid' },
    { 'end', { 'ren_WeatherRampSeconds 60' }, 'mid' },
}
