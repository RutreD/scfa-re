-- Direct3D 11 with this branch's HDR additions: automatic exposure off and on, the HDR bloom, and snow under the test
-- flash, on SCMP_009 standing still but not paused.
AB_PRESETS = {
    play = { 60, 0.95, 0, 0, 0 },
    mid = { 32, 0.9, 0, 0, 0 },
}
BASE = { 'ren_Hdr 1', 'ren_HdrCurve 2', 'ren_BloomWide 1', 'ren_CloudShadows 0', 'ren_Weather 0', 'ren_DynLights 3',
    'ren_DynamicLights 0', 'ren_HdrBloom 0', 'ren_HdrAutoExposure 0', 'ren_DynLightsTest 0' }
local function with(extra)
    local t = {}
    for _, v in ipairs(BASE) do table.insert(t, v) end
    for _, v in ipairs(extra) do table.insert(t, v) end
    return t
end
AB_STEPS = {
    { 'warm', with({}), 'play' },
    { 'off_play', with({}), 'play' },
    { 'auto_play', with({ 'ren_HdrAutoExposure 1' }), 'play' },
    { 'bloom_play', with({ 'ren_HdrAutoExposure 1', 'ren_HdrBloom 0.4' }), 'play' },
    { 'snow_mid', with({ 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2', 'ren_DynLightsTest 25' }), 'mid' },
    { 'snowoff_mid', with({ 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }), 'mid' },
}
