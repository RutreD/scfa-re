-- Vulkan, this branch's additions: the HDR bloom in a firing battle off and on (threshold 2), then snow with terrain
-- tessellation on under the test flash, and the same without the flash.
AB_PRESETS = {
    close = { 18, 0.8, 0, 0, 0 },
    mid = { 32, 0.9, 0, 0, 0 },
}
BASE = { 'ren_Hdr 1', 'ren_HdrCurve 2', 'ren_BloomWide 1', 'ren_CloudShadows 0', 'ren_Weather 0', 'ren_HdrAutoExposure 1',
    'ren_DynLights 3', 'ren_DynamicLights 0', 'ren_DynLightsTest 0', 'ren_TerrainTessellation 1' }
local function with(extra)
    local t = {}
    for _, v in ipairs(BASE) do table.insert(t, v) end
    for _, v in ipairs(extra) do table.insert(t, v) end
    return t
end
AB_STEPS = {
    { 'warm', with({ 'ren_HdrBloom 0' }), 'close' },
    { 'b0', with({ 'ren_HdrBloom 0' }), 'close' },
    { 't2', with({ 'ren_HdrBloom 0.4', 'ren_HdrBloomThreshold 2' }), 'close' },
    { 'snow_lit', with({ 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2', 'ren_DynLightsTest 25' }), 'mid' },
    { 'snow_off', with({ 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }), 'mid' },
}
