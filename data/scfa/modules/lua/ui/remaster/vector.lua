-- The frames of Remastered UI look (Options > Interface) as vector drawings: each frame is written as SVG from the
-- design's parts (box, notched, tube, glass, wash, bracket, hbtn) at
-- the size of the control it frames, and the engine draws it at that pixel size (ScfaUi_Svg), so it is sharp at any
-- size and UI scale and nothing of a neighbour comes with it. frame.lua uses this when the engine has ScfaUi_Svg.

local GlassLevel = import('/scfa/modules/lua/ui/remaster/glasslevel.lua')

local Palettes = {
    uef = { core = 'f2fdff', glow = '8ed3de', dim = '6a98a2', tint = '0a161b', tint2 = '05090c', soft = '8fb4bc',
        text = 'cfe6ea', arrow = 'c9f6ff' },
    cybran = { core = 'ffb9ac', glow = 'ff2a1c', dim = 'a8382e', tint = '180909', tint2 = '0b0404', soft = 'c08c86',
        text = 'f0d6d2', arrow = 'ffb238' },
    aeon = { core = 'f0ffd0', glow = '86e62a', dim = '6f9c46', tint = '0b170b', tint2 = '050a05', soft = '9bb98a',
        text = 'dcecd2', arrow = 'c4ff4a' },
    seraphim = { core = 'fff8da', glow = 'eebf3a', dim = 'a88f4a', tint = '17130b', tint2 = '0a0804', soft = 'bcae83',
        text = 'efe6cc', arrow = 'ffcb45' },
}

local function N(v)
    return string.format('%.2f', v)
end

local uid = 0
local function Id(prefix)
    uid = uid + 1
    return prefix .. uid
end

-- A panel outline with cut corners of `c`, or of c[1] to c[4] (top left, top right, bottom right, bottom left).
local function Box(x, y, w, h, c)
    local a, b, d, e = c, c, c, c
    if type(c) == 'table' then
        a, b, d, e = c[1], c[2], c[3], c[4]
    end
    return 'M' .. N(x + a) .. ' ' .. N(y) .. 'L' .. N(x + w - b) .. ' ' .. N(y) .. 'L' .. N(x + w) .. ' ' .. N(y + b) ..
        'L' .. N(x + w) .. ' ' .. N(y + h - d) .. 'L' .. N(x + w - d) .. ' ' .. N(y + h) .. 'L' .. N(x + e) .. ' ' ..
        N(y + h) .. 'L' .. N(x) .. ' ' .. N(y + h - e) .. 'L' .. N(x) .. ' ' .. N(y + a) .. 'Z'
end

-- A window's outline: cut corners and a notch in the middle of the top and bottom edges.
local function Notched(X, Y, W, H, c, nt, dp)
    local m = X + W / 2
    return 'M' .. N(X + c) .. ' ' .. N(Y) .. 'H' .. N(m - nt - dp * 1.7) .. 'L' .. N(m - nt) .. ' ' .. N(Y + dp) ..
        'H' .. N(m + nt) .. 'L' .. N(m + nt + dp * 1.7) .. ' ' .. N(Y) .. 'H' .. N(X + W - c) .. 'L' .. N(X + W) .. ' ' ..
        N(Y + c) .. 'V' .. N(Y + H - c) .. 'L' .. N(X + W - c) .. ' ' .. N(Y + H) .. 'H' .. N(m + nt + dp * 1.7) ..
        'L' .. N(m + nt) .. ' ' .. N(Y + H - dp) .. 'H' .. N(m - nt) .. 'L' .. N(m - nt - dp * 1.7) .. ' ' .. N(Y + H) ..
        'H' .. N(X + c) .. 'L' .. N(X) .. ' ' .. N(Y + H - c) .. 'V' .. N(Y + c) .. 'Z'
end

-- The light tube: a hot core in its own halo.
local function Tube(T, d, w, k)
    return '<g fill="none" stroke-linejoin="round" stroke-linecap="round">' ..
        '<path d="' .. d .. '" stroke="#' .. T.glow .. '" stroke-width="' .. N(w + 6) .. '" opacity="' .. N(0.34 * k) ..
        '" filter="blur(3.4)"/>' ..
        '<path d="' .. d .. '" stroke="#' .. T.glow .. '" stroke-width="' .. N(w + 1.8) .. '" opacity="' .. N(0.55 * k) .. '"/>' ..
        '<path d="' .. d .. '" stroke="#' .. T.core .. '" stroke-width="' .. N(w) .. '" opacity="' .. N(0.65 + 0.35 * k) ..
        '"/></g>'
end

-- How solid the player has the glass of what is being drawn (glasslevel.lua): set by Draw, Paint and ShapesOf. A
-- drawing that asks for glass sets `glassDrawn`, so its owner knows to draw it again when the level changes.
local level, glassDrawn = 70, false

-- What makes glass more solid than the design's: dark under it, so both together have the level's opacity.
local function Backing(d)
    local more = GlassLevel.Scaled(0, level)
    return more > 0 and '<path d="' .. d .. '" fill="#05090b" opacity="' .. string.format('%.3f', more) .. '"/>' or ''
end

-- A dark coat over a panel's glass, part of it: `a` as in the design, less when the player has clearer glass.
local function Coat(d, a, color)
    glassDrawn = true
    return '<path d="' .. d .. '" fill="#' .. (color or '05090b') .. '" opacity="' .. N(GlassLevel.Under(a, level)) .. '"/>'
end

-- Smoked glass inside `d`, with its shadow under it. The design lays it on a blurred copy of the world, which the
-- game does not draw, so the frames that use it add a darker fill of their own.
local function Glass(d, a, shadow, soft)
    local id = Id('g')
    local under = ''
    glassDrawn = true
    shadow = GlassLevel.Under(shadow or 0.55, level)
    if shadow > 0 then
        under = '<path d="' .. d .. '" fill="#000" opacity="' .. N(shadow) .. '" filter="blur(7)"/>'
    end
    local edge = GlassLevel.Under(soft and 0.1 or 0.28, level)
    return under ..
        '<clipPath id="' .. id .. '"><path d="' .. d .. '"/></clipPath><g clip-path="url(#' .. id .. ')">' ..
        Backing(d) .. '<path d="' .. d .. '" fill="url(#glass)" opacity="' .. N(GlassLevel.Under(a or 1, level)) .. '"/>' ..
        '<path d="' .. d .. '" fill="url(#scan)" opacity="' .. N(GlassLevel.Under(0.5, level)) .. '"/>' ..
        '<path d="' .. d .. '" fill="none" stroke="#000" stroke-width="9" opacity="' .. N(edge) .. '"/></g>'
end

-- Light washing in from the edge of `d`, kept inside it.
local function Wash(T, d, w, o)
    local id = Id('w')
    return '<clipPath id="' .. id .. '"><path d="' .. d .. '"/></clipPath><g clip-path="url(#' .. id .. ')">' ..
        '<path d="' .. d .. '" fill="none" stroke="#' .. T.glow .. '" stroke-width="' .. N(w) .. '" opacity="' .. N(o) ..
        '" filter="blur(9)"/></g>'
end

-- The doubled bracket beside a panel's end, `side` 1 to the right, -1 to the left.
local function Bracket(T, x, y, h, side, c)
    local d = 'M' .. N(x) .. ' ' .. N(y) .. 'L' .. N(x + side * c) .. ' ' .. N(y + c) .. 'V' .. N(y + h - c) .. 'L' ..
        N(x) .. ' ' .. N(y + h)
    return Tube(T, d, 2.6, 1)
end

-- The game menu's glass button: a notched light ring fed from the metal at its ends. `over` lights it up; `o.c` and
-- `o.inset` change its corner and inner box, `o.flat` gives it the options window's dark face instead of glass.
local function HButton(T, x, y, w, h, rimColor, over, o)
    o = o or {}
    local c, nt, p = o.c or 10, math.min(84, w * 0.22), o.inset or 9
    local d = Notched(x, y, w, h, c, nt, 4)
    local q = Box(x + p * 1.8, y + p, w - p * 3.6, h - p * 2, 6)
    local rim = rimColor or T.glow
    local L = T
    if rimColor then
        L = { glow = rimColor, core = 'ffd9d3' }
    end
    local feed = 'M' .. N(x + c) .. ' ' .. N(y) .. 'L' .. N(x) .. ' ' .. N(y + c) .. 'V' .. N(y + h - c) .. 'L' ..
        N(x + c) .. ' ' .. N(y + h) .. 'M' .. N(x + w - c) .. ' ' .. N(y) .. 'L' .. N(x + w) .. ' ' .. N(y + c) .. 'V' ..
        N(y + h - c) .. 'L' .. N(x + w - c) .. ' ' .. N(y + h)
    local face = o.flat and ('<path d="' .. d .. '" fill="#050a0c" opacity=".5"/>') or Glass(d, 0.55, 0.3, true)
    local s = face ..
        '<path d="' .. d .. '" fill="#' .. rim .. '" opacity="' .. (over and '.42' or '.13') .. '"/>' ..
        Wash(L, d, 14, L.glow == Palettes.uef.glow and 0.5 or 0.34) .. Tube(L, d, 1.2, 0.7) .. Tube(L, feed, 2.4, 1) ..
        '<path d="' .. q .. '" fill="#05090b" fill-opacity="' .. (o.flat and '.84' or '.3') .. '" stroke="#' .. rim ..
        '" stroke-opacity=".5"/>'
    if over then
        s = s .. '<path d="' .. q .. '" fill="#' .. rim .. '" opacity=".2"/>'
    end
    return s
end

-- A lit joint: a core dot in its glow.
local function Node(T, x, y, r)
    return '<circle cx="' .. N(x) .. '" cy="' .. N(y) .. '" r="' .. N(r * 3) .. '" fill="#' .. T.glow ..
        '" opacity=".5" filter="blur(3.4)"/><circle cx="' .. N(x) .. '" cy="' .. N(y) .. '" r="' .. N(r) .. '" fill="#' ..
        T.core .. '"/>'
end

-- A hairline in the dim light.
local function Hair(T, x1, y1, x2, y2, o)
    return '<path d="M' .. N(x1) .. ' ' .. N(y1) .. 'L' .. N(x2) .. ' ' .. N(y2) .. '" stroke="#' .. T.dim ..
        '" stroke-width="1" opacity="' .. N(o or 0.7) .. '"/>'
end

-- `inside` drawn only within `d`.
local function Clip(d, inside)
    local id = Id('c')
    return '<clipPath id="' .. id .. '"><path d="' .. d .. '"/></clipPath><g clip-path="url(#' .. id .. ')">' .. inside ..
        '</g>'
end

local function Rect(x, y, w, h, fill, o)
    return '<rect x="' .. N(x) .. '" y="' .. N(y) .. '" width="' .. N(w) .. '" height="' .. N(h) .. '" fill="' .. fill ..
        '" opacity="' .. N(o) .. '"/>'
end

-- A panel's edge at the screen side (kit.js clamp()): its own light tube beside the screen's edge `edge`, from `y`
-- for `h`; `side` 1 at the left edge, -1 at the right. The collapse button over it is the game's.
local function Clamp(T, edge, y, h, side)
    local function X(v) return N(edge + side * v) end
    return Tube(T, 'M' .. X(25) .. ' ' .. N(y + 1) .. 'L' .. X(17) .. ' ' .. N(y + 9) .. 'V' .. N(y + h - 9) .. 'L' ..
        X(25) .. ' ' .. N(y + h - 1), 1.8, 0.9)
end

-- The battle panels (screens.js), each drawn over the rectangle X, Y, W, H the game's own plate covers. The offsets
-- are the design's distances from that plate at UI scale 1.25, where the design and the game's layout agree.

-- Economy (screens.js economy()): its plate at 20, 3, 402 x 87.
-- The rows' line 2 lower than the design's, on FAF's own (its texts are placed for that line).
local function Economy(T, X, Y, W, H)
    local d = Box(X + 2, Y + 6, W - 8, H - 13, 10)
    return Glass(d) .. Hair(T, X + 4, Y + 45, X + W - 8, Y + 45, 0.85) .. Hair(T, X + 276, Y + 13, X + 276, Y + 73, 0.35) ..
        Tube(T, d, 1.5, 1) .. Bracket(T, X + W - 14, Y + 5, H - 11, 1, 9)
end

-- The ping and filter panel (screens.js mfd()): its plate at 20, 96, 222 x 87.
local function Mfd(T, X, Y, W, H)
    local d = Box(X + 6, Y + 5, W - 14, H - 13, 9)
    return Glass(d) .. Tube(T, d, 1.5, 1) .. Hair(T, X + 8, Y + 42.5, X + W - 10, Y + 42.5, 0.85) ..
        '<path d="M' .. N(X + 10) .. ' ' .. N(Y + 59.5) .. 'H' .. N(X + W - 12) .. '" stroke="#' .. T.glow ..
        '" stroke-width="1.2" opacity=".5"/>' .. Bracket(T, X + W - 11, Y + 4, H - 11, 1, 9)
end

-- The menu, diplomacy and pause tabs (screens.js tabs()): their plate at 847, 0, 225 x 84.
local function Tabs(T, X, Y, W, H)
    local d = Box(X + 11, Y + 11, W - 23, H - 22, 26)
    return Glass(d, 0.95) .. Tube(T, d, 1.5, 0.9) .. Bracket(T, X + 4, Y + 20, H - 40, -1, 8) ..
        Bracket(T, X + W - 5, Y + 20, H - 40, 1, 8)
end

-- The score board (screens.js score()): its plate at 1493, 8, 400 x 216, taller with more players.
local function Score(T, X, Y, W, H)
    local d = Box(X + 1, Y + 2, W, H - 5, 10)
    return Glass(d) .. Clip(d, Rect(X + 1, Y + 2, W, 27, '#' .. T.glow, 0.12)) ..
        Hair(T, X + 3, Y + 29, X + W - 1, Y + 29, 0.7) .. Tube(T, d, 1.5, 1) .. Bracket(T, X - 3, Y + 1, H - 3, -1, 9)
end

-- The selected unit's panel (screens.js unitview()): its plate at 21, 788, 412 x 142.
local function Unit(T, X, Y, W, H)
    local d = Box(X + 1, Y + 8, W - 16, H - 18, 11)
    return Glass(d, 0.42, 0.28, true) .. Clip(d, Rect(X + 1, Y + 8, W - 16, 23, '#' .. T.glow, 0.07)) ..
        Tube(T, d, 1.5, 1) .. Bracket(T, X + W - 22, Y + 6, H - 13, 1, 9)
end

-- The orders panel (screens.js orders()): its plate at 21, 933, 487 x 147.
local function Orders(T, X, Y, W, H)
    local d = Box(X + 1, Y + 8, W - 21, H - 14, 12)
    return Glass(d) .. Tube(T, d, 1.5, 1) .. Bracket(T, X + W - 26, Y + 5, H - 8, 1, 12)
end

-- The construction panel (screens.js construction()): its plate pieces at 583, 903, 1311 x 172, wider on wider
-- screens; the raised tab at its left holds the tech buttons.
local function Build(T, X, Y, W, H)
    -- the build tab's plate rises 33 above the body for the tech tabs; the selection tab's (FAF's _s_ textures) doesn't
    local tabs = H >= 155
    local B = tabs and Y or Y - 33 -- where the plate's top would be with the tabs: the body's lines are measured from it
    local d
    if tabs then
        d = 'M' .. N(X + 16) .. ' ' .. N(Y + 4) .. 'H' .. N(X + 289) .. 'L' .. N(X + 301) .. ' ' .. N(Y + 16) .. 'V' ..
            N(Y + 38) .. 'H' .. N(X + W - 16) .. 'L' .. N(X + W - 4) .. ' ' .. N(Y + 50) .. 'V' .. N(Y + H - 13) .. 'L' ..
            N(X + W - 16) .. ' ' .. N(Y + H - 1) .. 'H' .. N(X + 5) .. 'V' .. N(Y + 15) .. 'Z'
    else
        d = 'M' .. N(X + 16) .. ' ' .. N(B + 38) .. 'H' .. N(X + W - 16) .. 'L' .. N(X + W - 4) .. ' ' .. N(B + 50) .. 'V' ..
            N(Y + H - 13) .. 'L' .. N(X + W - 16) .. ' ' .. N(Y + H - 1) .. 'H' .. N(X + 5) .. 'V' .. N(B + 49) .. 'Z'
    end
    -- lighter than the other plates, near FAF's own (its plate is black at 33 % fading to 6 %)
    return Glass(d, 0.6, 0.2) .. Clip(d, (tabs and Rect(X + 101, Y + 4, 200, 34, '#' .. T.glow, 0.15) or '') ..
            Rect(X + 5, B + 101, W - 9, Y + H - 1 - (B + 101), '#000', GlassLevel.Under(0.18, level))) ..
        Hair(T, X + 107, B + 100.5, X + W - 64, B + 100.5, 0.5) .. Tube(T, d, 1.5, 1) ..
        Bracket(T, X - 63, B + 35, 138, -1, 10)
end

-- FAF's small box (the unit's abilities, the ping list; screens.js unitview()'s second panel): light glass with a
-- bracket at each end; its plate at 432, 805, 166 x 93 beside the unit panel.
local function SmallBox(T, X, Y, W, H)
    local d = Box(X + 12, Y + 7, W - 24, H - 15, 10)
    return Glass(d, 0.42, 0.28, true) .. Tube(T, d, 1.5, 1) .. Bracket(T, X + W - 14, Y + 5, H - 11, 1, 9) ..
        Bracket(T, X + 14, Y + 5, H - 11, -1, 9)
end

-- A divider between the construction panel's groups: its plate 12 x 67.
local function Divider(T, X, Y, W, H)
    return '<path d="M' .. N(X + W / 2 + 1) .. ' ' .. N(Y + 11) .. 'V' .. N(Y + H - 8) .. '" stroke="#' .. T.glow ..
        '" stroke-width="2" opacity=".35"/>'
end

-- The minimap's frame (screens.js minimap()), over the window's border pieces at 10, 157, 283 x 262 and resized
-- with it: glass with the map cut out, a header band for the window's buttons, a second frame with lit corner marks,
-- side brackets, lit tubes with joints, a row of ticks and the resize handle.
local function Minimap(T, X, Y, W, H)
    local ox, oy, ow, oh = X, Y + 3, W - 1, H - 8
    local o = Box(ox, oy, ow, oh, { 4, 26, 26, 26 })
    local v = Box(X + 13, Y + 39, W - 28, H - 54, 9)
    local ring = Id('r')
    local s = '<clipPath id="' .. ring .. '"><path d="' .. o .. v .. '" clip-rule="evenodd"/></clipPath>' ..
        '<g clip-path="url(#' .. ring .. ')">' .. Glass(o, 0.92) .. '</g>' ..
        '<path d="' .. v .. '" fill="none" stroke="#000" stroke-width="4" opacity=".5"/>' .. Tube(T, v, 1.2, 0.6) ..
        Clip(o, Rect(ox, oy, ow, 27, '#' .. T.glow, 0.1) .. Rect(ox, oy, ow, 27, 'url(#scan)', 0.6)) ..
        Hair(T, ox + 4, oy + 27, ox + ow - 4, oy + 27, 0.7) ..
        Tube(T, o, 1.5, 0.9) .. Bracket(T, ox - 6, oy + 26, oh - 50, -1, 10) .. Bracket(T, ox + ow + 6, oy + 26, oh - 50, 1, 10)
    local y1, y2 = oy + oh * 0.3, oy + oh * 0.71
    local bx1, bx2, by = ox + 50, ox + ow - 50, oy + oh + 1
    s = s .. Tube(T, 'M' .. N(ox) .. ' ' .. N(y1) .. 'V' .. N(y2), 2.2, 1) ..
        Tube(T, 'M' .. N(ox + ow) .. ' ' .. N(y1) .. 'V' .. N(y2), 2.2, 1) ..
        Tube(T, 'M' .. N(bx1) .. ' ' .. N(by) .. 'H' .. N(bx2), 2.2, 1)
    for _, p in { { ox, y1 }, { ox, y2 }, { ox + ow, y1 }, { ox + ow, y2 }, { bx1, by }, { bx2, by } } do
        s = s .. Node(T, p[1], p[2], 2.2)
    end
    local ticks = math.floor((ow - 60) / 12)
    for i = 0, ticks - 1 do
        local major = math.mod(i, 3) == 0
        s = s .. '<path d="M' .. N(ox + 32 + i * 12) .. ' ' .. N(oy + oh - 5) .. 'V' .. N(oy + oh - (major and 1 or 2.5)) ..
            '" stroke="#' .. T.glow .. '" opacity="' .. (major and '.6' or '.35') .. '"/>'
    end
    local fx, fy, fw, fh = X + 9, Y + 35, W - 20, H - 46
    s = s .. '<path d="' .. Box(fx, fy, fw, fh, 11) .. '" fill="none" stroke="#' .. T.dim .. '" opacity=".55"/>'
    for _, c in { { fx, fy, 1, 1 }, { fx + fw, fy, -1, 1 }, { fx, fy + fh, 1, -1 }, { fx + fw, fy + fh, -1, -1 } } do
        local x, y, a, b = c[1], c[2], c[3], c[4]
        s = s .. '<path d="M' .. N(x) .. ' ' .. N(y + b * 22) .. 'V' .. N(y + b * 11) .. 'L' .. N(x + a * 11) .. ' ' ..
            N(y) .. 'H' .. N(x + a * 22) .. '" fill="none" stroke="#' .. T.core .. '" stroke-width="1.6" opacity=".9"/>'
    end
    local R, B = X + W, Y + H
    return s .. Tube(T, 'M' .. N(R - 24.5) .. ' ' .. N(B - 6.5) .. 'L' .. N(R - 20.5) .. ' ' .. N(B - 2.5) .. 'L' ..
        N(R + 1.5) .. ' ' .. N(B - 24.5) .. 'L' .. N(R - 2.5) .. ' ' .. N(B - 28.5), 2.2, 1)
end

-- `brackets`: the light lines outside its left and right side, for a window with free space around it.
local function Window(T, X, Y, W, H, nt, brackets)
    local d = Notched(X, Y, W, H, 23, nt, 7)
    return '<path d="' .. d .. '" fill="#000" opacity="' .. N(GlassLevel.Under(0.6, level)) ..
        '" filter="blur(7)"/>' .. Glass(d, 0.82, 0) ..
        Wash(T, d, 30, T.glow == Palettes.uef.glow and 0.36 or 0.24) .. Tube(T, d, 1.5, 0.9) .. (brackets and
        Bracket(T, X - 7, Y + 30, H - 60, -1, 16) .. Bracket(T, X + W + 7, Y + 30, H - 60, 1, 16) or '')
end

local function Cyl(id, vertical)
    local stops = { { 0, '08090a' }, { 0.14, '1d2022' }, { 0.3, '5d656a' }, { 0.38, '7f898e' }, { 0.5, '3b4145' },
        { 0.78, '15181a' }, { 0.94, '26292c' }, { 1, '050606' } }
    local s = '<linearGradient id="' .. id .. '"' .. (vertical and ' x2="0" y2="1"' or '') .. '>'
    for _, stop in stops do
        s = s .. '<stop offset="' .. stop[1] .. '" stop-color="#' .. stop[2] .. '"/>'
    end
    return s .. '</linearGradient>'
end

local function Defs(T)
    return '<defs><linearGradient id="glass" x2="0" y2="1"><stop offset="0" stop-color="#' .. T.tint ..
        '" stop-opacity=".62"/><stop offset=".5" stop-color="#' .. T.tint2 .. '" stop-opacity=".74"/><stop offset="1" ' ..
        'stop-color="#' .. T.tint .. '" stop-opacity=".8"/></linearGradient>' ..
        '<pattern id="scan" width="4" height="3" patternUnits="userSpaceOnUse"><rect width="4" height="1" fill="#fff" ' ..
        'opacity=".035"/></pattern>' .. Cyl('kx') .. Cyl('ky', true) ..
        '<linearGradient id="ktab" x2="0" y2="1"><stop offset="0" stop-color="#' .. T.glow .. '" stop-opacity="0"/>' ..
        '<stop offset="1" stop-color="#' .. T.glow .. '" stop-opacity=".22"/></linearGradient></defs>'
end

-- Each frame: its padding (design pixels around the control for glow and shadow) and its drawing of the control's
-- rectangle X, Y, W, H.
local Kinds = {
    tl = { pad = 24, draw = function(T, X, Y, W, H)
        local d = Box(X, Y, W, H, 14)
        local ends = 'M' .. N(X + 14) .. ' ' .. N(Y) .. 'L' .. N(X) .. ' ' .. N(Y + 14) .. 'V' .. N(Y + H - 14) .. 'L' ..
            N(X + 14) .. ' ' .. N(Y + H) .. 'M' .. N(X + W - 14) .. ' ' .. N(Y) .. 'L' .. N(X + W) .. ' ' .. N(Y + 14) ..
            'V' .. N(Y + H - 14) .. 'L' .. N(X + W - 14) .. ' ' .. N(Y + H)
        return Glass(d, 1, 0.5) .. Coat(d, 0.38) .. Wash(T, d, 18, 0.2) ..
            Tube(T, d, 1.4, 0.85) .. Tube(T, ends, 2.6, 1)
    end },
    card = { pad = 24, draw = function(T, X, Y, W, H)
        local d = Box(X, Y, W, H, 9)
        return Glass(d, 1, 0.7) .. Coat(d, 0.55) .. Tube(T, d, 1.3, 0.9)
    end },
    btn_off = { pad = 2, draw = function(T, X, Y, W, H)
        return '<path d="' .. Box(X, Y, W, H, 5) .. '" fill="#04080a" fill-opacity=".6" stroke="#' .. T.dim ..
            '" stroke-opacity=".6"/>'
    end },
    btn_over = { pad = 2, draw = function(T, X, Y, W, H)
        return '<path d="' .. Box(X, Y, W, H, 5) .. '" fill="#04080a" fill-opacity=".6" stroke="#fff" stroke-opacity=".85"/>'
    end },
    btn_on = { pad = 2, draw = function(T, X, Y, W, H)
        return '<path d="' .. Box(X, Y, W, H, 5) .. '" fill="#' .. T.glow .. '" fill-opacity=".3" stroke="#' .. T.core ..
            '" stroke-opacity=".9"/>'
    end },
    chip_off = { pad = 2, draw = function(T, X, Y, W, H)
        return '<path d="' .. Box(X, Y, W, H, 5) .. '" fill="#04080a" fill-opacity=".5" stroke="#' .. T.dim ..
            '" stroke-opacity=".5"/>'
    end },
    chip_on = { pad = 2, draw = function(T, X, Y, W, H)
        return '<path d="' .. Box(X, Y, W, H, 5) .. '" fill="#' .. T.glow .. '" fill-opacity=".2" stroke="#' .. T.glow ..
            '" stroke-opacity=".9"/>'
    end },
    -- a map marker's name plate (social.js pings())
    marker = { pad = 2, draw = function(T, X, Y, W, H)
        return '<path d="' .. Box(X, Y, W, H, 7.5) .. '" fill="#05090b" fill-opacity=".82" stroke="#' .. T.glow ..
            '" stroke-width="1.7"/>'
    end },
    groove = { pad = 1, draw = function(T, X, Y, W, H)
        return '<rect x="' .. N(X) .. '" y="' .. N(Y) .. '" width="' .. N(W) .. '" height="' .. N(H) ..
            '" fill="url(#ky)" stroke="#020303"/><rect x="' .. N(X + 6) .. '" y="' .. N(Y + H / 2 - 1.8) .. '" width="' ..
            N(W - 12) .. '" height="3.6" fill="#020405"/>'
    end },
    knob = { pad = 2, draw = function(T, X, Y, W, H)
        local x, sy = X + W / 2, H / 24
        local function P(dx, dy) return N(x + dx) .. ' ' .. N(Y + dy * sy) end
        return '<path d="M' .. P(-6, 3) .. 'L' .. P(-3.5, 0) .. 'H' .. N(x + 3.5) .. 'L' .. P(6, 3) .. 'V' .. N(Y + 21 * sy) ..
            'L' .. P(3.5, 24) .. 'H' .. N(x - 3.5) .. 'L' .. P(-6, 21) .. 'Z" fill="url(#kx)" stroke="#020303"/><rect x="' ..
            N(x - 1.5) .. '" y="' .. N(Y + 5 * sy) .. '" width="3" height="' .. N(14 * sy) .. '" fill="#' .. T.core .. '"/>'
    end },
    hbtn = { pad = 16, draw = function(T, X, Y, W, H) return HButton(T, X, Y, W, H) end },
    hbtn_over = { pad = 16, draw = function(T, X, Y, W, H) return HButton(T, X, Y, W, H, nil, true) end },
    hbtn_red = { pad = 16, draw = function(T, X, Y, W, H) return HButton(T, X, Y, W, H, 'ff5a4a') end },
    hbtn_red_over = { pad = 16, draw = function(T, X, Y, W, H) return HButton(T, X, Y, W, H, 'ff5a4a', true) end },
    menuwin = { pad = 30, draw = function(T, X, Y, W, H)
        local d = Notched(X, Y, W, H, 18, 110, 6)
        return Glass(d, 1, 0.5) .. Coat(d, 0.3) .. Wash(T, d, 34, 0.2) ..
            Tube(T, d, 1.2, 0.7) .. Bracket(T, X - 7, Y + 28, H - 56, -1, 13) .. Bracket(T, X + W + 7, Y + 28, H - 56, 1, 13)
    end },
    c_economy = { pad = { 8, 14, 22, 20 }, draw = Economy },
    c_mfd = { pad = { 8, 14, 22, 20 }, draw = Mfd },
    c_tabs = { pad = { 16, 14, 16, 20 }, draw = Tabs },
    c_score = { pad = { 22, 14, 8, 20 }, draw = Score },
    c_unit = { pad = { 8, 14, 22, 20 }, draw = Unit },
    c_orders = { pad = { 8, 14, 22, 20 }, draw = Orders },
    c_build = { pad = { 80, 14, 10, 14 }, draw = Build },
    c_divider = { pad = 6, draw = Divider },
    c_box = { pad = 14, draw = SmallBox },
    c_minimap = { pad = { 20, 10, 20, 16 }, draw = Minimap },
    c_clamp_l = { pad = { 4, 10, 4, 10 }, draw = function(T, X, Y, W, H) return Clamp(T, X, Y - 0.5, H - 2.5, 1) end },
    c_clamp_u = { pad = { 4, 10, 4, 10 }, draw = function(T, X, Y, W, H) return Clamp(T, X, Y + 5, H - 8, 1) end },
    c_clamp_r = { pad = { 4, 10, 4, 10 }, draw = function(T, X, Y, W, H) return Clamp(T, X + W, Y + 5, H - 8, -1) end },
    holo = { pad = 30, draw = function(T, X, Y, W, H)
        local nt = math.min(260, W * 0.22) -- the notch grows with the window (190 at the design's 864)
        return Window(T, X, Y, W, H, nt, true) .. Coat(Notched(X, Y, W, H, 23, nt, 7), 0.3)
    end },
    -- the same window filling the screen (the launcher, a lobby): no brackets, which would need a margin around it
    holo_full = { pad = 30, draw = function(T, X, Y, W, H)
        local nt = math.min(260, W * 0.22)
        return Window(T, X, Y, W, H, nt) .. Coat(Notched(X, Y, W, H, 23, nt, 7), 0.3)
    end },
}

-- The launcher's window (OpenHoloShapes): without shapes it is the window that fills the screen.
Kinds.holo_open = Kinds.holo_full

-- The glass of a notched window (Notched): its body below and above the notches, and the strips beside them.
local function NotchedGlass(W, H, c, nt, dp)
    local m = W / 2
    local a, b = m - nt - dp * 1.7, m + nt + dp * 1.7
    return { { 0, dp, W, H - 2 * dp, c - dp }, { c, 0, a - c, dp, 0 }, { b, 0, W - c - b, dp, 0 },
        { c, H - dp, a - c, dp, 0 }, { b, H - dp, W - c - b, dp, 0 } }
end

local function HoloGlass(W, H)
    return NotchedGlass(W, H, 23, math.min(260, W * 0.22), 7)
end

-- Where each frame's glass is, in design pixels of the control's rectangle (0, 0, W, H): x, y, w, h and the cut of
-- each corner (one number, or top left, top right, bottom right, bottom left). The engine blurs the world there.
local GlassShapes = {
    tl = function(W, H) return { { 0, 0, W, H, 14 } } end,
    card = function(W, H) return { { 0, 0, W, H, 9 } } end,
    menuwin = function(W, H) return NotchedGlass(W, H, 18, 110, 6) end,
    holo = HoloGlass,
    holo_full = HoloGlass,
    holo_open = HoloGlass,
    c_economy = function(W, H) return { { 2, 6, W - 8, H - 13, 10 } } end,
    c_mfd = function(W, H) return { { 6, 5, W - 14, H - 13, 9 } } end,
    c_tabs = function(W, H) return { { 11, 11, W - 23, H - 22, 26 } } end,
    c_score = function(W, H) return { { 1, 2, W, H - 5, 10 } } end,
    c_unit = function(W, H) return { { 1, 8, W - 16, H - 18, 11 } } end,
    c_orders = function(W, H) return { { 1, 8, W - 21, H - 14, 12 } } end,
    c_box = function(W, H) return { { 12, 7, W - 24, H - 15, 10 } } end,
    -- the ring round the map (Minimap's o less v): the map itself is drawn before the blur and stays sharp
    c_minimap = function(W, H)
        return { { 0, 3, W - 1, 36, { 4, 26, 0, 0 } }, { 0, 39, 13, H - 44, { 0, 0, 0, 26 } },
            { W - 15, 39, 14, H - 44, { 0, 0, 26, 0 } }, { 13, H - 15, W - 28, 10, { 0, 0, 12, 12 } } }
    end,
    c_build = function(W, H)
        if H >= 155 then -- with the raised tab for the tech buttons (Build)
            return { { 5, 4, 296, 34, { 11, 12, 0, 0 } }, { 5, 38, W - 9, H - 39, { 0, 12, 12, 0 } } }
        end
        return { { 5, 5, W - 9, H - 6, { 11, 12, 12, 0 } } }
    end,
}

--- The glass of frame `name` around a control W x H design pixels: a list of { x, y, w, h, cut }, or nil.
function GlassOf(name, W, H)
    local shapes = GlassShapes[name]
    if GlassLevel.OfFrame(name) <= 0 then
        return nil -- clear glass has nothing to blur
    end
    return shapes and shapes(W, H) or nil
end

function Palette(skin)
    return Palettes[skin] or Palettes.uef
end

--- Whether `name` is a frame drawn here, and the engine can draw it.
function Has(name)
    return Kinds[name] ~= nil and rawget(_G, 'ScfaUi_Svg') ~= nil
end

--- Design pixels of padding around a control for frame `name`: left, top, right, bottom.
function Pad(name)
    local pad = Kinds[name] and Kinds[name].pad or 0
    if type(pad) == 'table' then
        return pad[1], pad[2], pad[3], pad[4]
    end
    return pad, pad, pad, pad
end

--- The texture path of frame `name` for faction `skin`, `width` x `height` pixels including its padding, `px` screen
--- pixels to a design pixel; or nil and why.
function Draw(name, skin, width, height, px)
    local kind = Kinds[name]
    local svg = rawget(_G, 'ScfaUi_Svg')
    if not kind or not svg or width < 1 or height < 1 then
        return nil, 'no such frame or no drawing'
    end
    local T = Palette(skin)
    local vw, vh = width / px, height / px
    local l, t, r, b = Pad(name)
    uid = 0
    level = GlassLevel.OfFrame(name)
    -- The engine takes a UI picture's outer pixel as its border and draws only what is inside it: the picture is
    -- drawn one pixel larger on each side, so the drawing lands on the screen pixel for pixel.
    local function F(v) return string.format('%.4f', v) end
    local doc = '<svg xmlns="http://www.w3.org/2000/svg" width="' .. (width + 2) .. '" height="' .. (height + 2) ..
        '" viewBox="' .. F(-1 / px) .. ' ' .. F(-1 / px) .. ' ' .. F((width + 2) / px) .. ' ' .. F((height + 2) / px) ..
        '">' .. Defs(T) .. kind.draw(T, l, t, vw - l - r, vh - t - b) .. '</svg>'
    return svg(width + 2, height + 2, { doc })
end

-- A bolt head in the metal.
local function Bolt(x, y, r)
    r = r or 1.1
    return '<circle cx="' .. N(x) .. '" cy="' .. N(y) .. '" r="' .. N(r) .. '" fill="#040505"/><path d="M' .. N(x - r * 0.7) ..
        ' ' .. N(y + r * 0.7) .. 'A' .. N(r) .. ' ' .. N(r) .. ' 0 0 0 ' .. N(x + r * 0.9) .. ' ' .. N(y + r * 0.4) ..
        '" fill="none" stroke="#89949a" stroke-width="' .. N(r * 0.4) .. '"/>'
end

-- The lines beside a window's title (metal.js holoTitle): from `tw` out to `w` / 2 each side of `cx` at height `y`
-- (the title's middle), a tick where they start and a dotted end.
local function HoloTitle(T, cx, y, w, tw)
    local s = ''
    for _, k in { 1, -1 } do
        local function X(v) return N(cx + k * v) end
        s = s .. '<path d="M' .. X(tw) .. ' ' .. N(y) .. 'H' .. X(w / 2) .. '" stroke="#' .. T.glow .. '" opacity=".55"/>' ..
            '<path d="M' .. X(tw) .. ' ' .. N(y - 3) .. 'V' .. N(y + 3) .. '" stroke="#' .. T.core .. '" stroke-width="2"/>' ..
            '<path d="M' .. X(w / 2 - 60) .. ' ' .. N(y + 4) .. 'H' .. X(w / 2) .. '" stroke="#' .. T.glow ..
            '" stroke-width="3" stroke-dasharray="2 4" opacity=".5"/>'
    end
    return s
end

--- The design's signs that more than one panel draws (kit.js), SVG on a 48-unit square in the colour given to it.
Glyphs = {
    clock = '<circle cx="24" cy="24" r="19" fill="currentColor"/><path d="M24 12V24L32 28" fill="none" ' ..
        'stroke="#0b1114" stroke-width="3.6"/>',
    tank = '<g transform="translate(-.3 -2.3)"><path d="M12.5 24.5L16 16.5H27L29.5 19H46.5V21.6H31L32.5 24.5Z" ' ..
        'fill="currentColor"/><path fill-rule="evenodd" d="M4.5 26.3H41L43.5 29.5L39.5 36H8L2 30.5ZM10 30.2V32.4H37V30.2Z" ' ..
        'fill="currentColor"/></g>',
}

--- The design's parts, for pictures drawn elsewhere (the game's options window, optionsglass.lua).
Parts = { N = N, Box = Box, Notched = Notched, Tube = Tube, Glass = Glass, Coat = Coat, Wash = Wash, Bracket = Bracket,
    HButton = HButton, Node = Node, Hair = Hair, Clip = Clip, Rect = Rect, Bolt = Bolt, Window = Window,
    HoloTitle = HoloTitle }

--- `body` (SVG in design pixels, 0 0 at the picture's top left) drawn for faction `skin` as a picture `width` x `height`
--- pixels with `px` screen pixels to a design pixel; or nil and why. Drawn one pixel larger on each side, as Draw.
--- `layoutWidth`, `layoutHeight`: the size the game lays the picture out at (a texture's own), when it does.
--- `body` can be a function that makes it: it is drawn with the windows' glass level then. The second result is true
--- when the drawing has glass in it.
function Paint(skin, width, height, px, body, layoutWidth, layoutHeight)
    local svg = rawget(_G, 'ScfaUi_Svg')
    if not svg or width < 1 or height < 1 then
        return nil, 'no drawing'
    end
    local function F(v) return string.format('%.4f', v) end
    if type(body) == 'function' then
        uid = 0
        level, glassDrawn = GlassLevel.Level('windows'), false
        body = body()
    end
    local glass = glassDrawn
    glassDrawn = false
    local doc = '<svg xmlns="http://www.w3.org/2000/svg" width="' .. (width + 2) .. '" height="' .. (height + 2) ..
        '" viewBox="' .. F(-1 / px) .. ' ' .. F(-1 / px) .. ' ' .. F((width + 2) / px) .. ' ' .. F((height + 2) / px) ..
        '">' .. Defs(Palette(skin)) .. body .. '</svg>'
    if layoutWidth and layoutHeight then
        return svg(width + 2, height + 2, { doc }, layoutWidth, layoutHeight), glass
    end
    return svg(width + 2, height + 2, { doc }), glass
end

-- The same frames as GPU vector shapes (Bitmap:SetShapes, where ScfaUi_ShapesActive says the renderer draws them):
-- each panel is one shape whose layers are the design's glass, wash and light tube, so a frame is a few instances
-- in the interface's one draw, follows its control as it moves or resizes, and needs no picture. Lengths are design
-- pixels; boxes are placed by their distances from the padded cell's edges, line points by their distance from a
-- control edge (each point's own anchor), so nothing needs drawing again when the control changes size.

local function A(hex, alpha)
    return string.format('%02x', math.max(0, math.min(255, math.floor(alpha * 255 + 0.5)))) .. hex
end

-- One builder per frame: l, t, r, b are the frame's padding; W, H the control's size, both design pixels.
local function Builder(T, l, t, r, b, W, H)
    local S = {}
    -- the insets of Box(X + x, Y + y, W - w, H - h) in the cell's coordinates
    function S.In(x, y, w, h)
        return { l = l + x, t = t + y, r = r + (w - x), b = b + (h - y) }
    end
    -- a box x, y from the control's top left, `h` tall, reaching to `w` from its right edge
    function S.Top(x, y, w, h)
        return { l = l + x, t = t + y, r = r + w, h = h }
    end
    local function On(ins, fields)
        for k, v in ins do fields[k] = v end
        return fields
    end
    -- Glass(d, a, shadow, soft), Wash and Tube on one outline as one shape: they stack in the design's order
    function S.Panel(ins, cut, o)
        o = o or {}
        local a = o.glass or 1
        local layer = On(ins, { cut = cut, notch = o.notch })
        if a > 0 then
            local function Fill(alpha) return GlassLevel.Scaled(alpha * a, level) end
            layer.fill = { A(T.tint, Fill(0.62)), A(T.tint2, Fill(0.74)), A(T.tint, Fill(0.8)) }
            layer.scan = A('ffffff', GlassLevel.Under(0.0175 * a, level))
            layer.scanPeriod = 3
            if o.rim ~= false then
                layer.edge = 9
                layer.edgeColor = A('000000', GlassLevel.Under(o.soft and 0.1 or 0.28, level))
            end
        end
        local shadow = o.shadow
        if shadow == nil then shadow = 0.55 end
        shadow = GlassLevel.Under(shadow, level)
        if shadow > 0 then
            layer.shadow = 7
            layer.shadowAlpha = shadow
        end
        if o.wash then
            layer.wash = o.wash
            layer.washColor = A(T.glow, 1)
            layer.washAlpha = o.washAlpha
        end
        if o.tube then
            layer.line = o.tube
            layer.core = A(T.core, 1)
            layer.glow = A(T.glow, 1)
            layer.intensity = o.k or 1
        end
        return layer
    end
    -- a flat fill on an outline: a coat over a panel's glass, or a band inside it
    function S.Fill(ins, cut, color, alpha, notch)
        return On(ins, { cut = cut, notch = notch, fill = A(color, alpha) })
    end
    -- a dark coat over the glass, part of it (Coat)
    function S.Coat(ins, cut, color, alpha, notch)
        return S.Fill(ins, cut, color, GlassLevel.Under(alpha, level), notch)
    end
    -- a plain box with a one-pixel outline (the design's small buttons and chips)
    function S.Plain(cut, fill, fillAlpha, line, lineAlpha)
        return On(S.In(0, 0, 0, 0), { cut = cut, fill = A(fill, fillAlpha), line = 1, core = A(line, lineAlpha) })
    end
    -- the bracket beside a panel's end: x from the control's left edge, or its right one with `fromRight` (positive
    -- outwards), from y below the control's top to yb above its bottom; `side` 1 bends it right, -1 left
    function S.Bracket(fromRight, x, y, yb, side, c, w, k)
        local ax = fromRight and 1 or 0
        local x0 = fromRight and (x - r) or (x + l)
        return { kind = 'line', points = { { x0, y + t, ax, 0 }, { x0 + side * c, y + t + c, ax, 0 },
            { x0 + side * c, -(yb + b) - c, ax, 1 }, { x0, -(yb + b), ax, 1 } },
            line = w or 2.6, core = A(T.core, 1), glow = A(T.glow, 1), intensity = k or 1 }
    end
    -- a hairline from x1 right of the left edge to x2 left of the right edge, y below the top
    function S.Hair(x1, x2, y, o, color, width)
        return { kind = 'line', points = { { x1 + l, y + t, 0, 0 }, { -(x2 + r), y + t, 1, 0 } }, line = width or 1,
            core = A(color or T.dim, o or 0.7) }
    end
    -- a vertical hairline x right of the left edge, from y1 to y2 below the top
    function S.VLine(x, y1, y2, o, color, width)
        return { kind = 'line', points = { { x + l, y1 + t }, { x + l, y2 + t } }, line = width or 1,
            core = A(color or T.dim, o or 0.7) }
    end
    -- a line point: x right of the control's left edge (or left of its right one with `right`), y below its top (or
    -- above its bottom with `bottom`); it stays that far from that edge however the control is sized
    function S.P(x, y, right, bottom)
        return { right and -(x + r) or x + l, bottom and -(y + b) or y + t, right and 1 or 0, bottom and 1 or 0 }
    end
    -- a point y0 + k * height below the control's top: it keeps its place in proportion as the control grows
    function S.PH(x, right, y0, k)
        return { right and -(x + r) or x + l, t + y0 - k * (t + b), right and 1 or 0, k }
    end
    -- a light tube through up to four points
    function S.Tube(points, w, k)
        return { kind = 'line', points = points, line = w, core = A(T.core, 1), glow = A(T.glow, 1), intensity = k or 1 }
    end
    -- a lit joint on a tube: a dot of radius `rad`
    function S.Node(point, rad)
        return { kind = 'circle', points = { point[1], point[2], rad * 0.5 }, anchor = { point[3], point[4] },
            line = rad, core = A(T.core, 1), glow = A(T.glow, 1), intensity = 1 }
    end
    return S
end

-- The notched window's layers, without its brackets.
local function HoloShapes(T, S, W)
    local ins = S.In(0, 0, 0, 0)
    local notch = { math.min(260, W * 0.22), 7 }
    local uef = T.glow == Palettes.uef.glow
    -- the shadow under the glass is the glass layer's own (one shape, not a layer of its own over the window)
    return { S.Panel(ins, 23, { notch = notch, glass = 0.82, shadow = 0.6 }),
        S.Panel(ins, 23, { notch = notch, glass = 0, shadow = 0, wash = 30, washAlpha = uef and 0.36 or 0.24,
            tube = 1.5, k = 0.9 }),
        S.Coat(ins, 23, '05090b', 0.3, notch) }
end

-- The launcher's own window over its battle: hardly any glass, as the pages' panels have theirs, and a calmer light.
local function OpenHoloShapes(T, S, W)
    local ins = S.In(0, 0, 0, 0)
    local notch = { math.min(260, W * 0.22), 7 }
    local uef = T.glow == Palettes.uef.glow
    return { S.Panel(ins, 23, { notch = notch, glass = 0.04, shadow = 0.25 }),
        S.Panel(ins, 23, { notch = notch, glass = 0, shadow = 0, wash = 16, washAlpha = uef and 0.18 or 0.14,
            tube = 1.2, k = 0.55 }) }
end

local ShapeKinds = {
    tl = function(T, S, W, H)
        local ins = S.In(0, 0, 0, 0)
        return { S.Panel(ins, 14, { shadow = 0.5 }), S.Coat(ins, 14, '05090b', 0.38),
            S.Panel(ins, 14, { glass = 0, shadow = 0, wash = 18, washAlpha = 0.2, tube = 1.4, k = 0.85 }),
            S.Bracket(false, 14, 0, 0, -1, 14), S.Bracket(true, -14, 0, 0, 1, 14) }
    end,
    card = function(T, S, W, H)
        local ins = S.In(0, 0, 0, 0)
        return { S.Panel(ins, 9, { shadow = 0.7 }), S.Coat(ins, 9, '05090b', 0.55),
            S.Panel(ins, 9, { glass = 0, shadow = 0, tube = 1.3, k = 0.9 }) }
    end,
    btn_off = function(T, S) return { S.Plain(5, '04080a', 0.6, T.dim, 0.6) } end,
    btn_over = function(T, S) return { S.Plain(5, '04080a', 0.6, 'ffffff', 0.85) } end,
    btn_on = function(T, S) return { S.Plain(5, T.glow, 0.3, T.core, 0.9) } end,
    chip_off = function(T, S) return { S.Plain(5, '04080a', 0.5, T.dim, 0.5) } end,
    chip_on = function(T, S) return { S.Plain(5, T.glow, 0.2, T.glow, 0.9) } end,
    marker = function(T, S)
        local plate = S.Plain(7.5, '05090b', 0.82, T.glow, 1)
        plate.line = 1.7
        return { plate }
    end,
    c_economy = function(T, S, W, H)
        return { S.Panel(S.In(2, 6, 8, 13), 10, { tube = 1.5 }), S.Hair(4, 8, 45, 0.85), S.VLine(276, 13, 73, 0.35),
            S.Bracket(true, -14, 5, 6, 1, 9) }
    end,
    c_mfd = function(T, S, W, H)
        return { S.Panel(S.In(6, 5, 14, 13), 9, { tube = 1.5 }), S.Hair(8, 10, 42.5, 0.85),
            S.Hair(10, 12, 59.5, 0.5, T.glow, 1.2), S.Bracket(true, -11, 4, 7, 1, 9) }
    end,
    c_tabs = function(T, S, W, H)
        return { S.Panel(S.In(11, 11, 23, 22), 26, { glass = 0.95, tube = 1.5, k = 0.9 }),
            S.Bracket(false, 4, 20, 20, -1, 8), S.Bracket(true, -5, 20, 20, 1, 8) }
    end,
    c_score = function(T, S, W, H)
        local ins = S.In(1, 2, 0, 5)
        return { S.Panel(ins, 10, {}), S.Fill(S.Top(1, 2, -1, 27), { 10, 10, 0, 0 }, T.glow, 0.12),
            S.Hair(3, 1, 29, 0.7), S.Panel(ins, 10, { glass = 0, shadow = 0, tube = 1.5 }),
            S.Bracket(false, -3, 1, 2, -1, 9) }
    end,
    c_unit = function(T, S, W, H)
        local ins = S.In(1, 8, 16, 18)
        return { S.Panel(ins, 11, { glass = 0.42, shadow = 0.28, soft = true }),
            S.Fill(S.Top(1, 8, 15, 23), { 11, 11, 0, 0 }, T.glow, 0.07),
            S.Panel(ins, 11, { glass = 0, shadow = 0, tube = 1.5 }), S.Bracket(true, -22, 6, 7, 1, 9) }
    end,
    c_orders = function(T, S, W, H)
        return { S.Panel(S.In(1, 8, 21, 14), 12, { tube = 1.5 }), S.Bracket(true, -26, 5, 3, 1, 12) }
    end,
    c_box = function(T, S, W, H)
        return { S.Panel(S.In(12, 7, 24, 15), 10, { glass = 0.42, shadow = 0.28, soft = true, tube = 1.5 }),
            S.Bracket(true, -14, 5, 6, 1, 9), S.Bracket(false, 14, 5, 6, -1, 9) }
    end,
    -- the construction panel (Build): with the tech buttons' raised tab when it is 155 or taller; its outline is not
    -- one box, so the glass is two boxes and the light tube runs along the whole outline as lines
    c_build = function(T, S, W, H)
        local tabs = H >= 155
        local B = tabs and 0 or -33 -- where the plate's top would be with the tab
        local glass = { glass = 0.6, shadow = 0.2, rim = false }
        local out = {}
        if tabs then
            table.insert(out, S.Panel(S.In(5, 4, W - 296, H - 34), { 11, 12, 0, 0 }, glass))
            table.insert(out, S.Panel(S.In(5, 38, 9, 39), { 0, 12, 12, 0 }, glass))
            table.insert(out, S.Fill(S.In(101, 4, W - 200, H - 34), { 0, 12, 0, 0 }, T.glow, 0.15))
        else
            table.insert(out, S.Panel(S.In(5, B + 38, 9, B + 39), { 11, 12, 12, 0 }, glass))
        end
        table.insert(out, S.Coat(S.In(5, B + 101, 9, B + 102), { 0, 0, 12, 0 }, '000000', 0.18))
        table.insert(out, S.Hair(107, 64, B + 100.5, 0.5))
        if tabs then
            table.insert(out, S.Tube({ S.P(16, 4), S.P(289, 4), S.P(301, 16), S.P(301, 38) }, 1.5))
            table.insert(out, S.Tube({ S.P(301, 38), S.P(16, 38, true), S.P(4, 50, true), S.P(4, 13, true, true) }, 1.5))
            table.insert(out, S.Tube({ S.P(4, 13, true, true), S.P(16, 1, true, true), S.P(5, 1, false, true),
                S.P(5, 15) }, 1.5))
            table.insert(out, S.Tube({ S.P(5, 15), S.P(16, 4) }, 1.5))
        else
            table.insert(out, S.Panel(S.In(5, B + 38, 9, B + 39), { 11, 12, 12, 0 }, { glass = 0, shadow = 0, tube = 1.5 }))
        end
        table.insert(out, S.Bracket(false, -63, B + 35, H - (B + 173), -1, 10))
        return out
    end,
    -- the minimap's frame (Minimap): glass under the map (the map covers its middle), the map's own ring, a header
    -- band, a second frame with lit corner marks, side brackets, lit tubes with joints, ticks and the resize handle
    c_minimap = function(T, S, W, H)
        local o, oc = S.In(0, 3, 1, 8), { 4, 26, 26, 26 }
        local v = S.In(13, 39, 28, 54)
        -- the map is drawn under the interface: the glass is the ring around it, as four strips (GlassShapes)
        local glass = { glass = 0.92, shadow = 0, rim = false }
        local out = { S.Panel(S.In(0, 3, 1, H - 36), { 4, 26, 0, 0 }, glass),
            S.Panel(S.In(0, 39, W - 13, 44), { 0, 0, 0, 26 }, glass),
            S.Panel(S.In(W - 15, 39, W - 14, 44), { 0, 0, 26, 0 }, glass),
            S.Panel(S.In(13, H - 15, 28, H - 10), { 0, 0, 12, 12 }, glass),
            { l = o.l, t = o.t, r = o.r, b = o.b, cut = oc, edge = 9, edgeColor = A('000000', GlassLevel.Under(0.28, level)) },
            S.Fill(S.Top(0, 3, 1, 27), { 4, 26, 0, 0 }, T.glow, 0.1),
            S.Hair(4, 5, 30, 0.7), S.Panel(o, oc, { glass = 0, shadow = 0, tube = 1.5, k = 0.9 }),
            { l = v.l, t = v.t, r = v.r, b = v.b, cut = 9, line = 4, core = A('000000', 0.5) },
            { l = v.l, t = v.t, r = v.r, b = v.b, cut = 9, line = 1.2, core = A(T.core, 1), glow = A(T.glow, 1),
                intensity = 0.6 },
            S.Bracket(false, -6, 29, 29, -1, 10), S.Bracket(true, 5, 29, 29, 1, 10) }
        -- the second frame and its corner marks
        local f = S.In(9, 35, 20, 46)
        table.insert(out, { l = f.l, t = f.t, r = f.r, b = f.b, cut = 11, line = 1, core = A(T.dim, 0.55) })
        local mark = { line = 1.6, core = A(T.core, 0.9) }
        for _, c in { { false, false }, { true, false }, { false, true }, { true, true } } do
            local right, bottom = c[1], c[2]
            local x, y = right and 11 or 9, bottom and 11 or 35
            table.insert(out, { kind = 'line', line = mark.line, core = mark.core, points = { S.P(x, y + 22, right, bottom),
                S.P(x, y + 11, right, bottom), S.P(x + 11, y, right, bottom), S.P(x + 22, y, right, bottom) } })
        end
        -- lit tubes down the sides (30 % to 71 % of the height) and along the bottom, with joints
        local function Side(right)
            local x = right and 1 or 0
            local a, z = S.PH(x, right, 3 - 8 * 0.3, 0.3), S.PH(x, right, 3 - 8 * 0.71, 0.71)
            table.insert(out, S.Tube({ a, z }, 2.2))
            table.insert(out, S.Node(a, 2.2))
            table.insert(out, S.Node(z, 2.2))
        end
        Side(false)
        Side(true)
        local b1, b2 = S.P(50, 4, false, true), S.P(51, 4, true, true)
        table.insert(out, S.Tube({ b1, b2 }, 2.2))
        table.insert(out, S.Node(b1, 2.2))
        table.insert(out, S.Node(b2, 2.2))
        -- ticks every 12 along the bottom, every third one longer
        for i = 0, math.floor((W - 61) / 12) - 1 do
            local major = math.mod(i, 3) == 0
            table.insert(out, { kind = 'line', line = 1, core = A(T.glow, major and 0.6 or 0.35),
                points = { S.P(32 + i * 12, 10, false, true), S.P(32 + i * 12, major and 6 or 7.5, false, true) } })
        end
        -- the resize handle at the bottom right corner
        table.insert(out, S.Tube({ S.P(24.5, 6.5, true, true), S.P(20.5, 2.5, true, true), S.P(-1.5, 24.5, true, true),
            S.P(2.5, 28.5, true, true) }, 2.2))
        return out
    end,
    c_divider = function(T, S, W, H)
        return { { kind = 'line', points = { { 1, 11 + 6, 0.5, 0 }, { 1, -(8 + 6), 0.5, 1 } }, line = 2,
            core = A(T.glow, 0.35) } }
    end,
    -- its top starts above the panel's, as the design's: the game's bracket starts lower than the panel
    c_clamp_l = function(T, S, W, H) return { S.Bracket(false, 25, 0.5, 4, -1, 8, 1.8, 0.9) } end,
    c_clamp_u = function(T, S, W, H) return { S.Bracket(false, 25, 6, 4, -1, 8, 1.8, 0.9) } end,
    c_clamp_r = function(T, S, W, H) return { S.Bracket(true, -25, 6, 4, 1, 8, 1.8, 0.9) } end,
    menuwin = function(T, S, W, H)
        local ins = S.In(0, 0, 0, 0)
        local notch = { 110, 6 }
        return { S.Panel(ins, 18, { notch = notch, shadow = 0.5 }), S.Coat(ins, 18, '05090b', 0.3, notch),
            S.Panel(ins, 18, { notch = notch, glass = 0, shadow = 0, wash = 34, washAlpha = 0.2, tube = 1.2, k = 0.7 }),
            S.Bracket(false, -7, 28, 28, -1, 13), S.Bracket(true, 7, 28, 28, 1, 13) }
    end,
    holo = function(T, S, W, H)
        local layers = HoloShapes(T, S, W)
        table.insert(layers, S.Bracket(false, -7, 30, 30, -1, 16))
        table.insert(layers, S.Bracket(true, 7, 30, 30, 1, 16))
        return layers
    end,
    holo_full = HoloShapes,
    holo_open = OpenHoloShapes,
}

-- The game menu's glass button (HButton): a notched light ring fed from the metal at its ends, an inner box.
local function HButtonShapes(T, S, W, H, rimColor, over, flat)
    local c, nt, p = 10, math.min(84, W * 0.22), 9
    local L = T
    if rimColor then
        L = { glow = rimColor, core = 'ffd9d3', tint = T.tint, tint2 = T.tint2, dim = T.dim }
    end
    local rim = rimColor or T.glow
    local ins = S.In(0, 0, 0, 0)
    local notch = { nt, 4 }
    local face = flat and S.Fill(ins, c, '050a0c', 0.5, notch) or S.Panel(ins, c, { notch = notch, glass = 0.55, shadow = 0.3, soft = true })
    local ring = S.Panel(ins, c, { notch = notch, glass = 0, shadow = 0, wash = 8,
        washAlpha = L.glow == Palettes.uef.glow and 0.22 or 0.18, tube = 1.0, k = 0.38 })
    ring.fill = A(rim, over and 0.28 or 0.10)
    ring.washColor, ring.core, ring.glow = A(L.glow, 1), A(L.core, 0.85), A(L.glow, 0.9)
    local feedL = S.Bracket(false, c, 0, 0, -1, c, 2.0)
    local feedR = S.Bracket(true, -c, 0, 0, 1, c, 2.0)
    feedL.core, feedL.glow, feedR.core, feedR.glow = A(L.core, 0.72), A(L.glow, 0.75), A(L.core, 0.72), A(L.glow, 0.75)
    local inner = S.In(p * 1.8, p, p * 3.6, p * 2)
    local box = S.Fill(inner, 6, '05090b', flat and 0.84 or 0.3)
    box.line, box.core = 1, A(rim, 0.5)
    local layers = { face, ring, feedL, feedR, box }
    if over then
        table.insert(layers, S.Fill(inner, 6, rim, 0.2))
    end
    return layers
end
ShapeKinds.hbtn = function(T, S, W, H) return HButtonShapes(T, S, W, H) end
ShapeKinds.hbtn_over = function(T, S, W, H) return HButtonShapes(T, S, W, H, nil, true) end
ShapeKinds.hbtn_red = function(T, S, W, H) return HButtonShapes(T, S, W, H, 'ff5a4a') end
ShapeKinds.hbtn_red_over = function(T, S, W, H) return HButtonShapes(T, S, W, H, 'ff5a4a', true) end

-- Frames whose drawing depends on the control's width (the notch grows with it): set again when it changes.
local SizedShapes = { holo = true, holo_full = true, hbtn = true, hbtn_over = true, hbtn_red = true,
    hbtn_red_over = true, c_build = true, c_minimap = true }

--- Whether frame `name`'s shapes must be set again when its control's width changes.
function ShapesFollowWidth(name)
    return SizedShapes[name] == true
end

--- Whether frame `name` has a shape drawing and the renderer draws shapes.
function HasShapes(name)
    return ShapeKinds[name] ~= nil and rawget(_G, 'ScfaUi_ShapesActive') ~= nil and ScfaUi_ShapesActive()
end

--- Frame `name`'s shape layers for faction `skin` around a control W x H design pixels (Bitmap:SetShapes), or nil.
function ShapesOf(name, skin, W, H)
    local kind = ShapeKinds[name]
    if not kind then
        return nil
    end
    local T = Palette(skin)
    local l, t, r, b = Pad(name)
    level = GlassLevel.OfFrame(name)
    return kind(T, Builder(T, l, t, r, b, W, H), W, H)
end
