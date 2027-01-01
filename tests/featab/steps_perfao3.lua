-- M8: what each part of High's ambient occlusion costs in SCMP_009's dense forest (High from the prefs, ray-traced
-- AO off): all on, then without the smoothing draws, without contact shadows, without terrain shadows, with nearest
-- depth taps, and all four off; the middle view, then the close view.
AB_PRESETS = {
    close = { 30, 0.9, 0, 0, 0 },
    mid = { 90, 1.0, 0, 0, 0 },
}
local ON = { 'ren_AOSmoothReach 1.5', 'ren_AoContact 1', 'ren_TerrainShadows 1', 'ren_AOTapInterp 1' }
AB_STEPS = {
    { 'warm1', { 'ren_MaxFps 1000', 'ren_RenderScale 1', 'ren_Grass 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0' }, 'mid' },
    { 'all_mid', {}, 'mid' },
    { 'nosmooth_mid', { 'ren_AOSmoothReach 0' }, 'mid' },
    { 'nocontact_mid', { ON[1], 'ren_AoContact 0' }, 'mid' },
    { 'noterrain_mid', { ON[2], 'ren_TerrainShadows 0' }, 'mid' },
    { 'nointerp_mid', { ON[3], 'ren_AOTapInterp 0' }, 'mid' },
    { 'none_mid', { 'ren_AOSmoothReach 0', 'ren_AoContact 0', 'ren_TerrainShadows 0' }, 'mid' },
    { 'all_mid2', ON, 'mid' },
    { 'all_close', {}, 'close' },
    { 'none_close', { 'ren_AOSmoothReach 0', 'ren_AoContact 0', 'ren_TerrainShadows 0', 'ren_AOTapInterp 0' }, 'close' },
    { 'all_close2', ON, 'close' },
}
