-- Snow under the vibrance grade (1) and the film grade (2), with the High preset's film HDR curve and automatic
-- exposure, from close and the play view; cloud shadows off so the frames hold still.
SNOW = { 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2', 'ren_CloudShadows 0', 'ren_Hdr 1', 'ren_HdrCurve 1',
    'ren_HdrAutoExposure 1', 'ren_HdrBloom 0.4', 'ren_GradeColour 0.85', 'ren_GradeContrast 0.15', 'ren_Grade 1' }
AB_PRESETS = {
    close = { 32, 0.9, 0, 0, 0 },
    play = { 90, 1.0, 0, 0, 0 },
}
AB_STEPS = {
    { 'warm', SNOW, 'close' },
    { 'g1_close', {}, 'close' },
    { 'g1_play', {}, 'play' },
    { 'film_play', { 'ren_Grade 2' }, 'play' },
    { 'film_close', {}, 'close' },
}
