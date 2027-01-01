-- Added in our engine implementation (issue #1412): the menus' style for a window drawn on a canvas (game/glasswin.lua,
-- remaster/glass.lua): the launcher's framed panel, title, cross and buttons, its fonts, and its colours and corners for
-- what the window draws itself. For a window with too much of its own drawing to be made of the theme's pieces.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Look = import('/scfa/modules/lua/ui/launcher/look.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')

local N = Vector.Parts.N
local kDepth = 20 -- of a button on the canvas, as the places that take the mouse

--- A box whose corners are rounded by `r`, as an SVG path.
function Round(x, y, w, h, r)
    r = math.min(r, w / 2, h / 2)
    local function Arc(dx, dy) return 'a' .. N(r) .. ' ' .. N(r) .. ' 0 0 1 ' .. N(dx) .. ' ' .. N(dy) end
    return 'M' .. N(x + r) .. ' ' .. N(y) .. 'h' .. N(w - 2 * r) .. Arc(r, r) .. 'v' .. N(h - 2 * r) .. Arc(-r, r) ..
        'h' .. N(2 * r - w) .. Arc(-r, -r) .. 'v' .. N(2 * r - h) .. Arc(r, -r) .. 'Z'
end

-- The rgb of one of the theme's colours ('aarrggbb').
local function Rgb(color)
    return string.sub(color, 3)
end

--- The style in the look chosen now:
---   skin, palette, ground, fonts { body, bold, title }, Box(x, y, w, h, corner)  what the canvas draws with
---   Button(canvas, list, x, y, w, h, label, size, onClick, o)  the canvas's Button, as the theme's: o.kind is the theme's
---   Top(win, title)  the window's title and its cross
function Style()
    local metal = Look.Metal()
    local C = Theme.Colors
    local style = {
        skin = Look.Skin(),
        palette = setmetatable({
            core = metal and Look.Light.core or 'ffffff', glow = Look.Light.glow, dim = metal and Look.Light.dim or Rgb(C.subtle),
            soft = Rgb(C.muted), text = Rgb(C.text),
        }, { __index = Vector.Palette(Look.Skin()) }),
        ground = metal and '04080a' or '1e2328',
        fonts = { body = Theme.Fonts.body, bold = Theme.Fonts.bold, title = metal and Theme.Fonts.title or Theme.Fonts.bold },
        Box = metal and Vector.Parts.Box or Round,
    }

    function style.Button(canvas, list, x, y, w, h, label, size, onClick, o)
        local button = Theme.Button(canvas.panel, label, onClick, o and o.kind or 'secondary', { size = 13 })
        canvas.Pin(button, x, y, w, h)
        canvas.Depth(button, kDepth)
        table.insert(list, button)
        if button.text then
            for _, points in { 13, 12, 11, 10, 9 } do -- the button keeps its place in every language
                button.text:SetFont(button.face, points + (button.frame and 2 or 0))
                if button.text:GetStringAdvance(label) <= button.Width() - Theme.Scale(16) then
                    break
                end
            end
        end
        button._scfaLabel = label
        return button.text
    end

    function style.Top(win, title)
        local panel = win.panel
        local heading = Theme.Title(panel, title, 18, C.text)
        LayoutHelpers.AtLeftTopIn(heading, panel, 24, 18)
        win.canvas.Depth(heading, 12)
        table.insert(win.fixed, heading)
        local cross = Theme.Button(panel, '', function() win.Cancel() end, 'ghost', { icon = 'close', width = 38 })
        LayoutHelpers.AtRightTopIn(cross, panel, 12, 10)
        win.canvas.Depth(cross, kDepth)
        cross._scfaLabel = 'close'
        table.insert(win.fixed, cross)
    end
    return style
end
