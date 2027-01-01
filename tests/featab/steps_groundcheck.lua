-- Range rings, order lines and the exposure meter in the cases beside plain grass (the orders scene, all selected, Shift
-- held): over raised snow, under cloud shadows, the renderer's scaled world, and a tilted view past the map's edge.
AB_PRESETS = {
    mid = { 45, 1.0, 0, 0, 2 },
    edge = { 60, 0.45, 1.57, 300, 0 },
}
AB_STEPS = {
    { 'warm', { 'range_RenderSelected true', 'ren_Grass 1', 'ren_Weather 0', 'ren_CloudShadows 0', 'ren_HdrAutoExposure 1' }, 'mid' },
    { 'snow', { 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'mid' },
    { 'snow_off', { 'ren_GroundInterface 0' }, 'mid' },
    { 'clouds', { 'ren_GroundInterface 1', 'ren_Weather 0', 'ren_CloudShadows 0.45' }, 'mid' },
    { 'scaled', { 'ren_CloudShadows 0', 'ren_RenderScale 0.7' }, 'mid' },
    { 'scaled_off', { 'ren_GroundInterface 0' }, 'mid' },
    { 'edge_auto', { 'ren_RenderScale 1', 'ren_GroundInterface 1' }, 'edge' },
    { 'edge_noauto', { 'ren_HdrAutoExposure 0' }, 'edge' },
}
