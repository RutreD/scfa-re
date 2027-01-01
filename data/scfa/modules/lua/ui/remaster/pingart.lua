-- Remastered UI look (Options > Interface): the pings' pictures and the pause frame's edges from the design (social.js
-- pingRing(), pingEdge(), pingPin(), plate, pauseEdge()), drawn on the game's own texture squares so the game sizes,
-- turns and moves them as before: the ring that grows where a ping was put (alert, move, attack, nuke), the arrows at
-- the screen's edge toward one out of sight, a marker's pin, the light along the screen's edges while the game is
-- paused. Called from chrome.lua's Swap for these textures. A marker's name plate is a frame of vector.lua (markerlook.lua).

local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local N = Vector.Parts.N

local kColors = { yellow = 'ffcf3a', blue = '46d2ff', red = 'ff5a4a', nuke = 'ffcf3a' }
-- the texture's suffix to the arrow's turn, clockwise from pointing up (measured on the game's own arrows)
local kTurns = { b = 0, br = 45, r = 90, tr = 135, t = 180, tl = 225, l = 270, bl = 315 }

local Signs = {
    yellow = function(c)
        return '<path d="M100 74L124 100L100 126L76 100Z" fill="none" stroke="#' .. c .. '" stroke-width="4"/>' ..
            '<path d="M100 88V104M100 110V113" stroke="#' .. c .. '" stroke-width="5" stroke-linecap="round"/>'
    end,
    blue = function(c)
        return '<g fill="none" stroke="#' .. c .. '" stroke-width="4" stroke-linejoin="round"><path d="M100 72V128M72 100H128"/>' ..
            '<path d="M92 80L100 72L108 80M92 120L100 128L108 120M80 92L72 100L80 108M120 92L128 100L120 108"/></g>'
    end,
    red = function(c)
        return '<g fill="none" stroke="#' .. c .. '" stroke-width="4"><circle cx="100" cy="100" r="18"/>' ..
            '<path d="M100 70V86M100 114V130M70 100H86M114 100H130"/></g><circle cx="100" cy="100" r="4" fill="#' .. c .. '"/>'
    end,
    nuke = function(c)
        local s = '<circle cx="100" cy="100" r="34" fill="#0b0f10" stroke="#' .. c .. '" stroke-width="4"/><g fill="#' .. c .. '">'
        for _, a in { 0, 120, 240 } do
            local a0, a1 = (a - 30) * math.pi / 180, (a + 30) * math.pi / 180
            s = s .. '<path d="M100 100L' .. N(100 + 30 * math.sin(a0)) .. ' ' .. N(100 - 30 * math.cos(a0)) .. 'A30 30 0 0 1 ' ..
                N(100 + 30 * math.sin(a1)) .. ' ' .. N(100 - 30 * math.cos(a1)) .. 'Z"/>'
        end
        return s .. '</g><circle cx="100" cy="100" r="8" fill="#0b0f10"/><circle cx="100" cy="100" r="5" fill="#' .. c .. '"/>'
    end,
}

local function Ring(kind)
    local c = kColors[kind]
    local s = '<circle cx="100" cy="100" r="88" fill="none" stroke="#' .. c .. '" stroke-width="12" opacity=".3" ' ..
        'filter="blur(5)"/><circle cx="100" cy="100" r="88" fill="none" stroke="#' .. c .. '" stroke-width="3.5"/>' ..
        '<circle cx="100" cy="100" r="88" fill="none" stroke="#fff" stroke-width="1.2" opacity=".7"/>' ..
        '<circle cx="100" cy="100" r="64" fill="none" stroke="#' .. c .. '" stroke-width="2" stroke-dasharray="3 7" opacity=".8"/>'
    for _, a in { 0, 90, 180, 270 } do
        s = s .. '<path d="M100 4V18" stroke="#' .. c .. '" stroke-width="4" transform="rotate(' .. a .. ' 100 100)"/>'
    end
    return s .. Signs[kind](c)
end

local function Edge(kind, turn, state)
    local c = kColors[kind]
    local hot = state ~= 'up'
    local core = state == 'down' and 'ffffff' or (hot and 'fff6d8' or c)
    local g = '<path d="M15 22L26 11L37 22M15 30L26 19L37 30" fill="none" stroke-linecap="round" stroke-linejoin="round"'
    return '<g transform="rotate(' .. turn .. ' 26 26)">' .. g .. ' stroke="#' .. c .. '" stroke-width="8" opacity="' ..
        (hot and '.55' or '.35') .. '" filter="blur(2.5)"/>' .. g .. ' stroke="#' .. core .. '" stroke-width="3.4"/></g>'
end

local function Glow(kind)
    return '<circle cx="26" cy="26" r="14" fill="#' .. kColors[kind] .. '" opacity=".55" filter="blur(7)"/>'
end

local function Pin(T)
    local d = 'M10 1.5L18.5 10L10 18.5L1.5 10Z'
    return '<path d="' .. d .. '" fill="none" stroke="#04080a" stroke-width="3"/><path d="' .. d ..
        '" fill="none" stroke="#' .. T.core .. '" stroke-width="1.6"/>'
end

-- The pause frame's edge (social.js pauseEdge()): the game's 20-pixel strip, stretched along its edge, the faction's
-- light strongest at the screen's edge, with its line there, and fading inward.
local kPauseEdges = {
    top = { '0 0 0 1', 'M0 1.6H20' },
    bottom = { '0 1 0 0', 'M0 18.4H20' },
    left = { '0 0 1 0', 'M1.6 0V20' },
    right = { '1 0 0 0', 'M18.4 0V20' },
}
local function PauseEdge(side, T)
    local e = kPauseEdges[side]
    local _, _, x1, y1, x2, y2 = string.find(e[1], '(%d) (%d) (%d) (%d)')
    return '<defs><linearGradient id="pe" x1="' .. x1 .. '" y1="' .. y1 .. '" x2="' .. x2 .. '" y2="' .. y2 .. '">' ..
        '<stop offset="0" stop-color="#' .. T.glow .. '" stop-opacity=".75"/><stop offset="1" stop-color="#' .. T.glow ..
        '" stop-opacity="0"/></linearGradient></defs><rect width="20" height="20" fill="url(#pe)"/><path d="' .. e[2] ..
        '" stroke="#' .. T.core .. '" stroke-width="1.6"/>'
end

-- The unit view's stat icons (FAF's /game/unit_view_icons/*.dds) as the design's glyphs (kit.js massG, energyG, the
-- wrench, kills, nuke, tml, shieldG, fuel, cargo, unknown and idle), on a 48-unit square scaled to the texture's own.
local kWrench = 'M14.7 6.3a1 1 0 0 0 0 1.4l1.6 1.6a1 1 0 0 0 1.4 0l3.77-3.77a6 6 0 0 1-7.94 7.94l-6.91 6.91a2.12 2.12 0 0 1' ..
    '-3-3l6.91-6.91a6 6 0 0 1 7.94-7.94l-3.76 3.76z'
local kUnitIcons = {
    mass = { '9be52e', '<path d="M5.5 26A18.5 18.5 0 0 1 42.5 26H34A10 10 0 0 0 14 26Z" fill="currentColor"/>' ..
        '<circle cx="24" cy="24.5" r="5.4" fill="currentColor"/><path d="M12 33.5H19.6L24 37.6L28.4 33.5H36L24 45Z" ' ..
        'fill="currentColor"/>' },
    energy = { 'ffa51f', '<path d="M38.58 12.61A18.5 18.5 0 0 1 12.61 38.58" fill="none" stroke="currentColor" ' ..
        'stroke-width="4.4"/><path d="M9.42 35.39A18.5 18.5 0 0 1 35.39 9.42" fill="none" stroke="currentColor" ' ..
        'stroke-width="4.4"/><path d="M29 9L14 25.5H22.5L18 39L34 21.5H25Z" fill="currentColor"/>' },
    build = { 'e6edef', '<g transform="translate(48 0) scale(-2 2)"><path d="' .. kWrench .. '" fill="currentColor"/></g>' },
    kills = { 'ffd24a', '<circle cx="24" cy="24" r="14" fill="none" stroke="currentColor" stroke-width="4"/><path d="M24 2V12M24 36V46M2 24H12M36 24H46" fill="none" stroke="currentColor" stroke-width="4"/><circle cx="24" cy="24" r="4.5" fill="currentColor"/>' },
    missiles = { 'ff8a4a', '<g transform="rotate(45 24 24)"><path d="M24 2C28 6 30 11 30 16V33L35 39V45L24 41L13 45V39L18 33V16C18 11 20 6 24 2Z" fill="currentColor"/></g>' },
    tactical = { 'ffb04a', '<g transform="rotate(45 24 24)"><path d="M24 7C27 10 28 13 28 17V32L32 37V42L24 39L16 42V37L20 32V17C20 13 21 10 24 7Z" fill="currentColor"/></g>' },
    shield = { '6ad6ff', '<path d="M24 4L40 10V22C40 33 33 40 24 44C15 40 8 33 8 22V10Z" fill="currentColor" fill-opacity=".3" stroke="currentColor" stroke-width="4" stroke-linejoin="round"/>' },
    fuel = { 'ffcf3a', '<path d="M24 4C24 4 10 21 10 30A14 14 0 0 0 38 30C38 21 24 4 24 4Z" fill="currentColor"/>' },
    attached = { 'cfe0e4', '<circle cx="17" cy="24" r="10" fill="none" stroke="currentColor" stroke-width="4.5"/><circle cx="31" cy="24" r="10" fill="none" stroke="currentColor" stroke-width="4.5"/>' },
    unidentified = { 'cfe0e4', '<path d="M16 17A8 8 0 1 1 28 24C25.5 25.5 24 27 24 30V32" fill="none" stroke="currentColor" stroke-width="5" stroke-linecap="round"/><circle cx="24" cy="40" r="3.2" fill="currentColor"/>' },
    idle = { 'ffc02e', '<path d="M24 8L42 39H6Z" fill="currentColor"/><path d="M24 18V29" stroke="#120d02" stroke-width="4"/><circle cx="24" cy="34.2" r="2.3" fill="#120d02"/>' },
}
local function UnitIcon(texture, name)
    local icon = kUnitIcons[name]
    local w, h = GetTextureDimensions(texture)
    if not icon or not w or not h or w < 1 or h < 1 then
        return nil
    end
    local size = math.min(w, h)
    return '<g transform="translate(' .. (w - size) / 2 .. ' ' .. (h - size) / 2 .. ') scale(' .. size / 48 ..
        ')" color="#' .. icon[1] .. '">' .. icon[2] .. '</g>'
end

-- The construction panel's page and scroll buttons (FAF's /game/construct-sm_btn/): the design's small key (screens.js
-- sm: light glass like the build cells, a thin dim rim and a faint wash of the faction's light; the rim lit under the
-- pointer) and its signs (kit.js first, prev, pause and loop, 48 units) in the light.
local function PageButton(texture, state, T)
    local w, h = GetTextureDimensions(texture)
    if not w or not h or w < 4 or h < 4 then
        return nil
    end
    local lit = state == 'over' or state == 'selected'
    local r = 4
    local d = string.format('M%.2f .5H%.2fQ%.2f .5 %.2f %.2fV%.2fQ%.2f %.2f %.2f %.2fH%.2fQ.5 %.2f .5 %.2fV%.2fQ.5 .5 %.2f .5Z',
        r, w - r, w - .5, w - .5, r, h - r, w - .5, h - .5, w - r, h - .5, r, h - .5, h - r, r, r)
    return '<g opacity="' .. (state == 'dis' and '.45' or '1') .. '"><path d="' .. d .. '" fill="#' .. T.glow ..
        '" fill-opacity="' .. (lit and '.16' or '.06') .. '" stroke="#' .. (lit and T.glow or T.dim) ..
        '" stroke-opacity="' .. (lit and '.9' or '.55') .. '"/></g>'
end

-- A veteran mark: screens.js vetChev, an upward chevron (^, as FAF's) 10 wide on a 16 square, narrow enough to stay
-- apart where FAF lays the marks overlapping.
local function VetChevron(texture, T)
    local w, h = GetTextureDimensions(texture)
    if not w or not h or w < 1 or h < 1 then
        return nil
    end
    local size = math.min(w, h)
    return '<g transform="translate(' .. (w - size) / 2 .. ' ' .. (h - size) / 2 .. ') scale(' .. size / 16 ..
        ')"><path d="M3 11.5L8 6.5L13 11.5V14L8 9L3 14Z" fill="#' .. T.glow .. '" stroke="#' .. T.glow ..
        '" stroke-width="1.2" stroke-linejoin="round"/></g>'
end

local kArrows = {
    back = '<path d="M34.5 8V40L13.5 24Z" fill="currentColor"/>',
    rewind = '<path d="M40 8V40L18 24Z" fill="currentColor"/><rect x="8" y="8" width="5" height="32" fill="currentColor"/>',
    pause = '<rect x="13" y="11" width="8" height="26" fill="currentColor"/><rect x="27" y="11" width="8" height="26" fill="currentColor"/>',
    infinite = '<g transform="translate(-2 -2)"><path d="M16 34H10V14H34V30" fill="none" stroke="currentColor" stroke-width="3.6"/><path d="M26 28H42L34 38Z" fill="currentColor"/></g>',
}
local function PageArrow(texture, name, on, T)
    local w, h = GetTextureDimensions(texture)
    local glyph = kArrows[name] or (name == 'forward' and kArrows.back) or (name == 'fforward' and kArrows.rewind)
    if not glyph or not w or not h or w < 1 or h < 1 then
        return nil
    end
    local size = math.min(w, h)
    local flip = (name == 'forward' or name == 'fforward') and 'translate(48 0) scale(-1 1)' or ''
    return '<g transform="translate(' .. (w - size) / 2 .. ' ' .. (h - size) / 2 .. ') scale(' .. size / 48 ..
        ')" color="#' .. (on and T.glow or T.dim) .. '" opacity="' .. (on and '1' or '.5') ..
        '"><g transform="' .. flip .. '"><g filter="blur(3)" opacity=".75">' .. glyph .. '</g>' .. glyph ..
        '</g></g>'
end

--- Whether `texture` is a picture of the map's pings: a ring, an arrow at the screen's edge or a marker's pin. Those keep
--- the game's own pictures with Updated map pings off (Options > Interface).
function IsPing(texture)
    local lower = string.lower(texture)
    return string.find(lower, '/game/marker/ring_') ~= nil or string.find(lower, '/game/ping_edge/') ~= nil or
        string.find(lower, '/game/ping_marker/') ~= nil
end

--- The drawing for a ping texture (or a unit view stat icon): SVG on the texture's own square, from `T` (the faction's
--- palette); or nil when `texture` is none of those.
function Drawing(texture, T)
    local lower = string.lower(texture)
    local _, _, stat = string.find(lower, '/game/unit_view_icons/(%a+)%.dds$')
    if stat and kUnitIcons[stat] then
        return UnitIcon(texture, stat)
    end
    -- a veteran mark (FAF's /game/veteran-logo_bmp/<faction>-veteran_bmp.dds): the design's chevron in that faction's light
    local _, _, vet = string.find(lower, '/game/veteran%-logo_bmp/(%a+)%-veteran_bmp%.dds$')
    if vet then
        return VetChevron(texture, import('/scfa/modules/lua/ui/remaster/vector.lua').Palette(vet))
    end
    local _, _, side, bstate = string.find(lower, '/game/construct%-sm_btn/(%a+)_btn_(%a+)%.dds$')
    if side == 'left' or side == 'mid' or side == 'right' then
        return PageButton(texture, bstate, T)
    end
    local _, _, arrow, lit = string.find(lower, '/game/construct%-sm_btn/(%a+)_(%a+)%.dds$')
    if arrow and (kArrows[arrow] or arrow == 'forward' or arrow == 'fforward') then
        return PageArrow(texture, arrow, lit == 'on', T)
    end
    local _, _, ring = string.find(lower, '/game/marker/ring_(%a+)%d*')
    if ring then
        return kColors[ring] and Ring(ring) or nil
    end
    local _, _, color, side, state = string.find(lower, '/game/ping_edge/ping_edge_(%a+)_(%a+)_(%a+)%.dds$')
    if color and kColors[color] and kTurns[side] then
        return Edge(color, kTurns[side], state)
    end
    local _, _, glow = string.find(lower, '/game/ping_edge/ping_edge_(%a+)_glow%.dds$')
    if glow and kColors[glow] then
        return Glow(glow)
    end
    if string.find(lower, '/game/ping_marker/ping_marker%-0%d%.dds$') then
        return Pin(T)
    end
    local _, _, edge = string.find(lower, '/game/pause%-indicator/(%a+)%.dds$')
    if edge and kPauseEdges[edge] then
        return PauseEdge(edge, T)
    end
    return nil
end
