-- The in-game launcher's look (look.lua): Metal on desktops, the remastered interface's dark glass lit by light tubes
-- along cut corners, headings in the game's title face; Modern in the Android app, translucent rounded panels over the
-- battle with one accent. Every screen of the launcher, and the options it shows in a game, is built from the pieces
-- here. Panels are vector shapes the GPU draws (Bitmap:SetShapes) where the renderer can, flat boxes where it can't.
-- Icons and dots are pictures the engine draws at runtime (ScfaUi_Icon, ScfaUi_Box; moho/ui/UiArt.h), so no image
-- file ships with them; on an engine without those functions the same pieces appear without them.

local UIUtil = import('/lua/ui/uiutil.lua')
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local Edit = import('/lua/maui/edit.lua').Edit
local Icons = import('/scfa/modules/lua/ui/launcher/icons.lua').Icons
if rawget(_G, 'ScfaUi_SetIcons') then
    ScfaUi_SetIcons(Icons) -- for the pictures that the GPU draws (Bitmap:SetPicture)
end
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local Look = import('/scfa/modules/lua/ui/launcher/look.lua')

--- `text` in capitals, Cyrillic and accented letters too (lang.lua).
Upper = Lang.Upper

--- The look's colours. Pages keep this table (C = Theme.Colors), so a change of look fills it in place (ApplyLook).
Colors = {}

--- Team colours, in team order (the balance bar, the player lists).
TeamColors = { 'ff38c4f0', 'ffef6a6a', 'ffa98bf5', 'fff0c14e', 'ff62d08a', 'fff08bd0', 'ff8be0d8', 'ffc8c8c8' }

Fonts = {}

--- Fills Colors and Fonts for the look chosen now; the launcher is built again after it (Launcher:Refresh).
function ApplyLook()
    for key, value in Look.Colors() do
        Colors[key] = value
    end
    Fonts.body = Look.BodyFont()
    Fonts.bold = Look.BoldFont()
    Fonts.title = UIUtil.titleFont
end
ApplyLook()

--- Takes Metal's light in the colours of `skin` (look.lua UseSkin) for the pieces made from now on.
function UseSkin(skin)
    if Look.Skin() ~= (skin or 'uef') then
        Look.UseSkin(skin)
        ApplyLook()
    end
end

--- The same with the skin the game's interface has, for a window built over a game.
function UseGameSkin()
    local skin = UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or nil
    UseSkin(import('/scfa/modules/lua/ui/remaster/frame.lua').Faction(skin))
end

--- The system the game runs on (look.lua): 'windows', 'android', 'macos' or 'linux'.
Platform = Look.Platform

function Scale(units)
    return LayoutHelpers.ScaleNumber(units)
end

--- How far Metal's window (a screen of the launcher, a lobby) stands from the screen's edges, in units: its light only.
WindowMargin = 4

-- A window with fewer layout units in height than this is low.
local kLowWindow = 600

--- Whether the window is low: a phone's, which has a little over 410 units at the scale that fits its screen
--- (uiscale.lua), or a small one on a desktop. There the lines belong to the lists: the top bar is narrower and names
--- the page, the page's own tabs stand in the strip's row, there are no headings, and the margins are small. Pages and
--- dialogs ask as they are built; the launcher is built again when the answer changes (Launcher:Refresh).
function Low()
    return GetFrame(0).Height() < Scale(kLowWindow)
end

--- Whether fingers use the launcher (docs/playing/TOUCH_CONTROLS.md): a list's rows, a dropdown's and a checkbox's mark are
--- larger then, as a finger needs about 6 mm, and the texts say tap.
function Touch()
    local touch = rawget(_G, 'Touch_Screen')
    return touch ~= nil and touch() or false
end

--- The height of a list's or a dropdown's row, in units.
function RowHeight()
    return Touch() and 36 or 28
end

--- `text` that speaks of a click, as the player does it: a finger taps. In the player's language (lang.lua), which
--- has the tap's English as a text of its own.
function Clicks(text, ...)
    if Touch() then
        text = string.gsub(string.gsub(text, 'click', 'tap'), 'Click', 'Tap')
    end
    return Lang.T(text, unpack(arg))
end

-- Controls that keep some of their pieces hidden (a check mark, brackets) repaint after a Show on an ancestor, which
-- shows every piece. Weak, so destroyed controls drop out.
local paintables = setmetatable({}, { __mode = 'k' })

--- Registers a control whose :Paint(false) hides again the pieces it keeps hidden; RepaintAll calls it after a Show
--- on an ancestor showed them.
function Paintable(control)
    paintables[control] = true
end

--- Takes `control` off that list again (a button is on it only while the mouse is over it).
function Unpaintable(control)
    paintables[control] = nil
end

--- Paints every live control that hides some of its pieces again (after a Show on an ancestor). Hidden ones are
--- skipped: a Paint shows pieces (a checkbox's mark), and a shown piece draws even under a hidden page. They paint
--- when their page shows, which calls this again.
function RepaintAll()
    for control in paintables do
        local alive, hidden = pcall(control.IsHidden, control) -- a destroyed control throws
        if alive and not hidden then
            pcall(control.Paint, control, false)
        end
    end
end

local function Channels(color)
    if string.len(color) == 6 then
        color = 'ff' .. color
    end
    return tonumber(string.sub(color, 1, 2), 16), tonumber(string.sub(color, 3, 4), 16),
        tonumber(string.sub(color, 5, 6), 16), tonumber(string.sub(color, 7, 8), 16)
end

--- A colour at another opacity (0..1).
function WithAlpha(color, alpha)
    local _, r, g, b = Channels(color)
    return string.format('%02x%02x%02x%02x', math.floor(alpha * 255 + 0.5), r, g, b)
end

--- Width and Height from the edges: a Bitmap's stay its texture's otherwise (maui/bitmap.lua ResetLayout).
function SizeFromEdges(control)
    control.Width:Set(function() return control.Right() - control.Left() end)
    control.Height:Set(function() return control.Bottom() - control.Top() end)
end

function Rect(parent, color)
    local rect = Bitmap(parent)
    rect:SetSolidColor(color)
    return rect
end

--- A rectangle filling `parent` (by its edges, with its size).
function Fill(parent, color)
    local rect = Rect(parent, color)
    LayoutHelpers.FillParent(rect, parent)
    SizeFromEdges(rect)
    rect:DisableHitTest()
    return rect
end

--- A text that takes no clicks.
function Text(parent, text, size, color, bold)
    local label = UIUtil.CreateText(parent, text or '', size or 13, bold and Fonts.bold or Fonts.body)
    label:SetColor(color or Colors.text)
    label:DisableHitTest()
    return label
end

--- A heading's text: capitals, spaced out.
function Spaced(text)
    return table.concat(Lang.Characters(Upper(text)), ' ')
end

--- A heading: in the game's title font, spaced out (Metal), or in the bold face as written, a little smaller (Modern).
function Title(parent, text, size, color)
    local label
    if Look.Modern() then
        label = UIUtil.CreateText(parent, text, math.floor((size or 26) * 0.9 + 0.5), Fonts.bold)
    else
        label = UIUtil.CreateText(parent, Spaced(text), size or 26, Fonts.title)
    end
    label:SetColor(color or Colors.text)
    label:DisableHitTest()
    return label
end

--- A text in the game's title face as written (Metal's tabs and buttons), taking no clicks.
function TitleText(parent, text, size, color)
    local label = UIUtil.CreateText(parent, text or '', size or 14, Fonts.title)
    label:SetColor(color or Colors.text)
    label:DisableHitTest()
    return label
end

--- The colour of a chosen tab's or section's name: the light's white core (Metal), white (Modern).
function ChosenText()
    return Look.Metal() and ('ff' .. Look.Light.core) or 'fff4fbfc'
end

--- The line under a chosen tab: a light tube along its width (Metal), a rounded bar of the accent (Modern), a plain
--- accent line where the renderer draws no shapes. The caller places its edges and bottom; its height is its own.
--- `dim`: the quiet one a tab has under the mouse, before it is chosen.
function Underline(parent, dim)
    local line = Bitmap(parent)
    line:DisableHitTest()
    local flat = dim and WithAlpha(Colors.accent, 0.45) or Colors.accent
    if Look.Shaped() then
        line.Height:Set(Scale(Look.Metal() and 8 or 3))
        if Look.Metal() then
            line:SetShapes({ { kind = 'line', points = { { 0, 4, 0, 0 }, { 0, 4, 1, 0 } }, line = dim and 1 or 1.4,
                core = (dim and 'b3' or 'ff') .. Look.Light.core, glow = 'ff' .. Look.Light.glow,
                intensity = dim and 0.35 or 1 } }, 1)
        else
            line:SetShapes({ { l = 0, t = 0, r = 0, b = 0, round = 1.5, fill = flat } }, 1)
        end
        line.OnShapesUnavailable = function(self)
            self:SetSolidColor(flat)
        end
    else
        line:SetSolidColor(flat)
        line.Height:Set(Scale(2))
    end
    return line
end

--- Small bold capitals over a section: the light's colour in Metal, quiet in Modern.
function Caption(parent, text, color)
    return Text(parent, Upper(text), 10, color or (Look.Metal() and Colors.accent or Colors.muted), true)
end

--- A text cut at a width, ending in '...' when it does not fit; its left and right are set by the caller.
function Cell(parent, size, color, bold)
    local label = Text(parent, '', size, color, bold)
    Clip(label)
    return label
end

--- Cuts a text at its control's width with '...' after the last whole character (the engine refits it on resize).
function Clip(label)
    label:SetClipToWidth(true)
    if label.SetEllipsis then
        label:SetEllipsis(true)
    end
end

function SetText(label, text)
    if label.shown ~= text then
        label.shown = text
        label:SetText(text)
    end
end

function SetColor(label, color)
    if label.shownColor ~= color then
        label.shownColor = color
        label:SetColor(color)
    end
end

-- A control's hidden flag is its own, and the engine copies every Show or Hide down to all the children. So a Show on
-- an ancestor showed a piece kept hidden (the bell's badge at 0), and a piece shown while its page was hidden (a map
-- picture whose download came in after the page changed) drew over the page shown. A control that goes through
-- SetVisible once keeps what it was last told: a Show from an ancestor leaves it hidden when it was told hidden (its
-- OnHide refuses), and told shown under a hidden ancestor it waits for that ancestor's Show.
local function AncestorHidden(control)
    local parent = control:GetParent()
    while parent do
        if parent:IsHidden() then
            return true
        end
        parent = parent:GetParent()
    end
    return false
end

local function KeepWanted(control)
    control.wantShown = not control:IsHidden()
    local show, hide, setHidden, onHide = control.Show, control.Hide, control.SetHidden, control.OnHide
    -- Its own Show/Hide/SetHidden (from SetVisible or any other code) say what it wants; only an ancestor's reaches
    -- OnHide without them.
    control.Show = function(self)
        self.wantShown = true
        self.ownCall = true
        show(self)
        self.ownCall = false
    end
    control.Hide = function(self)
        self.wantShown = false
        self.ownCall = true
        hide(self)
        self.ownCall = false
    end
    control.SetHidden = function(self, hidden)
        self.wantShown = not hidden
        self.ownCall = true
        setHidden(self, hidden)
        self.ownCall = false
    end
    control.OnHide = function(self, hidden)
        if not hidden and not self.ownCall and not self.wantShown then
            return true -- an ancestor's Show: it stays hidden, and so do its children
        end
        if onHide then
            return onHide(self, hidden)
        end
        return false
    end
end

--- Hides or shows only on a change. The control keeps that state over its ancestors' Show (see KeepWanted), and a
--- Show under a hidden ancestor waits for it. `visible` must be a boolean.
function SetVisible(control, visible)
    visible = visible and true or false
    if not control.wantShownKept then
        control.wantShownKept = true
        KeepWanted(control)
    end
    control.wantShown = visible
    if visible == control:IsHidden() then
        if visible then
            if not AncestorHidden(control) then
                control:Show()
            end
        else
            control:Hide()
        end
    end
end

local function Picture(bitmap, path, px, fallback)
    if path then
        bitmap:SetTexture(path)
    else
        bitmap:SetSolidColor(fallback or Colors.clear)
    end
    bitmap.Width:Set(px)
    bitmap.Height:Set(px)
end

--- An icon of the launcher's set as a texture path (drawn for `size` units at the current scale), or nil when this
--- build can't draw it.
function IconTexture(name, size, color, stroke)
    local svg = Icons[name]
    if not svg or not rawget(_G, 'ScfaUi_Icon') then
        return nil
    end
    return ScfaUi_Icon(svg, Scale(size), color or Colors.text, stroke or 1.8)
end

--- An icon of the launcher's set, `size` units square, in `color`. :SetIcon(name, color) changes it.
function Icon(parent, name, size, color, stroke)
    local px = Scale(size)
    local icon = Bitmap(parent)
    icon:DisableHitTest()
    icon.SetIcon = function(self, iconName, iconColor)
        if self.iconName == iconName and self.iconColor == iconColor then
            return
        end
        self.iconName = iconName
        self.iconColor = iconColor
        local svg = Icons[iconName]
        Picture(self, svg and rawget(_G, 'ScfaUi_Icon') and ScfaUi_Icon(svg, px, iconColor, stroke or 1.8) or nil, px)
        -- drawn by the GPU from the vector pack where it can be (its icons are stroked 2 units wide); the picture
        -- above stays for a renderer that can't
        if self.SetPicture then
            self:SetPicture(svg and ('icon_' .. iconName) or nil, iconColor, (stroke or 1.8) / 2)
        end
    end
    icon:SetIcon(name, color or Colors.text)
    return icon
end

--- A tick mark over `box` (`units` square): drawn at the box's own size and placed on it, the mark centred in the
--- picture, so no rounding moves it off centre (centring a smaller icon floors an odd half pixel, and the check icon's
--- own lines sit half a grid unit above its middle). The mark is as big as Icon(box, 'check', markUnits, color, stroke).
function Tick(box, units, markUnits, color, stroke)
    local k = markUnits / units
    local function At(x, y)
        return string.format('%.3f %.3f', 12 + (x - 12) * k, 12 + (y - 11.5) * k)
    end
    local svg = '<path d="M' .. At(20, 6) .. ' L' .. At(9, 17) .. ' L' .. At(4, 12) .. '" />'
    local px = Scale(units)
    local tick = Bitmap(box)
    tick:DisableHitTest()
    tick.SetColor = function(self, tickColor)
        if self.tickColor == tickColor then
            return
        end
        self.tickColor = tickColor
        Picture(self, rawget(_G, 'ScfaUi_Icon') and ScfaUi_Icon(svg, px, tickColor, (stroke or 1.8) * k) or nil, px)
    end
    tick:SetColor(color or Colors.text)
    tick.Left:Set(box.Left)
    tick.Top:Set(box.Top)
    return tick
end

-- FAF's logo, as the FAF Rust client ships it (ui/public/assets/faflogo.svg, a 703 x 374 drawing), filled.
local kFafLogo = '<polygon fill="currentColor" stroke="none" points="561.3 187.18 653.75 347.29 594.8 347.29 473.49 136.23 659.6 136.23 689 187.16 561.32 187.16 561.3 187.18"/>' ..
    '<polygon fill="currentColor" stroke="none" points="410.52 26.71 596.34 26.71 628.74 82.81 442.76 82.81 410.52 26.71"/>' ..
    '<path fill="currentColor" stroke="none" d="M354.05,26.71h-1.49L167.47,347.29h56.78l44-76.23H435.89l44,76.23h58.43ZM305.57,207.25l46.52-80.56,46.51,80.56Z"/>' ..
    '<polygon fill="currentColor" stroke="none" points="74.26 82.81 106.66 26.71 295.93 26.71 263.53 82.81 74.26 82.81"/>' ..
    '<polygon fill="currentColor" stroke="none" points="110.82 347.29 49.23 347.29 141.68 187.18 14 187.18 43.4 136.25 232.67 136.25 110.82 347.29"/>'

--- FAF's logo, `width` units wide, in `color`. The picture is square (the drawing's 703 units on both sides) with the
--- logo in its top 53 %: lay out under it from :LogoBottom().
function Logo(parent, width, color)
    local px = Scale(width)
    local logo = Bitmap(parent)
    logo:DisableHitTest()
    local path = rawget(_G, 'ScfaUi_Icon') and ScfaUi_Icon(kFafLogo, px, color or Colors.accent, 1, 703) or nil
    Picture(logo, path, px)
    logo.LogoBottom = function(self)
        return self.Top() + math.floor(px * 374 / 703)
    end
    if not path then
        local text = Title(parent, 'FAF', 30, color or Colors.accent)
        LayoutHelpers.AtLeftTopIn(text, logo, 0, 0)
    end
    return logo
end

-- The project's logo (docs/images/logo.png), shipped in scfa-ui.nx2.
local kLogoFile = '/scfa/textures/ui/launcher/logo.png'

-- Drawn instead when a build has no scfa-ui.nx2: a hexagon in three pieces (its roof, and two lower walls with gaps
-- between) around a shield (a roof over a hollow V), filled shapes on a 110 x 100 grid, traced from the logo.
local kEmblem = '<polygon fill="currentColor" stroke="none" points="55,5 100,31 100,46 55,20 10,46 10,31"/>' ..
    '<polygon fill="currentColor" stroke="none" points="10,51 25,59 25,69 48,82 48,96 10,74"/>' ..
    '<polygon fill="currentColor" stroke="none" points="100,51 85,59 85,69 62,82 62,96 100,74"/>' ..
    '<polygon fill="currentColor" stroke="none" points="55,34 76,46 76,50 62,50 55,46 48,50 34,50 34,46"/>' ..
    '<polygon fill="currentColor" stroke="none" points="36,52 48,52 55,59 62,52 74,52 55,74"/>'

--- The project's logo, `size` units square, or the traced emblem in `color` when its file isn't there.
function Emblem(parent, size, color)
    local px = Scale(size)
    local emblem = Bitmap(parent)
    emblem:DisableHitTest()
    local path = nil
    if rawget(_G, 'ScfaUi_Svg') and DiskGetFileInfo(kLogoFile) then
        -- one pixel larger on each side, the picture's border; the number behind the name is the size it is scaled to
        path = ScfaUi_Svg(px + 2, px + 2, { { inset = 1, svg = string.format(
            '<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d"><image href="%s#%d" width="%d" height="%d"/></svg>',
            px, px, kLogoFile, px, px, px) } }, px, px)
    else
        path = rawget(_G, 'ScfaUi_Icon') and ScfaUi_Icon(kEmblem, px, color or Colors.accent, 1, 110) or nil
    end
    Picture(emblem, path, px, color or Colors.accent)
    return emblem
end

--- A filled circle, `size` units across. :SetDotColor(color[, line]) changes it; with `line` it has an outline.
function Dot(parent, size, color)
    local px = Scale(size)
    local dot = Bitmap(parent)
    dot:DisableHitTest()
    dot.SetDotColor = function(self, dotColor, line)
        if self.dotColor ~= dotColor or self.dotLine ~= line then
            self.dotColor, self.dotLine = dotColor, line
            Picture(self, rawget(_G, 'ScfaUi_Box') and (line and
                ScfaUi_Box(px, px, px / 2, dotColor, line, math.max(1, Scale(1.4))) or
                ScfaUi_Box(px, px, px / 2, dotColor)) or nil, px, dotColor)
        end
    end
    dot:SetDotColor(color)
    return dot
end

-- The corner brackets, one L each, on a 12-unit grid.
local kBrackets = {
    '<path d="M1.5 11V1.5H11" />',
    '<path d="M1 1.5h9.5V11" />',
    '<path d="M10.5 1v9.5H1" />',
    '<path d="M11 10.5H1.5V1" />',
}

--- Marks `control` as the one that matters on its screen (the chosen game's details, a dialog): its panel is lit,
--- Metal's light tube along it. Returns the pieces made for it (none: the panel draws the mark). An engine whose
--- renderer draws no shapes gets the corner brackets instead, `all` four or two opposite ones.
function Brackets(control, color, all, size)
    if control.SetLit and Look.Shaped() then
        -- a card among others is lit only while chosen (its outline in the accent)
        control:SetLit(Look.Metal() and control.kind ~= 'card')
        return {}
    end
    if Look.Modern() then
        return {}
    end
    local px = Scale(size or 12)
    local made = {}
    for i = 1, 4 do
        if all or i == 1 or i == 3 then
            local bracket = Bitmap(control)
            bracket:DisableHitTest()
            Picture(bracket, rawget(_G, 'ScfaUi_Icon') and ScfaUi_Icon(kBrackets[i], px, color or Colors.accent, 2, 12) or nil, px)
            bracket.Depth:Set(function() return control.Depth() + 40 end)
            if i == 1 or i == 4 then
                bracket.Left:Set(function() return control.Left() - Scale(1) end)
            else
                bracket.Right:Set(function() return control.Right() + Scale(1) end)
            end
            if i == 1 or i == 2 then
                bracket.Top:Set(function() return control.Top() - Scale(1) end)
            else
                bracket.Bottom:Set(function() return control.Bottom() + Scale(1) end)
            end
            made[i] = bracket
        end
    end
    return made
end

-- Glass: over the battle behind the launcher, a panel's solid fill lets a little of it through (alpha e6 of ff).
local glass = false
function SetGlass(on)
    glass = on and true or false
end
local function Glassy(color)
    if glass and type(color) == 'string' and string.len(color) == 8 and string.sub(color, 1, 2) == 'ff' then
        return 'e6' .. string.sub(color, 3)
    end
    return color
end

-- A panel's flat pieces: a fill and a one-pixel line around it, for a renderer that draws no shapes.
local function FlatPieces(panel)
    local back = Bitmap(panel)
    back:DisableHitTest()
    LayoutHelpers.FillParent(back, panel)
    SizeFromEdges(back)
    back.Depth:Set(function() return panel.Depth() end)
    local edges = {}
    local function Edge(left, top, right, bottom)
        local edge = Bitmap(panel)
        edge:DisableHitTest()
        edge.Left:Set(left)
        edge.Top:Set(top)
        edge.Right:Set(right)
        edge.Bottom:Set(bottom)
        SizeFromEdges(edge)
        edge.Depth:Set(function() return panel.Depth() end)
        table.insert(edges, edge)
    end
    Edge(panel.Left, panel.Top, panel.Right, function() return panel.Top() + 1 end)
    Edge(panel.Left, function() return panel.Bottom() - 1 end, panel.Right, panel.Bottom)
    Edge(panel.Left, panel.Top, function() return panel.Left() + 1 end, panel.Bottom)
    Edge(function() return panel.Right() - 1 end, panel.Top, panel.Right, panel.Bottom)
    return {
        Paint = function(self, fill, line)
            back:SetSolidColor(Glassy(fill))
            for _, edge in edges do
                edge:SetSolidColor(line)
            end
        end,
    }
end

-- A panel's shape (look.lua PanelLayers) on one bitmap; the flat pieces take over if the renderer stops drawing shapes.
local function ShapePiece(panel)
    local cell = Bitmap(panel)
    cell:DisableHitTest()
    LayoutHelpers.FillParent(cell, panel)
    SizeFromEdges(cell)
    cell.Depth:Set(function() return panel.Depth() end)
    local piece = {}
    piece.Paint = function(self, fill, line)
        if self.flat then
            self.flat:Paint(fill, line)
        else
            -- an outline in the accent marks the chosen one (a game's card, a chip, a choice): lit as well
            local chosen = line == Colors.accent and panel.kind ~= 'box' and panel.kind ~= 'tag'
            cell:SetShapes(Look.PanelLayers(panel.kind, fill, line, panel.lit or chosen), 1)
        end
    end
    cell.OnShapesUnavailable = function()
        piece.flat = FlatPieces(panel)
        piece.flat:Paint(panel.fill, panel.line)
    end
    return piece
end

--- A panel: a fill and a line around it, with the look's corners. `kind` says what it is ('panel', 'card', 'button',
--- 'field', 'chip', 'row', 'tag', 'box', 'choice', 'pop'), which sets the corners. :SetColors(fill, line) recolours
--- it, :SetLit(on) lights its outline (a chosen or focused one); its pieces lie under its children.
function Panel(parent, fill, line, kind)
    local panel = Group(parent)
    panel:DisableHitTest()
    panel.kind = kind or 'panel'
    -- a dialog or a dropdown over the page: nearly opaque, and lit in Metal
    panel.lit = panel.kind == 'pop' and Look.Metal() and Look.Shaped()
    if panel.kind == 'pop' and (fill == nil or fill == Colors.panel) then
        fill = Look.Metal() and 'f004080a' or 'fa0c1318'
    end
    local piece = Look.Shaped() and ShapePiece(panel) or FlatPieces(panel)
    panel.SetColors = function(self, newFill, newLine)
        newLine = newLine or newFill
        if self.fill ~= newFill or self.line ~= newLine then
            self.fill = newFill
            self.line = newLine
            piece:Paint(newFill, newLine)
        end
    end
    panel.SetLit = function(self, on)
        on = on and true or false
        if self.lit ~= on then
            self.lit = on
            piece:Paint(self.fill, self.line)
        end
    end
    panel:SetColors(fill or Colors.panel, line or Colors.line)
    return panel
end

--- The fill of a box over a list, whose rows would read through its text on a dialog's nearly opaque one.
function Solid()
    return Look.Metal() and 'ff04080a' or 'ff0c1318'
end

--- The colour `t` (0..1) of the way from a to b, both 'aarrggbb'; b when either isn't one.
function Mix(a, b, t)
    if type(a) ~= 'string' or type(b) ~= 'string' or string.len(a) ~= 8 or string.len(b) ~= 8 then
        return b
    end
    local out = ''
    for i = 1, 7, 2 do
        local x = tonumber(string.sub(a, i, i + 1), 16)
        local y = tonumber(string.sub(b, i, i + 1), 16)
        if not x or not y then
            return b
        end
        out = out .. string.format('%02x', math.floor(x + (y - x) * t + 0.5))
    end
    return out
end

--- A transparent control over `under` that takes its clicks (panels and groups don't).
function HitArea(under, handler)
    local area = Rect(under, Colors.clear)
    LayoutHelpers.FillParent(area, under)
    SizeFromEdges(area)
    area.Depth:Set(function() return under.Depth() + 30 end)
    area.HandleEvent = handler
    return area
end

-- How the launcher's tabs, buttons and chips answer the mouse: what is under it lights up (never a block that pops
-- in), quickly, and lets go softly; a press dips and springs back. The engine fades and scales the pieces as drawn
-- (Control:Transition), so no script runs per frame and nothing is laid out or painted again. With "Reduce motion",
-- or on an engine without transitions, the same states come at once. Rows and tiles of lists take the same tint at
-- once: a list scrolls under a resting mouse, and a fade trailing every row passed would smear.
local kLightIn, kLightOut, kPress = 0.09, 0.22, 0.16

local function Moves(control)
    return control.Transition ~= nil and not import('/scfa/modules/lua/ui/launcher/anim.lua').ReduceMotion()
end

--- Makes `piece` a light of its owner: hidden at rest, :Light(on[, now]) fades it in and out (`now`: at once). A page
--- that hides takes it along at once, and it is off when the page returns: the mouse is elsewhere by then.
function Lightable(piece)
    piece:DisableHitTest()
    SetVisible(piece, false)
    piece.lightOn = false
    -- Back to full strength at once: a piece hidden half faded would come back half faded.
    local function Rest(self)
        if self.lightFaded then
            self.lightFaded = false
            self.lightLeaving = false
            self:Transition({ alpha = 1, seconds = 0 })
        end
    end
    local onHide = piece.OnHide
    piece.OnHide = function(self, hidden)
        if hidden and not self.ownCall then
            self.lightOn = false
            self.wantShown = false
            Rest(self)
        end
        return onHide(self, hidden)
    end
    -- The fade-out ended: now it leaves the screen. It fades as a shown control and is hidden at the end, where
    -- a hide transition would make every draw pass visit every control of the interface while it runs.
    piece.OnTransitionDone = function(self)
        if self.lightLeaving and not self.lightOn then
            SetVisible(self, false)
            Rest(self)
        end
    end
    piece.Light = function(self, on, now)
        on = on and true or false
        if self.lightOn == on then
            return
        end
        self.lightOn = on
        if now or not Moves(self) then
            Rest(self)
            SetVisible(self, on)
        elseif on then
            -- from where a fade-out got to, or from nothing
            local from = self.lightLeaving and { alpha = 1, seconds = kLightIn } or
                { alpha = { 0, 1 }, seconds = kLightIn }
            self.lightLeaving = false
            self.lightFaded = true
            SetVisible(self, true)
            self:Transition(from)
        else
            self.lightLeaving = true
            self.lightFaded = true
            self:Transition({ alpha = 0, seconds = kLightOut, notify = true })
        end
    end
    return piece
end

--- A press on `control`: it dips a little and springs back, as drawn.
function Press(control)
    if control.Transition and Moves(control) then
        control:Transition({ scale = { 0.965, 1 }, seconds = kPress })
    end
end

--- The light a panel has under the mouse: a second panel of its kind over its fill, `fill` and `line` its colours
--- (the look's hover wash and no line by default); `kind` for an owner that is no panel. A Lightable.
function Wash(panel, fill, line, kind)
    local wash = Panel(panel, fill or HoverFill(), line or Colors.clear, kind or panel.kind)
    LayoutHelpers.FillParent(wash, panel)
    SizeFromEdges(wash)
    wash.Depth:Set(function() return panel.Depth() end)
    return Lightable(wash)
end

--- The look's wash under the mouse: Metal's light on its dark glass, Modern's white veil. Weaker than a chosen
--- row's fill (Colors.selected), so the two read apart.
function HoverFill(strong)
    if Look.Metal() then
        return WithAlpha(Colors.accent, strong and 0.2 or 0.12)
    end
    return strong and '1fffffff' or '12ffffff'
end

local hoverOn = {}

--- The palette's hover tint laid over `base` (a control's own fill, 'aarrggbb'), as one colour: under the mouse a
--- control with a fill keeps its glass and gains the light, where the bare tint would let the page show through.
function HoverOn(base)
    local key = Colors.hover .. base
    local made = hoverOn[key]
    if not made then
        local ta, tr, tg, tb = Channels(Colors.hover)
        local ba, br, bg, bb = Channels(base)
        ta, ba = ta / 255, ba / 255
        local under = ba * (1 - ta)
        local alpha = ta + under
        if alpha <= 0 then
            made = base
        else
            made = string.format('%02x%02x%02x%02x', math.floor(alpha * 255 + 0.5),
                math.floor((tr * ta + br * under) / alpha + 0.5), math.floor((tg * ta + bg * under) / alpha + 0.5),
                math.floor((tb * ta + bb * under) / alpha + 0.5))
        end
        hoverOn[key] = made
    end
    return made
end

--- The light of a tab in a bar: Metal's rises from the bar's lower edge and fades out upward, Modern's is a rounded
--- veil behind the icon and name. `chosen`: the stronger one the chosen tab keeps. Fills `tab`; a Lightable.
function TabLight(tab, chosen)
    local light = Bitmap(tab)
    LayoutHelpers.FillParent(light, tab)
    SizeFromEdges(light)
    light.Depth:Set(function() return tab.Depth() end)
    local flat = Look.Metal() and WithAlpha(Colors.accent, chosen and 0.1 or 0.06) or
        (chosen and WithAlpha(Colors.accent, 0.12) or '12ffffff')
    if Look.Shaped() then
        if Look.Metal() then
            light:SetShapes({ { l = 0, t = 0, r = 0, b = 0, fill = { WithAlpha(Colors.accent, 0),
                WithAlpha(Colors.accent, chosen and 0.03 or 0.02), WithAlpha(Colors.accent, chosen and 0.24 or 0.15) },
                fillMidAt = 0.45 } }, 1)
        else
            light:SetShapes({ { l = 2, t = 9, r = 2, b = 9, round = 9, fill = flat } }, 1)
        end
        light.OnShapesUnavailable = function(self)
            self:SetSolidColor(flat)
        end
    else
        light:SetSolidColor(flat)
    end
    return Lightable(light)
end

--- Wheel notches as a positive (down) / negative (up) float; 0 when no rotation.
function WheelNotches(event)
    local rot = event and event.WheelRotation or 0
    if rot == 0 then
        return 0
    end
    local delta = event.WheelDelta
    if not delta or delta == 0 then
        delta = 120
    end
    return -rot / math.abs(delta)
end

--- Scrolls a list with the wheel wherever the mouse is over it: onWheel(up, notches, event) once a wheel event, up toward the list's top.
--- The wheel over a row's control goes to that control and then up through its parents, so the list's container
--- `area` takes it there itself (#521); a clear area under the rows takes it in the gaps, where nothing else is hit,
--- and passes it on to `area`. A control that uses the wheel itself returns true for it and keeps it.
function WheelArea(area, onWheel)
    area.HandleEvent = function(self, event)
        if event.Type == 'WheelRotation' then
            onWheel(event.WheelRotation > 0, WheelNotches(event), event)
            return true
        end
        return false
    end
    local gaps = HitArea(area, function(self, event)
        return false
    end)
    gaps.Depth:Set(function() return area.Depth() end) -- under the rows' own controls, above area's parent
    return gaps
end

function ClickSound()
    PlaySound(Sound({ Cue = 'UI_Menu_MouseDown_Sml', Bank = 'Interface' }))
end

function HoverSound()
    PlaySound(Sound({ Cue = 'UI_Menu_Rollover_Sml', Bank = 'Interface' }))
end

--- Centres `icon` and `text` in `button` as one piece, the text `gap` units after the icon.
function CenterPair(button, icon, text, gap)
    LayoutHelpers.AtVerticalCenterIn(icon, button)
    LayoutHelpers.AtVerticalCenterIn(text, button)
    icon.Left:Set(function()
        return button.Left() + math.floor((button.Width() - icon.Width() - Scale(gap) - text.Width()) / 2)
    end)
    text.Left:Set(function() return icon.Right() + Scale(gap) end)
end

--- A button. kind: 'primary' (cyan, bracketed), 'secondary' (bordered), 'ghost' (only on hover), 'danger'.
--- opts: icon, width (units; else it fits its label), height (default 34), size (text), caps (default for primary).
-- The buttons' colours in each look: Metal's primary is the glass button of the remastered game menu (its frame draws
-- it, MetalFrame below), Modern's is filled with the accent.
--- The label of a danger button on the redesign's red glass, as the game menu writes it.
local kRedGlassText = 'ffffb0a6'

-- wash, washLine: the light the mouse adds over the fill (Wash), which fades in and out; the fill itself stays.
local function ButtonStyles()
    if Look.Modern() then
        return {
            primary = { fill = Colors.accentDeep, wash = Colors.accentHover, line = Colors.clear, text = Look.OnAccent },
            secondary = { fill = Colors.raised, wash = '0effffff', line = Colors.line, washLine = Colors.lineStrong,
                text = Colors.text },
            ghost = { fill = Colors.clear, wash = Colors.raised, line = Colors.clear, text = Colors.muted,
                hoverText = Colors.text },
            danger = { fill = WithAlpha(Colors.bad, 0.12), wash = WithAlpha(Colors.bad, 0.12), line = Colors.clear,
                text = Colors.bad },
        }
    end
    return {
        primary = { fill = Colors.accentDeep, wash = WithAlpha(Colors.accent, 0.2), line = Colors.accent,
            washLine = 'ff' .. Look.Light.core, text = 'fff6f07c' },
        secondary = { fill = Colors.raised, wash = WithAlpha(Colors.accent, 0.13), line = Colors.line,
            washLine = WithAlpha(Colors.accent, 0.85), text = Colors.text },
        ghost = { fill = Colors.clear, wash = WithAlpha(Colors.accent, 0.11), line = Colors.clear, text = Colors.muted,
            hoverText = Colors.text },
        danger = { fill = Colors.raised, wash = WithAlpha(Colors.bad, 0.16), line = WithAlpha(Colors.bad, 0.6),
            washLine = WithAlpha(Colors.bad, 0.9), text = kRedGlassText },
    }
end

-- Metal's primary and danger buttons as the remastered game menu's glass button (remaster/frame.lua 'hbtn'), when
-- this engine draws it; nil otherwise.
local function MetalFrame(button, kind)
    if not Look.Metal() or (kind ~= 'primary' and kind ~= 'danger') or not rawget(_G, 'ScfaUi_Svg') then
        return nil
    end
    local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
    local base = kind == 'danger' and 'hbtn_red' or 'hbtn'
    local frame = Frame.Attach(button, base, Look.Skin(), 0)
    if frame then
        frame.base = base
    end
    return frame
end

function Button(parent, label, onClick, kind, opts)
    opts = opts or {}
    kind = kind or 'secondary'
    local style = ButtonStyles()[kind]
    local caps = opts.caps
    if caps == nil then
        caps = kind == 'primary' and not Look.Metal()
    end
    local button = Panel(parent, style.fill, style.line, 'button')
    local frame = MetalFrame(button, kind)
    -- What the mouse lights, over the fill and under the label: the glass frame's lit state, or a wash of the look.
    local light = nil
    if frame then
        -- the frame draws the button; the panel stays clear
        style = { fill = Colors.clear, line = Colors.clear, text = style.text }
        button:SetColors(Colors.clear, Colors.clear)
        local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
        local over = Group(button)
        LayoutHelpers.FillParent(over, button)
        SizeFromEdges(over)
        over.Depth:Set(function() return button.Depth() end)
        if Frame.Attach(over, frame.base .. '_over', Look.Skin(), 0) then
            light = Lightable(over)
        else
            over:Destroy()
        end
    else
        light = Wash(button, style.wash, style.washLine)
    end
    local text = nil
    if label ~= '' then
        if frame then
            -- the game menu's labels: the title face, a little larger
            text = UIUtil.CreateText(button, label, (opts.size or 13) + 2, Fonts.title)
            text:SetColor(style.text)
            text:DisableHitTest()
        else
            text = Text(button, caps and Upper(label) or label, opts.size or 13, style.text, kind == 'primary')
        end
    end
    local icon = opts.icon and Icon(button, opts.icon, 16, style.text) or nil
    LayoutHelpers.SetHeight(button, opts.height or 34)
    if text and icon then
        CenterPair(button, icon, text, 8)
    elseif text then
        LayoutHelpers.AtCenterIn(text, button)
    elseif icon then
        LayoutHelpers.AtCenterIn(icon, button)
    end
    if opts.width then
        LayoutHelpers.SetWidth(button, opts.width)
    else
        button.Width:Set(function()
            local w = Scale(32)
            if text then w = w + text.Width() end
            if icon then w = w + icon.Width() + (text and Scale(8) or 0) end
            return w
        end)
    end
    if kind == 'primary' and not frame and Look.Metal() then
        if Look.Shaped() then
            button:SetLit(true) -- without the glass frame: its outline lit
        else
            button.brackets = Brackets(button, Colors.text, false, 8)
        end
    end
    button.enabled = true
    button.text = text
    button.face = frame and Fonts.title or kind == 'primary' and Fonts.bold or Fonts.body -- its label's
    button.icon = icon
    button.frame = frame
    -- `ease`: the mouse came or went, so the light fades; any other paint puts it where it belongs at once.
    local function Paint(over, ease)
        local textColor = style.text
        over = over and button.enabled and true or false
        button.over = over
        if frame then
            if not light then
                frame:Set(frame.base .. (over and '_over' or ''))
            end
            -- Hide the glowing glass frame when disabled so disabled primary/danger buttons read unmistakably flat.
            frame:Show(button.enabled and not button:IsHidden())
            button:SetAlpha(1, true)
        end
        if light then
            light:Light(over, not ease)
        end
        -- on RepaintAll's list while lit, or while a disabled glass frame must stay hidden across parent :Show()
        if over or (frame and not button.enabled) then
            Paintable(button)
        elseif not button.brackets then
            Unpaintable(button)
        end
        if not button.enabled then
            if frame then
                button:SetColors(Colors.raised, Colors.line)
            else
                button:SetColors(kind == 'primary' and Colors.raised or style.fill,
                    kind == 'primary' and Colors.line or style.line)
            end
            textColor = Colors.subtle
        else
            button:SetColors(style.fill, style.line)
            if over and style.hoverText then
                textColor = style.hoverText
            end
        end
        if text then
            SetColor(text, textColor)
        end
        if icon then
            icon:SetIcon(opts.icon, textColor)
        end
        if button.brackets then
            -- A child shown under a hidden parent still draws: only while the button itself shows.
            for _, bracket in button.brackets do
                SetVisible(bracket, button.enabled and not button:IsHidden())
            end
        end
    end
    button.SetEnabled = function(self, enabled)
        if self.enabled ~= enabled then
            self.enabled = enabled
            Paint(false)
            if enabled and self.onDisabledHover then
                self.onDisabledHover(false) -- a tip saying why it was greyed goes with the grey
            end
        end
    end
    button.Paint = function(self, over)
        Paint(over)
    end
    --- Another light under the mouse in place of the button's own (a Lightable, or nil for none): whoever draws the
    --- button differently brings the light that fits (the lobby's glass buttons: their lit frame).
    button.SetLight = function(self, other)
        if light and light ~= other then
            light:Destroy()
        end
        light = other
        Paint(false)
    end
    --- Something else draws the button as dark glass now, in place of its own fill (the lobby's buttons, roomview.lua
    --- GlassButton): a label made for a fill of the accent, Modern's primary, is light there, and Modern's red one of a
    --- way out is the light red the red glass has in the game menu.
    button.OnGlass = function(self)
        if style.text == Look.OnAccent then
            style.text = Colors.text
            Paint(false)
        elseif kind == 'danger' and style.text == Colors.bad then
            style.text = kRedGlassText
            Paint(false)
        end
    end
    if button.brackets then
        Paintable(button)
    end
    button.SetLabel = function(self, newLabel)
        if text then
            SetText(text, caps and Upper(newLabel) or newLabel)
        end
    end
    --- Another icon of the set (a button made with one).
    button.SetIconName = function(self, name)
        if icon and opts.icon ~= name then
            opts.icon = name
            Paint(false)
        end
    end
    --- Busy: the work the button started runs on (a search, a download, a game starting). Its dots take the icon's
    --- place (or sit at its right edge), clicks wait, and the rest of the screen stays usable.
    button.SetBusy = function(self, busy)
        busy = busy and true or false
        if self.busy == busy then
            return
        end
        self.busy = busy
        if busy and not self.loader then
            self.loader = Loader(self, style.text, true)
            if icon then
                self.loader.Left:Set(function() return icon.Left() + math.floor((icon.Width() - self.loader.Width()) / 2) end)
            else
                self.loader.Right:Set(function() return self.Right() - Scale(10) end)
            end
            LayoutHelpers.AtVerticalCenterIn(self.loader, self)
        end
        if self.loader then
            SetVisible(self.loader, busy)
            self.loader:SetNeedsFrameUpdate(busy)
        end
        if icon then
            SetVisible(icon, not busy)
        end
    end
    button.onClick = onClick -- what a click runs (the launcher's test walk presses buttons with it)
    HitArea(button, function(self, event)
        if not button.enabled then
            -- A greyed button can still say why (onDisabledHover(true) on enter, (false) on exit), as a choice does.
            if button.onDisabledHover and event.Type == 'MouseEnter' then
                button.onDisabledHover(true)
            elseif button.onDisabledHover and event.Type == 'MouseExit' then
                button.onDisabledHover(false)
            end
            return false
        end
        if event.Type == 'MouseEnter' then
            Paint(true, true)
            if button.onHover then button.onHover(true) end -- an icon-only button names itself in a tip
        elseif event.Type == 'MouseExit' then
            Paint(false, true)
            if button.onHover then button.onHover(false) end
        elseif event.Type == 'ButtonPress' and event.Modifiers.Left and button.busy then
            return true -- its work runs on; a second press would start it again
        elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
            ClickSound()
            -- The press is felt before whatever the click opens: the button dips and springs back.
            Press(button)
            onClick(button)
            return true
        end
        return false
    end)
    return button
end

--- Text wrapped onto as many lines as it needs between the control's Left and Right (the caller sets both, and Top);
--- its Height follows the lines. :SetText(text[, color]).
function Paragraph(parent, size, color)
    local para = Group(parent)
    para:DisableHitTest()
    para.Width:Set(function() return para.Right() - para.Left() end)
    para.Height:Set(1)
    para.lines = {}
    para.color = color or Colors.text
    local lineHeight = size + 4
    para.SetText = function(self, text, newColor)
        self.color = newColor or self.color
        local probe = self.lines[1]
        if not probe then
            -- The first line measures the text too; placed now, as an empty paragraph still draws it.
            probe = Text(self, '', size, self.color)
            probe.Left:Set(self.Left)
            probe.Top:Set(self.Top)
            self.lines[1] = probe
        end
        local wrapped = {}
        self.text = text
        if text and text ~= '' then
            wrapped = import('/lua/maui/text.lua').WrapText(text, math.max(Scale(40), self.Width()), function(piece)
                return probe:GetStringAdvance(piece)
            end)
        end
        -- maxLines (optional): the lines there is room for; the last one ends in "..." when the text goes on (`cut`).
        self.cut = self.maxLines and table.getn(wrapped) > self.maxLines or false
        if self.cut then
            local last = wrapped[self.maxLines]
            while last ~= '' and probe:GetStringAdvance(last .. '...') > self.Width() do
                last = string.gsub(last, '[%z\1-\127\192-\253][\128-\191]*$', '') -- a whole character
            end
            wrapped[self.maxLines] = last .. '...'
            while table.getn(wrapped) > self.maxLines do
                table.remove(wrapped)
            end
        end
        for i, line in wrapped do
            local label = self.lines[i]
            if not label then
                label = Text(self, '', size, self.color)
                self.lines[i] = label
            end
            local row = i - 1
            if self.centered then
                local advance = label:GetStringAdvance(line)
                label.Left:Set(function() return self.Left() + math.max(0, math.floor((self.Width() - advance) / 2)) end)
            else
                label.Left:Set(self.Left)
            end
            label.Top:Set(function() return self.Top() + Scale(row * lineHeight) end)
            SetText(label, line)
            SetColor(label, self.color)
        end
        for i = table.getn(wrapped) + 1, table.getn(self.lines) do
            SetText(self.lines[i], '')
        end
        self.Height:Set(Scale(math.max(1, table.getn(wrapped)) * lineHeight))
    end
    return para
end

--- A hint over everything else under `parent` (a dialog's panel): :Say(text, color, anchor) shows it wrapped to
--- `width` units under the anchor (above it when there is no room below), :Quiet() hides it. `byTap`: taps show and
--- hide it, not the pointer's hover. Without a width it is a name's: as wide as that, and above the anchor (under it
--- when there is no room above), as under a small one the mouse's arrow would lie over so short a text.
function Tip(parent, width, byTap)
    local tip = Panel(parent, Look.Modern() and 'fa0c1318' or 'ff04080a', Colors.lineStrong, 'pop')
    tip.Depth:Set(function() return parent.Depth() + 400 end)
    LayoutHelpers.SetWidth(tip, width or 0)
    local text = Paragraph(tip, 12, Colors.text)
    text.Left:Set(function() return tip.Left() + Scale(10) end)
    text.Right:Set(function() return tip.Right() - Scale(10) end)
    text.Top:Set(function() return tip.Top() + Scale(8) end)
    tip.Height:Set(function() return text.Height() + Scale(16) end)
    LayoutHelpers.AtLeftTopIn(tip, parent, 0, 0)
    tip:DisableHitTest(true)
    tip.Say = function(self, words, color, anchor)
        SetVisible(self, true)
        text:SetText(words, color or Colors.text)
        if not width then
            -- Its first line measures the text; a pixel more, as WrapText wraps a word that ends right at the edge.
            self.Width:Set(math.ceil(text.lines[1]:GetStringAdvance(words)) + 1 + 2 * Scale(10))
            text:SetText(words)
        end
        local frame = GetFrame(0)
        self.Left:Set(math.max(frame.Left(), math.min(anchor.Left(), frame.Right() - self.Width())))
        local above, below = anchor.Top() - Scale(6) - self.Height(), anchor.Bottom() + Scale(6)
        if width then
            self.Top:Set(below + self.Height() <= frame.Bottom() and below or above)
        else
            self.Top:Set(above >= frame.Top() and above or below)
        end
        self:DisableHitTest(true)
    end
    -- Hidden until said, also after a Show on an ancestor.
    tip.Paint = function(self)
        if not self.saying then
            SetVisible(self, false)
        end
    end
    local say = tip.Say
    -- A touch screen keeps a hover tip that a finger held on the screen until the next finger (core/touchtips.lua).
    local touchTips = not byTap and import('/scfa/modules/lua/ui/core/touchtips.lua')
    if touchTips then
        touchTips.Watch(tip)
    end
    tip.Say = function(self, words, color, anchor)
        self.saying = true
        say(self, words, color, anchor)
        if touchTips then
            touchTips.Shows(self)
        end
    end
    tip.Quiet = function(self)
        self.saying = false
        SetVisible(self, false)
        if touchTips then
            touchTips.Goes(self)
        end
    end
    Paintable(tip)
    SetVisible(tip, false)
    return tip
end

--- Three dots that pulse one after the other: something is on its way. They only move while shown.
function Loader(parent, color, small)
    local loader = Group(parent)
    loader:DisableHitTest()
    -- small: in a button, where its icon is (Button's SetBusy)
    local size, gap = small and 5 or 8, small and 8 or 18
    LayoutHelpers.SetDimensions(loader, size + 2 * gap, size + 2)
    local dots = {}
    for i = 1, 3 do
        local dot = Dot(loader, size, color or Colors.accent)
        LayoutHelpers.AtLeftIn(dot, loader, (i - 1) * gap)
        LayoutHelpers.AtVerticalCenterIn(dot, loader)
        dots[i] = dot
    end
    loader.time = 0
    loader:SetNeedsFrameUpdate(true)
    loader.OnFrame = function(self, delta)
        self.time = self.time + delta
        for i, dot in dots do
            -- Each dot brightens for a third of a 1.2 s cycle, the next one a third later.
            local phase = math.mod(self.time / 1.2 - (i - 1) / 3 + 1, 1)
            dot:SetAlpha(phase < 0.5 and (0.3 + 1.4 * phase) or (1.0 - 1.4 * (phase - 0.5)))
        end
    end
    return loader
end

--- A small tag: square, bordered and lettered in one colour. solid: on the page's dark colour, for a tag over a
--- picture (a map's thumbnail), where the see-through one can't be read.
function Tag(parent, text, color, solid)
    local function Fill(of)
        return solid and WithAlpha(Colors.page, 0.94) or WithAlpha(of, 0.08)
    end
    local tag = Panel(parent, Fill(color), WithAlpha(color, 0.6), 'tag')
    local label = Text(tag, Upper(text), 10, color, true)
    LayoutHelpers.AtCenterIn(label, tag)
    tag.Width:Set(function() return label.Width() + Scale(12) end)
    LayoutHelpers.SetHeight(tag, 18)
    -- room (optional): the width the tag may take; its text steps down from 10 to 8 points to fit, as a list's
    -- column of tags does at 1600x900 ('SIGN-UP OPEN').
    tag.SetTag = function(self, newText, newColor, room)
        local shown = Upper(newText)
        SetText(label, shown)
        SetColor(label, newColor)
        self:SetColors(Fill(newColor), WithAlpha(newColor, 0.6))
        local fit = room and (shown .. '|' .. room) or nil
        if fit ~= self.fitFor then
            self.fitFor = fit
            for _, size in { 10, 9, 8 } do
                label:SetFont(Fonts.bold, size)
                if not room or label:GetStringAdvance(shown) + Scale(12) <= room then
                    break
                end
            end
        end
    end
    return tag
end

local textEdits = setmetatable({}, { __mode = 'k' }) -- every TextField's edit, for ReleaseTextFields

--- No text field keeps the keyboard or its caret. Another control taking the keyboard leaves an edit's caret drawn
--- (the engine tells the edit only OnKeyboardFocusChange, which it also gets when it takes the keyboard again), and
--- the caret is drawn at its own alpha, so it showed over the battle after the launcher faded away.
function ReleaseTextFields()
    for edit in textEdits do
        if pcall(edit.IsHidden, edit) then
            edit:AbandonFocus()
        end
    end
end

--- A one-line text field with a hint and an optional icon at its start. :OnChange(fn) is told each new text.
function TextField(parent, width, hint, iconName, maxChars)
    local field = Panel(parent, Colors.field, Colors.line, 'field')
    LayoutHelpers.SetDimensions(field, width, 34)
    -- a place of its own while the edit is set up, which reads the edit's width: the parent may have no place yet
    field.Left:Set(0)
    field.Top:Set(0)
    local start = 10
    if iconName then
        local icon = Icon(field, iconName, 16, Colors.subtle)
        LayoutHelpers.AtLeftIn(icon, field, 10)
        LayoutHelpers.AtVerticalCenterIn(icon, field)
        start = 34
    end
    local edit = Edit(field)
    LayoutHelpers.AtLeftIn(edit, field, start)
    LayoutHelpers.AtRightIn(edit, field, 10)
    LayoutHelpers.AtVerticalCenterIn(edit, field)
    edit.Height:Set(function() return edit:GetFontHeight() end)
    UIUtil.SetupEditStd(edit, Colors.text, '00000000', Colors.text, WithAlpha(Colors.accent, 0.35), Fonts.body, 14, maxChars or 60)
    textEdits[edit] = true
    local hintText = Text(field, hint or '', 13, Colors.subtle)
    LayoutHelpers.AtLeftIn(hintText, field, start)
    LayoutHelpers.AtVerticalCenterIn(hintText, field)
    field.edit = edit
    local changed = function() end
    field.OnChange = function(self, fn)
        changed = fn
    end
    field.Refresh = function(self)
        SetVisible(hintText, edit:GetText() == '')
    end
    field.SetHint = function(self, text)
        SetText(hintText, text)
    end
    --- Names the shortcut that takes the keys to this field, at its end while it is empty. `down()`: whether it is
    --- held, asked each frame, so the player's own key bindings stay as they are.
    field.SetShortcut = function(self, name, down)
        local key = Text(field, name, 11, Colors.subtle)
        LayoutHelpers.AtRightIn(key, field, 10)
        LayoutHelpers.AtVerticalCenterIn(key, field)
        local refresh, held = field.Refresh, false
        field.Refresh = function(self)
            refresh(self)
            SetVisible(key, edit:GetText() == '')
        end
        field:SetNeedsFrameUpdate(true)
        field.OnFrame = function(self)
            local now = down()
            if now and not held and not field:IsHidden() then
                edit:AcquireFocus()
            end
            held = now
        end
        field:Refresh()
    end
    edit.OnTextChanged = function(self, newText, oldText)
        field:Refresh()
        changed(newText)
    end
    -- Esc clears the field, and in an empty one closes the dialog at once, as a phone's Back does in any; on a page the
    -- field just lets go of the keys.
    edit.OnEscPressed = function(self, text)
        return (text == '' or Touch()) and import('/scfa/modules/lua/ui/launcher/widgets.lua').CloseNewest()
    end
    local area = HitArea(field, function(self, event)
        if event.Type == 'ButtonPress' then
            edit:AcquireFocus()
            return true
        end
        return false
    end)
    area.Depth:Set(function() return field.Depth() + 1 end)
    edit.Depth:Set(function() return field.Depth() + 5 end)
    LayoutHelpers.AtLeftTopIn(field, parent, 0, 0) -- until the caller places it
    return field
end

--- A checkbox with its label, as a filter. onToggle(self) after the change; :SetOn(on).
function Checkbox(parent, label, onToggle)
    local row = Group(parent)
    local box = Panel(row, Colors.field, Colors.lineStrong, 'box')
    local size = Touch() and 20 or 16
    LayoutHelpers.SetDimensions(box, size, size)
    LayoutHelpers.AtLeftIn(box, row, 0)
    LayoutHelpers.AtVerticalCenterIn(box, row)
    local check = Tick(box, size, size * 0.75, Colors.page, 2.6)
    local text = Text(row, label, 13, Colors.muted)
    LayoutHelpers.AtVerticalCenterIn(text, row)
    text.Left:Set(function() return box.Right() + Scale(8) end)
    LayoutHelpers.SetHeight(row, 34)
    -- Box, gap and label: not from Left, so a caller may place the checkbox by its right edge.
    row.Width:Set(function() return Scale(size + 12) + text.Width() end)
    row.box = box -- its pieces, for tests
    row.check = check
    row.label = label
    row.on = false
    row.onToggle = onToggle -- what a click runs (tests toggle with it)
    row.Paint = function(self, over)
        box:SetColors(self.on and Colors.accent or Colors.field, (self.on or over) and Colors.accent or Colors.lineStrong)
        SetVisible(check, self.on)
        SetColor(text, (self.on or over) and Colors.text or Colors.muted)
    end
    row.SetOn = function(self, on)
        self.on = on and true or false
        self:Paint(false)
    end
    Paintable(row)
    HitArea(row, function(self, event)
        if event.Type == 'MouseEnter' then
            row:Paint(true)
        elseif event.Type == 'MouseExit' then
            row:Paint(false)
        elseif (event.Type == 'ButtonPress' or event.Type == 'ButtonDClick') and event.Modifiers.Left then
            ClickSound()
            row.on = not row.on
            onToggle(row)
            row:Paint(true)
            return true
        end
        return false
    end)
    row:Paint(false)
    return row
end

--- One cell of a choice (featured mod, who sees it): selected in cyan. opts.enabled false greys it.
function Choice(parent, label, width, onPick)
    local choice = Panel(parent, Colors.field, Colors.line, 'choice')
    LayoutHelpers.SetDimensions(choice, width, 32)
    local text = Text(choice, label, 13, Colors.muted)
    LayoutHelpers.AtCenterIn(text, choice)
    choice.selected = false
    choice.enabled = true
    choice.onPick = onPick -- what a click runs (the launcher's test walk picks with it)
    choice.text = text -- its label (SetText to change it)
    choice.Paint = function(self, over)
        self:SetLit(self.selected and Look.Metal())
        if self.selected and Look.Modern() then
            self:SetColors(Colors.accent, Colors.accent)
            SetColor(text, Look.OnAccent)
        elseif self.selected then
            self:SetColors(Colors.selected, Colors.accent)
            SetColor(text, Colors.text)
        elseif not self.enabled then
            self:SetColors(Colors.field, Colors.line)
            SetColor(text, Colors.subtle)
        else
            self:SetColors(over and HoverOn(Colors.field) or Colors.field, over and Colors.lineStrong or Colors.line)
            SetColor(text, over and Colors.text or Colors.muted)
        end
    end
    HitArea(choice, function(self, event)
        if not choice.enabled then
            -- A greyed choice can still say why (onDisabledHover(true) on enter, (false) on exit).
            if choice.onDisabledHover and event.Type == 'MouseEnter' then
                choice.onDisabledHover(true)
            elseif choice.onDisabledHover and event.Type == 'MouseExit' then
                choice.onDisabledHover(false)
            end
            return false
        end
        if event.Type == 'MouseEnter' then
            choice:Paint(true)
        elseif event.Type == 'MouseExit' then
            choice:Paint(false)
        elseif (event.Type == 'ButtonPress' or event.Type == 'ButtonDClick') and event.Modifiers.Left then
            ClickSound()
            onPick(choice)
            return true
        end
        return false
    end)
    choice:Paint(false)
    return choice
end

--- A login's colour for its avatar: one of eight, the same for the same name.
function NameColor(name)
    local hash = 0
    for i = 1, string.len(name or '') do
        hash = math.mod(hash * 31 + string.byte(name, i), 997)
    end
    return TeamColors[math.mod(hash, 8) + 1]
end

--- A round avatar with the login's first letter. :SetLogin(login).
function Avatar(parent, login, size)
    local avatar = Dot(parent, size, WithAlpha(NameColor(login), 0.35))
    local letter = Text(parent, '', math.floor(size * 0.5), Colors.text, true)
    LayoutHelpers.AtCenterIn(letter, avatar)
    letter.Depth:Set(function() return avatar.Depth() + 1 end)
    avatar.SetLogin = function(self, newLogin)
        newLogin = newLogin or ''
        self:SetDotColor(WithAlpha(NameColor(newLogin), 0.35))
        SetText(letter, newLogin ~= '' and Upper(Lang.Characters(newLogin)[1]) or '?')
    end
    avatar:SetLogin(login)
    avatar.letter = letter
    return avatar
end
