-- The interface's own signs, as outlines: the factions', the ones an objective shows, and the game's own small ones
-- (Drawing). Every place of the updated look and the launcher draws them from here at the size it needs, so they are
-- sharp at every interface size; no picture file is read for them.

local kSigns = {
    uef = 'M15.06 22.58L30.5 38.13L45.94 22.58L30.51 7.22L15.06 22.58ZM6.6 31.15L13.6 38.12' ..
        'L20.68 31.16L13.62 24.2L6.6 31.15ZM40.32 31.16L47.4 38.12L54.4 31.15L47.38 24.2' ..
        'L40.32 31.16ZM15.09 39.51L21.95 46.62L29.11 39.51L21.97 32.41L15.09 39.51ZM31.89 39.51' ..
        'L39.05 46.62L45.91 39.51L39.03 32.41L31.89 39.51ZM23.46 47.89L30.49 54.86L37.54 47.89' ..
        'L30.5 40.89L23.46 47.89Z',
    aeon = 'M12.8 34.98C13.68 34.86 14.67 34.63 15.56 34.64C21.6 34.71 24.78 40.21 26.49 45.23' ..
        'C27.28 42.73 27.66 39.68 29.81 37.99L31.19 37.99C33.34 39.68 33.72 42.73 34.51 45.23' ..
        'C36.22 40.21 39.4 34.71 45.44 34.64C46.33 34.63 47.32 34.86 48.2 34.98' ..
        'C49.03 25.62 46.84 16.18 40.22 9.31C39.33 8.4 37.05 6.44 35.81 6.19' ..
        'C35.53 6.14 35.42 6.31 35.19 6.32C35.21 6.41 35.09 6.65 35.13 6.81' ..
        'C35.31 7.53 36.33 8.72 36.69 9.49C37.51 11.26 37.92 13.25 38.07 15.19' ..
        'C38.24 17.41 38.27 19.88 37.76 22.06C36.87 25.86 33.95 31.93 29.05 30.31' ..
        'C26.11 29.34 24.69 26.39 23.81 23.66C22.76 20.36 22.62 16.89 23.12 13.44' ..
        'C23.4 11.53 24.18 9.6 25.14 7.94C25.34 7.58 25.77 7.21 25.87 6.81' ..
        'C25.91 6.65 25.79 6.41 25.81 6.32C25.58 6.31 25.47 6.14 25.19 6.19' ..
        'C23.95 6.44 21.67 8.4 20.78 9.31C14.16 16.18 11.97 25.62 12.8 34.98ZM30.46 56.74' ..
        'C30.86 56.39 31.46 56.04 31.77 55.56C33.66 52.58 33.51 45.5 31.86 42.44' ..
        'C31.56 41.87 30.95 41.41 30.52 40.97C30.11 41.37 29.49 41.82 29.19 42.35' ..
        'C27.45 45.42 27.37 52.44 29.19 55.49C29.48 55.98 30.06 56.37 30.46 56.74Z',
    cybran = 'M28.9 5.2L21.35 18.5L22.95 20.1L20.6 24.4L11.85 24.4L16.2 32L13.75 36.2L11.4 35.7' ..
        'L3.9 49L19.6 40.2L29.2 23.6ZM32.1 5.2L39.65 18.5L38.05 20.1L40.4 24.4L49.15 24.4' ..
        'L44.8 32L47.25 36.2L49.6 35.7L57.1 49L41.4 40.2L31.8 23.6ZM30.5 29.2L24.55 39.5H36.45Z' ..
        'M5.15 51.75L20.7 51.75L21.3 50L26 50L30.5 57.2L35 50L39.7 50L40.3 51.75L55.85 51.75' ..
        'L40.6 42.6L20.4 42.6Z',
    seraphim = 'M34.03 28.19C36 30.82 37.5 33.3 37.71 36.69C37.76 37.52 37.67 38.36 37.74 39.19' ..
        'C37.94 41.34 38.23 43.43 37.62 45.56C37.07 47.46 35.79 48.47 35.08 50.06' ..
        'C34.77 50.76 34.94 51.57 34.8 52.31C34.56 53.57 34.07 54.78 33.82 56.05' ..
        'C35.48 55.26 37.15 54.63 38.69 53.61C44.44 49.81 50.23 41.64 50.9 34.69' ..
        'C51.03 33.26 50.81 31.94 50.63 30.53C48.89 35.27 46.96 40.1 42.49 42.85' ..
        'C42.09 42.38 41.52 41.92 41.32 41.31C40.59 39.17 41.69 34.01 44.06 33.06' ..
        'C44.93 32.71 45.94 32.92 46.85 32.98C47.07 30.71 47.07 28.45 46.8 26.19' ..
        'C46.21 21.33 43.04 9 39.44 5.83C39.4 5.93 39.2 6.02 39.16 6.19' ..
        'C38.87 7.35 39.67 8.98 39.81 10.15C40.46 15.36 40.19 21.85 36.65 26.06' ..
        'C35.91 26.93 34.94 27.52 34.03 28.19ZM13.23 32.97C14.11 32.93 15.08 32.71 15.94 33.05' ..
        'C18.29 33.97 19.42 38.93 18.75 41.06C18.53 41.75 17.98 42.22 17.54 42.76' ..
        'C13.09 40.18 11.16 35.21 9.41 30.63C9.22 31.71 8.97 32.71 9.01 33.81' ..
        'C9.26 40.19 15.1 49.08 20.19 52.8C22.07 54.18 24.17 55.11 26.33 55.93' ..
        'C26.05 54.76 25.37 51.04 24.91 50.06C24.5 49.17 23.72 48.44 23.26 47.56' ..
        'C21.44 44.11 22.25 42.1 22.48 38.56C22.66 35.87 22.82 33.71 24.06 31.26' ..
        'C23.11 30.75 22.04 30.28 21.19 29.6C17.78 26.92 17.61 21.77 17.84 17.81' ..
        'C17.93 16.17 18.33 15.35 18.06 13.72C16.91 14.39 16.4 15.61 15.75 16.81' ..
        'C13.09 21.7 12 27.52 13.23 32.97ZM24.54 35.11C29.01 31.32 30.86 31.38 35.45 35' ..
        'C35.28 34.37 35.15 33.49 34.91 32.81C33.47 28.87 29.25 26.74 26.31 30.67' ..
        'C25.32 32 24.96 33.54 24.54 35.11ZM29.19 34.67C21.82 36.64 22.54 50.66 30.19 50.4' ..
        'C37.87 50.13 38.44 34.3 29.19 34.67Z',
}

-- The factions' own colours, for a sign that stands for the faction and not for a player.
local kColors = { uef = '2196f3', aeon = '4caf50', cybran = 'f44336', seraphim = 'ffc107' }

-- 60 x 60 as well, drawn in currentColor.
-- Griff's Groups key. The brackets keep the three arrowheads together at small HUD sizes.
local group = '<path d="M14 9H7V51H14M46 9H53V51H46" fill="none" stroke="currentColor" stroke-width="4"/>' ..
    '<path d="M30 11L40 28L30 24L20 28ZM19 29L28 45L19 41L10 45ZM41 29L50 45L41 41L32 45Z" fill="currentColor"/>'
local kSymbols = {
    groups = group,
    groupsHidden = group .. '<path d="M9 8L51 52" stroke="#15272b" stroke-width="9"/>' ..
        '<path d="M9 8L51 52" stroke="currentColor" stroke-width="4.5"/>',
    clock = '<g fill="none" stroke="currentColor" stroke-width="3.6"><circle cx="30" cy="30" r="22"/>' ..
        '<path d="M30 16V30L39 36" stroke-linecap="round" stroke-linejoin="round"/></g>' ..
        '<path d="M30 10.5V13M30 47V49.5M10.5 30H13M47 30H49.5" ' ..
        'stroke="currentColor" stroke-width="2.4"/>',
    -- the ring's four arcs leave a gap over each arrow head
    area = '<circle cx="30" cy="30" r="22" fill="none" stroke="currentColor" stroke-width="4.4" ' ..
        'stroke-dasharray="25.5 9.06" stroke-dashoffset="-4.53"/>' ..
        '<path d="M25 14L30 24L35 14L30 17ZM25 46L30 36L35 46L30 43ZM14 25L24 30L14 35L17 30ZM46 25L36 30' ..
        'L46 35L43 30Z" fill="currentColor"/>',
    unknown = '<circle cx="30" cy="30" r="22" fill="none" stroke="currentColor" stroke-width="3.6"/>' ..
        '<path d="M23.5 24.5A6.6 6.6 0 1 1 33 30.4C31 31.6 30 32.6 30 35.4" fill="none" stroke="currentColor" ' ..
        'stroke-width="4" stroke-linecap="round"/><circle cx="30" cy="42" r="2.6" fill="currentColor"/>',
}

local function Draw(size, body)
    if not rawget(_G, 'ScfaUi_Svg') then
        return nil
    end
    size = math.max(4, math.floor(size))
    -- a unit more on each side: the engine draws a picture without its outer pixel
    local edge = 60 / size
    local svg = string.format(
        '<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="%.4f %.4f %.4f %.4f">',
        size + 2, size + 2, -edge, -edge, 60 + 2 * edge, 60 + 2 * edge)
    return ScfaUi_Svg(size + 2, size + 2, { svg .. body .. '</svg>' }) or nil
end

--- Whether faction `key` ('uef', 'cybran', ...) has a sign here; a mod's faction doesn't.
function Has(key)
    return kSigns[key] ~= nil
end

--- Faction `key`'s sign filled with `rgb` ('rrggbb'), `size` screen pixels square: a texture path, or nil.
function Faction(key, rgb, size)
    local sign = kSigns[key]
    return sign and Draw(size, '<path d="' .. sign .. '" fill-rule="evenodd" fill="#' .. rgb .. '"/>') or nil
end

--- Faction `key`'s sign in the faction's own colour on a dark rim, as the lobby shows it: a texture path, or nil.
function Badge(key, size)
    local sign = kSigns[key]
    return sign and Draw(size, '<path d="' .. sign .. '" fill="#05090b" stroke="#05090b" stroke-width="5" ' ..
        'stroke-linejoin="round"/><path d="' .. sign .. '" fill="#' .. kColors[key] .. '"/>') or nil
end

--- The symbol `name` in `rgb`, `size` screen pixels square: a texture path, or nil.
function Symbol(name, rgb, size)
    return kSymbols[name] and Draw(size, '<g color="#' .. rgb .. '">' .. kSymbols[name] .. '</g>') or nil
end

-- `body`, drawn in the 60 x 60 square, with its middle at x, y and `scale` times as large.
local function At(x, y, scale, body)
    return string.format('<g transform="translate(%.3f %.3f) scale(%.3f)">', x - 30 * scale, y - 30 * scale, scale) ..
        body .. '</g>'
end

-- The game's own small signs, each in the pixels of its texture and at its place there (a button can show a part of
-- it), by the end of the texture's path. `T`: the skin's colours (vector.lua Palette).
local kGame = {
    ['/game/unit-over/icon-clock_large_bmp.dds'] = function(T)
        return At(19, 19, 0.7, '<circle cx="30" cy="30" r="22" fill="#' .. T.tint .. '"/><g color="#eef4f5">' ..
            kSymbols.clock .. '</g>')
    end,
    ['/game/target-area/target-area_bmp.dds'] = function()
        return At(31.5, 32, 1.09, '<g color="#ffe14a">' .. kSymbols.area .. '</g>')
    end,
    ['/dialogs/objective-unit/help-lg-graphics_bmp.dds'] = function(T)
        return At(46, 46, 1.2, '<circle cx="30" cy="30" r="29" fill="none" stroke="#' .. T.dim ..
            '" stroke-width="1"/><g color="#cfe0e4">' .. kSymbols.unknown .. '</g>')
    end,
    ['/game/orders-panel/no-parking_bmp.dds'] = function()
        local d = '<path d="M26.3 8.2A18.8 18.8 0 1 1 26.29 8.2ZM13 13.7L39.6 40.3" fill="none" stroke="#'
        return d .. '05090b" stroke-width="7" opacity=".6"/>' .. d .. 'ff3b30" stroke-width="4.2"/>'
    end,
    ['/game/temp_textures/checkmark.dds'] = function(T)
        local d = '<path d="M3.2 8.8L6.5 12.1L12.7 3.6" fill="none" stroke-linecap="round" ' ..
            'stroke-linejoin="round" stroke="#'
        return d .. '05090b" stroke-width="3.6" opacity=".6"/>' .. d .. T.glow .. '" stroke-width="2.3"/>' ..
            d .. T.core .. '" stroke-width="1"/>'
    end,
    ['/game/construction-tab_btn/units-select_icon_bmp.dds'] = function(T)
        return '<path d="M15 10H12.2V23H15M42 10H44.8V23H42" fill="none" stroke="#' .. T.glow ..
            '" stroke-width="1.4"/>' ..
            '<path d="M16.2 13H22.2V19.2H16.2ZM28.2 11.4L32.2 19.2H24.2ZM34 19.2V17A3.6 4 0 0 1 41.2 17V19.2Z" ' ..
            'fill="#' .. T.core .. '"/>'
    end,
    ['/game/orders/glow-02_bmp.dds'] = function(T)
        return '<circle cx="24" cy="24" r="17" fill="#' .. T.core .. '" filter="blur(3)"/>'
    end,
    -- the frame of the touch controls' buttons (griffhud.lua)
    ['/scfa/textures/ui/griff-key.dds'] = function(T)
        local d = 'M22 5H90L107 22V90L90 107H22L5 90V22Z'
        return '<defs><linearGradient id="key" x2="0" y2="1"><stop offset="0" stop-color="#' .. T.dim ..
            '" stop-opacity=".42"/><stop offset="1" stop-color="#' .. T.tint .. '" stop-opacity=".9"/>' ..
            '</linearGradient></defs><path d="' .. d .. '" fill="#05090b" opacity=".82"/>' ..
            '<path d="' .. d .. '" fill="url(#key)"/>' ..
            '<path d="' .. d .. '" fill="none" stroke="#' .. T.glow .. '" stroke-width="7" opacity=".22"/>' ..
            '<path d="' .. d .. '" fill="none" stroke="#' .. T.glow .. '" stroke-width="3"/>' ..
            '<path d="M32 17H48M64 17H80M32 95H48M64 95H80M17 40V72M95 40V72" stroke="#' .. T.core ..
            '" stroke-width="3"/>'
    end,
}

--- The drawing that stands for the game's own small sign `texture` in the skin's colours `T`, in the texture's pixels
--- (chrome.lua's Swap asks for it), or nil when it isn't one.
function Drawing(texture, T)
    local lower = string.lower(texture)
    local own = kGame[lower]
    if not own then
        -- inside a skin's folder: /textures/ui/<skin>/game/...
        local _, _, rest = string.find(lower, '^/textures/ui/[^/]+(/.+)$')
        own = rest and kGame[rest]
    end
    return own and own(T) or nil
end
