-- Grass tufts (ren_Grass) on a green map: off and on from very close, close and a player's height; then snow over
-- it (the tufts take the snow's colour and leave the white ground), then the camera far (no tufts drawn at all).
AB_PRESETS = {
    closest = { 15, 0.75, 0, 0, 0 },
    close = { 30, 0.9, 0, 0, 0 },
    mid = { 90, 1.0, 0, 0, 0 },
    far = { 350, 1.35, 0, 0, 0 },
}
AB_STEPS = {
    { 'off_closest', { 'ren_CloudShadows 0', 'ren_Weather 0', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Grass 0' }, 'closest' },
    { 'on_closest', { 'ren_Grass 1' }, 'closest' },
    { 'debug_closest', { 'ren_GrassDebug 1' }, 'closest' },
    { 'debug_close', {}, 'close' },
    { 'off_close', { 'ren_GrassDebug 0', 'ren_Grass 0' }, 'close' },
    { 'on_close', { 'ren_Grass 1' }, 'close' },
    { 'off_mid', { 'ren_Grass 0' }, 'mid' },
    { 'on_mid', { 'ren_Grass 1' }, 'mid' },
    { 'decal_closest', {}, 'closest' },
    { 'tall_close', { 'ren_GrassHeight 0.24' }, 'close' },
    { 'snow_close', { 'ren_GrassHeight 0.2', 'ren_Weather 2' }, 'close' },
    { 'on_far', { 'ren_Weather 0' }, 'far' },
}
