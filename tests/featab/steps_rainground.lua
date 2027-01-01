-- Rain on the ground (ren_Weather 1): dry and fully wet ground from low, play, far and wide views, at noon and at a low
-- sun. Wet ground should be darker and a little deeper in colour, with puddles that break up at their edges in hollows
-- and on level spots; slopes, rock and grass stay matte, and no view should look like a polished floor or one even
-- sheet. 'glance' looks along the ground and 'west'/'east' look across it towards the two sides the sun can stand on,
-- where a glossy floor would mirror the sky or the sun.
-- Run with -Tx/-Ty/-Tz on open ground; the interface is hidden from the first step on.
AB_PRESETS = {
    low = { 18, 0.75, 0, 0, 0 },
    glance = { 30, 0.42, 0, 0, 0 },
    west = { 45, 0.6, 0.8, 0, 0 },
    east = { 45, 0.6, -0.8, 0, 0 },
    play = { 60, 1.1, 0, 0, 0 },
    far = { 180, 1.2, 0, 0, 0 },
    wide = { 420, 1.35, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm', { 'ren_CloudShadows 0', 'ren_HdrAutoExposure 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 0', 'ren_DayNight 2',
        'ren_DayNightHour 12', "UI_Lua import('/lua/ui/game/gamemain.lua').HideGameUI('on')" }, 'play' },
    { 'dry_low', {}, 'low' }, { 'dry_west', {}, 'west' }, { 'dry_play', {}, 'play' }, { 'dry_far', {}, 'far' },
    { 'dry_wide', {}, 'wide' },
    { 'wet_wide', { 'ren_Weather 1' }, 'wide' }, { 'wet_far', {}, 'far' }, { 'wet_play', {}, 'play' },
    { 'wet_glance', {}, 'glance' }, { 'wet_low', {}, 'low' }, { 'wet_west', {}, 'west' }, { 'wet_east', {}, 'east' },
    { 'sunlow_low', { 'ren_DayNightHour 18.5' }, 'low' }, { 'sunlow_west', {}, 'west' }, { 'sunlow_east', {}, 'east' },
    { 'sunlow_play', {}, 'play' }, { 'sunlow_far', {}, 'far' },
    { 'drylow_far', { 'ren_Weather 0' }, 'far' }, { 'drylow_play', {}, 'play' }, { 'drylow_west', {}, 'west' },
}
