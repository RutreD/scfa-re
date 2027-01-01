-- Wet ground without rain in front of the sun (ren_Weather): the first seconds of rain on ground that is wet at once,
-- and the ground after the rain has stopped, still wet, at the map's own sun, at noon, at a low sun and at noon with
-- ren_Hdr 0.
-- Puddles towards the sun should show a soft bright patch, never hard white shapes. Which way the sun stands depends on
-- the map, so every sun is looked at from more than one side.
-- Run with -Tx/-Ty/-Tz on open ground; the interface is hidden from the first step on.
AB_PRESETS = {
    west = { 45, 0.6, 0.8, 0, 0 }, east = { 45, 0.6, -0.8, 0, 0 }, north = { 45, 0.6, 0, 0, 0 },
    south = { 45, 0.6, 3.14, 0, 0 }, play = { 60, 1.1, 0, 0, 0 },
}
AB_STEPS = {
    { 'dry', { 'ren_CloudShadows 0', 'ren_HdrAutoExposure 0', 'ren_DayNight 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0',
        'ren_Weather 0', "UI_Lua import('/lua/ui/game/gamemain.lua').HideGameUI('on')" }, 'west' },
    { 'setin', { 'ren_Weather 1' }, 'west' }, { 'rain', {}, 'west' }, { 'rain_on', {}, 'west' },
    { 'stop', { 'ren_WeatherRampSeconds 2000', 'ren_Weather 0' }, 'west' }, { 'fading', {}, 'west' },
    { 'after_west', {}, 'west' }, { 'after_east', {}, 'east' }, { 'after_north', {}, 'north' },
    { 'after_south', {}, 'south' }, { 'after_play', {}, 'play' },
    { 'noon_play', { 'ren_DayNight 2', 'ren_DayNightHour 12' }, 'play' }, { 'noon_west', {}, 'west' },
    { 'noon_north', {}, 'north' }, { 'noon_south', {}, 'south' },
    { 'low_south', { 'ren_DayNightHour 18.5' }, 'south' }, { 'low_west', {}, 'west' }, { 'low_east', {}, 'east' },
    { 'low_north', {}, 'north' },
    { 'ldr_west', { 'ren_DayNightHour 12', 'ren_Hdr 0' }, 'west' }, { 'ldr_play', {}, 'play' }, { 'last', {}, 'play' },
}
