-- Craters and burnt ground (ren_HitMarks) of the 'shelling' scene on snow that lies, then while more snow falls on them.
AB_PRESETS = { play = { 48, 1.1, 0, 0, 2 }, close = { 14, 0.8, 0, 2, 0 } }
AB_STEPS = {
    { 'warm', { 'ren_CloudShadows 0', 'ren_HdrAutoExposure 0', 'ren_HitMarks 1', 'ren_WeatherRampSeconds 0', 'ren_WeatherChangeSeconds 0', 'ren_Weather 2' }, 'play' },
    { 'firing', {}, 'play' }, { 'firing2', {}, 'play' }, { 'firing3', {}, 'play' }, { 'quiet', {}, 'play' }, { 'close', {}, 'close' },
    { 'off', { 'ren_HitMarks 0' }, 'close' },
}
