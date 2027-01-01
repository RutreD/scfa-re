-- Remastered UI look (Options > Interface): the battle panels' plates, brackets and edge clamps drawn as vector
-- pictures from the design (vector.lua) instead of textures. While the
-- option is on and the engine draws SVG, a plate texture the game sets on a bitmap (/game/<folder>/... below) is
-- swapped for a clear one of the same size, so the game's layout keeps every size and place, and the pieces of one
-- plate under one parent are drawn as one picture over the rectangle they cover, at its pixel size. The game's own
-- texture comes back when the option is off. Called from the Bitmap hook (/scfa/lua/maui/bitmap.lua).

local Remaster = import('/scfa/modules/lua/ui/remaster/remaster.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Backdrop = import('/scfa/modules/lua/ui/remaster/backdrop.lua')
local GlassLevel = import('/scfa/modules/lua/ui/remaster/glasslevel.lua')

-- The plates by folder, or folder/file: the vector frame drawn for them, or false for a plate the design leaves out
-- (its picture is part of a neighbour's frame).
local Parts = {
    ['resource-panel/resources_panel_bmp.dds'] = 'c_economy',
    ['filter-ping-panel/filter-ping-panel02_bmp.dds'] = 'c_mfd',
    ['filter-ping-panel/bracket-left_bmp.dds'] = 'c_clamp_l',
    ['filter-ping-panel/bracket-energy-l_bmp.dds'] = false,
    ['options-panel'] = 'c_tabs',
    ['score-panel'] = 'c_score',
    ['unit-build-over-panel/build-over-back_bmp.dds'] = 'c_unit',
    ['unit-build-over-panel/bracket-unit_bmp.dds'] = 'c_clamp_u', -- its own: it overlaps the orders panel's
    ['orders-panel/order-panel_bmp.dds'] = 'c_orders',
    ['construct-panel/construct-panel_bmp_l.dds'] = 'c_build',
    ['construct-panel/construct-panel_bmp_m1.dds'] = 'c_build',
    ['construct-panel/construct-panel_bmp_m2.dds'] = 'c_build',
    ['construct-panel/construct-panel_bmp_m3.dds'] = 'c_build',
    ['construct-panel/construct-panel_bmp_r.dds'] = 'c_build',
    -- the Selection tab's plate (FAF's construction_mini.lua swaps these in; the right end stays the build tab's)
    ['construct-panel/construct-panel_s_bmp_l.dds'] = 'c_build',
    ['construct-panel/construct-panel_s_bmp_m.dds'] = 'c_build',
    ['construct-panel/que-panel_bmp_l.dds'] = false,
    ['construct-panel/que-panel_bmp_m.dds'] = false,
    ['construct-panel/que-panel_bmp_r.dds'] = false,
    ['c-q-e-panel/divider_bmp.dds'] = 'c_divider',
    ['filter-ping-list-panel'] = 'c_box',
    ['mini-map-brd'] = 'c_minimap',
    ['mini-map-glow-brd'] = false,
    ['drag-handle'] = false, -- a window's corner grab areas: the frame drawn here is the whole look
    ['bracket-left'] = 'c_clamp_l',
    ['bracket-right'] = 'c_clamp_r',
    ['bracket-left-energy'] = false,
    ['bracket-right-energy'] = false,
}

local kUnits = 0.8 -- the design's pixels are screen pixels at UI scale 1.25
local kTolerance = 2 -- pieces this close in screen pixels belong to one plate

-- modules read every frame, looked up once
local LayoutHelpers, UIUtil = nil, nil
local function Px()
    LayoutHelpers = LayoutHelpers or import('/lua/maui/layouthelpers.lua')
    return kUnits * LayoutHelpers.GetPixelScaleFactor()
end

-- The frame for a texture path: kind (a name, or false), folder; nil when it isn't a plate.
local function Part(texture)
    local _, _, folder, file = string.find(string.lower(texture), '/game/([^/]+)/([^/]+)$')
    if not folder then
        return nil
    end
    local kind = Parts[folder .. '/' .. file]
    if kind == nil then
        kind = Parts[folder]
    end
    return kind, folder
end

-- Clear textures by size, made once. GetTextureDimensions gives the size inside the picture's one-pixel border,
-- which the engine leaves out; the clear picture carries one too, so the bitmap keeps the game's size.
local blanks = {}
local function Blank(texture)
    local w, h = GetTextureDimensions(texture)
    if not w or not h or w < 1 or h < 1 then
        return nil
    end
    local key = w .. 'x' .. h
    if blanks[key] == nil then
        blanks[key] = ScfaUi_Svg(w + 2, h + 2, { '<svg xmlns="http://www.w3.org/2000/svg" width="' .. (w + 2) ..
            '" height="' .. (h + 2) .. '"/>' }) or false
    end
    return blanks[key] or nil
end

-- groups[kind]: every piece drawn as that frame, across the whole interface, and the pictures drawn for them. A
-- panel's pieces can sit under different parents (the tabs' upper and lower halves do), so a plate is the pieces that
-- touch, wherever they hang.
local groups = {}
local driver = nil

-- The engine leaves out the driver's frames while no piece has moved, faded or been shown or hidden, for this many at
-- most (ScfaUi_FrameOnChange, added in our engine implementation); what only Lua knows of wakes it.
local kQuiet = 15
local asked = nil -- what the engine was asked last: kQuiet, or 0 for every frame
local function Quiet(frames)
    local ask = rawget(_G, 'ScfaUi_FrameOnChange')
    if ask and driver and not IsDestroyed(driver) and asked ~= frames then
        asked = frames
        ask(driver, frames)
    end
end
local draws = {} -- pictures drawn per kind, for tests

-- The group's live pieces; the list is made again only when one has gone (nothing is allocated on a quiet frame).
local function Members(group)
    local members = group.members
    for _, control in members do
        if IsDestroyed(control) or rawget(control, '_scfaChrome') ~= group then
            local alive = {}
            for _, other in members do
                if not IsDestroyed(other) and rawget(other, '_scfaChrome') == group then
                    table.insert(alive, other)
                end
            end
            group.members = alive
            return alive
        end
    end
    return members
end

-- How much of a piece shows, 0 to 1: its alpha (the unit panel fades to 0 with nothing selected), or 0 when it or a
-- control above it is hidden (a panel hides its container, and a piece under it can keep its own flag clear).
local function Opacity(control)
    local at = control
    while at and not IsDestroyed(at) do
        if at:IsHidden() then
            return 0
        end
        at = at:GetParent()
    end
    if control.GetAlpha then
        local ok, alpha = pcall(control.GetAlpha, control)
        if ok and type(alpha) == 'number' then
            return alpha
        end
    end
    return 1
end

-- The plates of a group: rectangles of pieces that touch, merged, top to bottom; each keeps its first piece, whose
-- parent its picture hangs from. Edges, not sizes: a stretched strip keeps its texture's size and is placed by its
-- edges.
local function Edges(control)
    return control.Left(), control.Top(), control.Right(), control.Bottom(), control.Depth()
end

-- The part of the interface that a piece is drawn with (Follow), or nil.
local function PartOf(control)
    while control and not IsDestroyed(control) do
        local part = rawget(control, '_scfaPart')
        if part then
            return part
        end
        control = control:GetParent()
    end
    return nil
end

-- The plates in the group's own list, reused frame after frame, and how many there are this frame. The shown
-- pieces' edges and alpha are kept from the last frame: while none has changed, last frame's merged plates stand.
local kNoMembers = {}
local function Plates(group, members)
    local plates = group.plates
    if not plates then
        plates = {}
        group.plates = plates
    end
    local seen = group.seen
    if not seen then
        seen = {}
        group.seen = seen
    end
    local shown, changed = 0, false
    -- The engine reads every piece in one call (ScfaUi_Edges, added in our engine implementation); a piece gone or
    -- moved to another group makes the list again first. Without it, piece by piece below.
    local native = rawget(_G, 'ScfaUi_Edges')
    if native then
        -- a piece moved to another group or let go of its plate (Swap) makes the list again first
        if group.stale then
            group.stale = nil
            members = Members(group)
        end
        local gone
        changed, shown, gone = native(members, seen, '_scfaChrome', group)
        if gone > 0 then
            members = Members(group)
            changed, shown = native(members, seen, '_scfaChrome', group)
            changed = true
        end
        members = kNoMembers -- the loop below is the version without the engine's call
    end
    for _, control in members do
        -- a piece whose layout can't be read yet (its panel is still being laid out) waits for a later frame
        local ok, l, t, r, b, depth = pcall(Edges, control)
        local alpha = ok and Opacity(control) or 0
        if alpha > 0.01 then -- a hidden box (a closed list) is no part of a shown one beside it
            local at = shown * 7
            shown = shown + 1
            if seen[at + 1] ~= control or seen[at + 2] ~= l or seen[at + 3] ~= t or seen[at + 4] ~= r or
                seen[at + 5] ~= b or seen[at + 6] ~= depth or seen[at + 7] ~= alpha then
                seen[at + 1], seen[at + 2], seen[at + 3], seen[at + 4] = control, l, t, r
                seen[at + 5], seen[at + 6], seen[at + 7] = b, depth, alpha
                changed = true
            end
        end
    end
    if not changed and shown == group.seenCount and group.plateCount then
        return plates, group.plateCount, false
    end
    for k = shown * 7 + 1, (group.seenCount or 0) * 7 do
        seen[k] = nil -- no hold on a piece that has gone
    end
    group.seenCount = shown
    local n = 0
    for i = 0, shown - 1 do
        local at = i * 7
        n = n + 1
        local plate = plates[n]
        if not plate then
            plate = {}
            plates[n] = plate
        end
        plate.l, plate.t, plate.r, plate.b, plate.shown = seen[at + 2], seen[at + 3], seen[at + 4], seen[at + 5], true
        plate.alpha, plate.depth, plate.anchor = seen[at + 7], seen[at + 6], seen[at + 1]
        plate.part = PartOf(plate.anchor)
    end
    local merged = true
    while merged do
        merged = false
        for i = 1, n do
            for j = i + 1, n do
                local a, b = plates[i], plates[j]
                if a.part == b.part and a.l <= b.r + kTolerance and b.l <= a.r + kTolerance and
                    a.t <= b.b + kTolerance and b.t <= a.b + kTolerance then
                    a.l, a.t = math.min(a.l, b.l), math.min(a.t, b.t)
                    a.r, a.b = math.max(a.r, b.r), math.max(a.b, b.b)
                    a.shown = a.shown or b.shown
                    a.alpha = math.max(a.alpha, b.alpha)
                    a.depth = math.min(a.depth, b.depth)
                    -- the later ones move up one, in order; b's table goes to the end for the next frame
                    for k = j, n - 1 do
                        plates[k] = plates[k + 1]
                    end
                    plates[n] = b
                    n = n - 1
                    merged = true
                    break
                end
            end
            if merged then
                break
            end
        end
    end
    for k = n + 1, table.getn(plates) do
        plates[k].anchor = nil -- no hold on a piece that has gone
    end
    group.plateCount = n
    return plates, n, true
end

-- Set when a cell needs placing again although no plate moved (its shapes failed): every group places its cells on
-- the next frame.
local cellAsked = false

--- The picture of the plate that `control` is a piece of hangs in it from now on and goes where it is drawn: it is
--- given a place of its own as a part of the interface (`part`, /scfa/modules/lua/ui/hud/places.lua). Pieces that touch
--- in the layout make one plate only within one part then, as they are drawn apart.
function Follow(control, part)
    if rawget(control, '_scfaPart') == part then
        return
    end
    control._scfaGlides, control._scfaPart = true, part
    for _, group in groups do
        group.plateCount = nil -- merged anew
    end
    cellAsked = true
    Quiet(0)
end

-- One picture over a plate and its padding, drawn again when its size, scale or faction has changed and held for
-- a moment (a dragged or animated panel isn't drawn every frame).
local function Cell(anchor, parent)
    local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
    local cell = Bitmap(parent)
    cell:DisableHitTest()
    cell.Left:Set(0)
    cell.Top:Set(0)
    cell.Width:Set(1)
    cell.Height:Set(1)
    local entry = { bitmap = cell, parent = parent, drawn = nil, pending = nil, still = 0, shown = true }
    -- the renderer can't draw shape layers any more (renderer changed, GPU interface pass off): pictures again
    cell.OnShapesUnavailable = function(self)
        entry.noShapes = true
        entry.drawn = nil
        cellAsked = true
        Quiet(0)
    end
    return entry
end

-- The control a plate's picture hangs from, or nil while its piece or the piece's parent is being taken down (a
-- skin change rebuilds panels).
local function Holder(plate)
    if IsDestroyed(plate.anchor) then
        return nil
    end
    local parent = plate.anchor:GetParent()
    if not parent or IsDestroyed(parent) then
        return nil
    end
    return parent
end

local function Place(group, cell, plate, delta, skin)
    local px = Px()
    local l, t, r, b = Vector.Pad(group.kind)
    local left, top = math.floor(plate.l - l * px), math.floor(plate.t - t * px)
    local width, height = math.floor(plate.r + r * px) - left, math.floor(plate.b + b * px) - top
    local bitmap = cell.bitmap
    if bitmap.Left() ~= left then bitmap.Left:Set(left) end
    if bitmap.Top() ~= top then bitmap.Top:Set(top) end
    if bitmap.Width() ~= width then bitmap.Width:Set(width) end
    if bitmap.Height() ~= height then bitmap.Height:Set(height) end
    -- at its container's depth, under every control of the panel (FAF draws some plates above the panel's buttons)
    local depth = Holder(plate).Depth()
    if bitmap.Depth() ~= depth then bitmap.Depth:Set(depth) end
    local shown = plate.shown and Remaster.Enabled()
    if shown ~= cell.shown then
        cell.shown = shown
        if shown then bitmap:Show() else bitmap:Hide() end
    end
    -- fading with its panel
    if cell.alpha ~= plate.alpha then
        cell.alpha = plate.alpha
        bitmap:SetAlpha(plate.alpha)
    end
    -- Where the renderer draws vector shapes, the plate's frame is shape layers: they follow the cell's edges by
    -- themselves, so they are set again only when the faction, the scale or a size-bound frame's width changes.
    local shapes = Vector.HasShapes(group.kind)
    -- a plate whose shapes failed stays a picture while the renderer draws shapes (they would fail again); once it
    -- has stopped drawing them, the next time it starts they are tried again
    if cell.noShapes and not shapes then
        cell.noShapes = nil
    end
    if shapes and not cell.noShapes then
        local W, H = (plate.r - plate.l) / px, (plate.b - plate.t) / px
        -- compared field by field: no key string made every frame
        local follow = Vector.ShapesFollowWidth(group.kind)
        local glass = GlassLevel.Version()
        if cell.drawn ~= 'shapes' or cell.shapePx ~= px or cell.shapeSkin ~= skin or cell.shapeGlass ~= glass or
            (follow and (cell.shapeW ~= W or cell.shapeH ~= H)) then
            local layers = Vector.ShapesOf(group.kind, skin, W, H)
            if layers then
                bitmap:SetShapes(layers, kUnits)
                draws[group.kind] = (draws[group.kind] or 0) + 1
            end
            cell.drawn, cell.pending = 'shapes', nil
            cell.shapePx, cell.shapeSkin, cell.shapeW, cell.shapeH, cell.shapeGlass = px, skin, W, H, glass
        end
        return
    elseif cell.drawn == 'shapes' then
        bitmap:SetShapes(nil) -- the renderer no longer draws them: back to the picture
        cell.drawn = nil
    end
    local key = width .. 'x' .. height .. '|' .. px .. '|' .. skin .. '|' .. GlassLevel.Version()
    cell.since = (cell.since or 1) + (delta or 0)
    if key == cell.drawn then
        cell.pending = nil
        return
    end
    -- a size that changes once (a panel growing for the FPS graph) is drawn at once, else the old picture would show
    -- stretched to it for a moment; sizes changing frame after frame (an animation) are drawn once they rest
    if cell.drawn and cell.since < 0.12 then
        if key ~= cell.pending then
            cell.pending, cell.still = key, 0
            return true
        end
        cell.still = cell.still + (delta or 0)
        if cell.still < 0.12 then
            return true
        end
    end
    local path = Vector.Draw(group.kind, skin, width, height, px)
    if path then
        bitmap:SetTexture(path)
    end
    draws[group.kind] = (draws[group.kind] or 0) + 1
    cell.drawn, cell.pending, cell.since = key, nil, 0
end

-- One group's pictures follow its plates; a picture belongs to its plate's first piece.
local frameStamp = 0 -- counts frames: a cell not marked with this frame's has lost its plate
local function UpdateGroup(group, delta, skin, force)
    -- with ScfaUi_Edges the engine tells when a piece has gone (Swap when one has left); without it the list is
    -- checked here each frame
    local plates, count, fresh = Plates(group, rawget(_G, 'ScfaUi_Edges') and group.members or Members(group))
    -- Nothing the pictures follow has changed (no plate moved, faded or went, the same scale, faction, look and
    -- renderer, no picture waiting for its size to rest): they stay as placed. The time passes on to the next placing.
    local px, on, shapes = Px(), Remaster.Enabled(), Vector.HasShapes(group.kind)
    if not fresh and not force and not group.waiting and group.placedPx == px and group.placedSkin == skin and
        group.placedOn == on and group.placedShapes == shapes and group.placedGlass == GlassLevel.Version() then
        group.idle = (group.idle or 0) + (delta or 0)
        return
    end
    delta = (delta or 0) + (group.idle or 0)
    group.idle = 0
    group.placedPx = nil -- set again once every picture is placed
    local waiting = false
    for i = 1, count do
        local plate = plates[i]
        if Holder(plate) then
            local cell = group.cells[plate.anchor]
            -- beside the piece, or in it when the piece is a whole panel that glides (panelmotion.lua): with it then
            local parent = rawget(plate.anchor, '_scfaGlides') and plate.anchor or plate.anchor:GetParent()
            if cell and cell.parent ~= parent and not IsDestroyed(cell.bitmap) then
                cell.bitmap:Destroy()
                cell = nil
            end
            if not cell or IsDestroyed(cell.bitmap) then
                cell = Cell(plate.anchor, parent)
                group.cells[plate.anchor] = cell
                local l, t, r, b = Vector.Pad(group.kind)
                Backdrop.AddFrame(cell.bitmap, group.kind, l, t, r, b)
            end
            cell.used = frameStamp
            if Place(group, cell, plate, delta, skin) then
                waiting = true
            end
        end
    end
    group.waiting = waiting
    group.placedPx, group.placedSkin, group.placedOn, group.placedShapes = px, skin, on, shapes
    group.placedGlass = GlassLevel.Version()
    for anchor, cell in group.cells do
        if cell.used ~= frameStamp then
            if not IsDestroyed(cell.bitmap) then
                cell.bitmap:Destroy()
            end
            group.cells[anchor] = nil
        end
    end
end

local warned = {}
local function Update(delta)
    frameStamp = frameStamp + 1
    UIUtil = UIUtil or import('/lua/ui/uiutil.lua')
    local skin = UIUtil.GetCurrentSkinName()
    local force = cellAsked
    cellAsked = false
    local waiting = false
    for kind, group in groups do
        local ok, why = pcall(UpdateGroup, group, delta, skin, force)
        if not ok and not warned[kind] then
            warned[kind] = true
            WARN('scfa-re panel frame ' .. kind .. ': ' .. tostring(why))
        end
        waiting = waiting or group.waiting or not ok
    end
    -- a picture waiting for its size to rest counts the time: it needs every frame
    Quiet((waiting or cellAsked) and 0 or kQuiet)
end

-- The one frame driver for every group, on the root frame.
local function Drive()
    if driver and not IsDestroyed(driver) then
        return
    end
    local Control = import('/lua/maui/group.lua').Group
    driver = Control(GetFrame(0))
    driver:DisableHitTest()
    driver.Left:Set(0)
    driver.Top:Set(0)
    driver.Width:Set(1)
    driver.Height:Set(1)
    driver:SetNeedsFrameUpdate(true)
    asked = nil
    driver.OnFrame = function(self, delta)
        Update(delta)
    end
end

local function Group(kind)
    local group = groups[kind]
    if not group then
        group = { kind = kind, members = {}, cells = setmetatable({}, { __mode = 'k' }) }
        groups[kind] = group
    end
    Drive()
    return group
end

--- One line per plate (kind, rectangle, pieces) and the pictures drawn per kind, for tests.
function Describe()
    local lines = {}
    for kind, group in groups do
        local plates, count = Plates(group, Members(group))
        for i = 1, count do
            local plate = plates[i]
            table.insert(lines, string.format('%s [%d,%d to %d,%d] d%d shown %s', kind, plate.l, plate.t, plate.r,
                plate.b, plate.depth, tostring(plate.shown)))
        end
        table.insert(lines, string.format('%s pieces %d drawn %d', kind, table.getn(group.members), draws[kind] or 0))
    end
    return lines
end

--- The texture to draw on `control` in place of `texture`, or nil to keep it: a clear one while `texture` is a plate
--- drawn here; the control then belongs to its plate's picture until it is given a texture that isn't one.
-- A control's own drawing from the design (/scfa/svg/game/...svg, its colours those of the skin's faction), drawn at the
-- pixels it covers on the screen and laid out at the texture's size; nil when the design has none for it.
local drawings = {}
-- The design's mass and energy buttons are one size in all their states and factions; the game's are not.
local kSizes = { mass = { 72, 60 }, energy = { 56, 56 } }
local function DrawnSize(rest, texture)
    local _, _, button = string.find(rest, '^/game/resources/(%a+)_btn_%a+$')
    local size = button and kSizes[button]
    if size then
        return size[1], size[2]
    end
    return GetTextureDimensions(texture)
end
local function ControlPicture(texture)
    -- the path inside a skin's folder: /textures/ui/<skin>/game/...
    local _, _, rest = string.find(string.lower(texture), '/textures/ui/[^/]+(/.+)%.dds$')
    if not rest then
        return nil
    end
    local file = '/scfa/svg' .. rest .. '.svg'
    if drawings[file] == nil then
        drawings[file] = DiskGetFileInfo(file) and true or false
    end
    if not drawings[file] then
        return nil
    end
    local w, h = DrawnSize(rest, texture)
    if not w or not h or w < 1 or h < 1 then
        return nil
    end
    local skin = import('/lua/ui/uiutil.lua').GetCurrentSkinName()
    local faction = import('/scfa/modules/lua/ui/remaster/frame.lua').Faction(skin)
    local scale = import('/lua/maui/layouthelpers.lua').GetPixelScaleFactor()
    local pw, ph = math.max(1, math.floor(w * scale + 0.5)), math.max(1, math.floor(h * scale + 0.5))
    return ScfaUi_Svg(pw + 2, ph + 2, { { file = file, faction = faction, inset = 1 } }, w, h)
end

-- A ping's picture (pingart.lua) or a small sign's (signs.lua) at the pixels its texture covers, laid out at the texture's size; nil for others.
local pings = {}
local function PingPicture(texture)
    local Art = import('/scfa/modules/lua/ui/remaster/pingart.lua')
    if not Remaster.MapPings() and Art.IsPing(texture) then
        return nil
    end
    local skin = import('/lua/ui/uiutil.lua').GetCurrentSkinName() or 'uef'
    local scale = import('/lua/maui/layouthelpers.lua').GetPixelScaleFactor()
    local key = texture .. '|' .. skin .. '|' .. scale * import('/scfa/modules/lua/ui/uiscale.lua').PixelsPerUnit()
    if pings[key] ~= nil then
        return pings[key] or nil
    end
    local T = Vector.Palette(skin)
    local body = Art.Drawing(texture, T) or import('/scfa/modules/lua/ui/remaster/signs.lua').Drawing(texture, T)
    local w, h = GetTextureDimensions(texture)
    if not body or not w or not h or w < 1 or h < 1 then
        pings[key] = false
        return nil
    end
    local pw, ph = math.max(1, math.floor(w * scale + 0.5)), math.max(1, math.floor(h * scale + 0.5))
    local path = Vector.Paint(skin, pw, ph, pw / w, body, w, h)
    pings[key] = path or false
    return path
end

-- A piece no longer drawn as its group's frame; the group makes its list again on its next frame.
local function Leave(control, group)
    rawset(control, '_scfaChrome', nil)
    group.stale = true
    Quiet(0)
end

function Swap(control, texture)
    local kind, folder = Part(texture)
    local was = rawget(control, '_scfaChrome')
    if kind == nil and Remaster.Enabled() and rawget(_G, 'ScfaUi_Svg') then
        local drawn = PingPicture(texture) or ControlPicture(texture)
        if drawn then
            if was then
                Leave(control, was)
            end
            return drawn
        end
    end
    if kind == nil or not Remaster.Enabled() or not rawget(_G, 'ScfaUi_Svg') or not Vector.Has('c_economy') then
        if was then
            Leave(control, was)
        end
        return nil
    end
    local blank = Blank(texture)
    if not blank then
        return nil
    end
    if not kind then -- drawn as part of a neighbour's frame
        if was then
            Leave(control, was)
        end
        return blank
    end
    local group = Group(kind)
    if was ~= group then
        if was then
            was.stale = true
            Quiet(0)
        end
        rawset(control, '_scfaChrome', group)
        table.insert(group.members, control)
        Quiet(0)
    end
    return blank
end
