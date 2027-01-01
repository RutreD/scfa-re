-- Bright effects over ground that is bright already in the HDR picture: the same view with the old and the new blends,
-- bloom and lights, each part on its own, on clear sand, at night and on lying snow. Run it on a map with bright sand
-- (Z-D Rasty Lite), paused in a fight, once with scene 'battle' (beams, explosions, weapon lights) and once with
-- 'shieldsiege' (domes on the sand). OLD is the picture as it was before; NEW the defaults.
AB_PRESETS = {
    close = { 40, 0.9, 0, 0, 0 },
    far = { 90, 1.0, 0, 0, 0 },
}
OLD = { 'ren_HdrEffectCover 0', 'ren_HdrShieldSoft 0', 'ren_HdrBloomRoom 0', 'ren_DynLightsBright 0' }
NEW = { 'ren_HdrEffectCover 0.6', 'ren_HdrShieldSoft 0.4', 'ren_HdrBloomRoom 0.6', 'ren_DynLightsBright 0.7' }
AB_STEPS = {
    -- every bloom and the lights on, as the Ultra preset has them; the interface off
    { 'warm', { 'ren_Hdr 1', 'ren_Weather 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_HdrAutoExposure 0', 'ren_Bloom 1',
        'ren_BloomWide 1', 'ren_HdrBloom 0.4', 'ren_DynLights 4', 'ren_CloudShadows 0',
        "UI_Lua import('/lua/ui/game/gamemain.lua').HideGameUI('on')" }, 'close' },
    { 'sand_old', OLD, 'close' },
    { 'sand_new', NEW, 'close' },
    -- one part back to the old way at a time: which of them burns the sand
    { 'sand_oldcover', { 'ren_HdrEffectCover 0' }, 'close' },
    { 'sand_oldshield', { 'ren_HdrEffectCover 0.6', 'ren_HdrShieldSoft 0' }, 'close' },
    { 'sand_oldbloom', { 'ren_HdrShieldSoft 0.4', 'ren_HdrBloomRoom 0' }, 'close' },
    { 'sand_oldlights', { 'ren_HdrBloomRoom 0.6', 'ren_DynLightsBright 0' }, 'close' },
    { 'sand_new2', NEW, 'close' }, -- against sand_new: what changes on its own while paused
    -- without any bloom, to tell its share from the effects' own light: old, then new
    { 'sand_nobloom_old', { 'ren_Bloom 0', 'ren_HdrBloom 0', 'ren_HdrEffectCover 0', 'ren_HdrShieldSoft 0',
        'ren_DynLightsBright 0' }, 'close' },
    { 'sand_nobloom_new', NEW, 'close' },
    { 'sand_far_new', { 'ren_Bloom 1', 'ren_HdrBloom 0.4' }, 'far' },
    { 'sand_far_old', OLD, 'far' },
    -- dark ground: the effects and the bloom have to stay as lively as before
    { 'night_old', { 'ren_DayNight 2', 'ren_DayNightHour 0' }, 'close' },
    { 'night_new', NEW, 'close' },
    { 'night_oldcover', { 'ren_HdrEffectCover 0' }, 'close' },
    { 'night_oldbloom', { 'ren_HdrEffectCover 0.6', 'ren_HdrBloomRoom 0' }, 'close' },
    -- without HDR nothing may change between the first two; the third against the first is what moves on its own
    { 'ldr_old', { 'ren_DayNight 0', 'ren_DayNightHour -1', 'ren_Hdr 0', 'ren_HdrEffectCover 0',
        'ren_HdrShieldSoft 0', 'ren_HdrBloomRoom 0', 'ren_DynLightsBright 0' }, 'close' },
    { 'ldr_new', NEW, 'close' },
    { 'ldr_old2', OLD, 'close' },
    -- the beams over snow
    { 'snow_old', { 'ren_Hdr 1', 'ren_Weather 2', 'ren_HdrEffectCover 0',
        'ren_HdrShieldSoft 0', 'ren_HdrBloomRoom 0', 'ren_DynLightsBright 0' }, 'close' },
    { 'snow_new', NEW, 'close' },
    { 'snow_oldcover', { 'ren_HdrEffectCover 0' }, 'close' },
    { 'snow_cover1', { 'ren_HdrEffectCover 1' }, 'close' },
    { 'end', { 'ren_Weather 0', 'ren_WeatherRampSeconds 60', 'ren_CloudShadows 1', 'ren_HdrEffectCover 0.6',
        'ren_HdrShieldSoft 0.4', 'ren_HdrBloomRoom 0.6', 'ren_DynLightsBright 0.7',
        "UI_Lua import('/lua/ui/game/gamemain.lua').HideGameUI('off')" }, 'close' },
}
