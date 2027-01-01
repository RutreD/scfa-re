-- Wrecks made on snow that lies already: the burnt ground and the pieces on white, hot and cold.
AB_PRESETS = {
    near = { 30, 0.9, 0, 3, 5 },
    factory = { 22, 0.85, 0, 7, 9 },
}
AB_STEPS = {
    { 'warm', { 'ren_CloudShadows 0', 'ren_HdrAutoExposure 0', 'ren_WreckGlow 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'near' },
    { 'a', {}, 'near' }, { 'b', {}, 'near' }, { 'c', {}, 'factory' }, { 'd', {}, 'factory' },
}
