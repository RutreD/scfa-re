-- Panels of the engine's interface drawn at any size: each frame is one picture drawn from the design at the control's
-- size (vector.lua). With an engine that can't draw it, Attach returns nil and the caller draws its plain look.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')

local kUnits = 0.8 -- the design's pixels are screen pixels at UI scale 1.25
function Faction(skin)
    if skin == 'cybran' or skin == 'aeon' or skin == 'seraphim' then
        return skin
    end
    return 'uef'
end

--- Whether frame `name` can be drawn.
--- FAF's /lua/ui/game/replay_timeline.lua calls this too (issue #712): keep its arguments and result.
function Has(name, skin)
    return Vector.Has(name)
end

-- Frame `name` as one vector picture over `control` and its padding, drawn again when its pixel size has changed and
-- then held still a moment (a growing panel is stretched meanwhile).
local function AttachVector(control, name, skin, depth)
    local frame = { name = name, skin = skin }
    local UseSvg -- the picture drawn from SVG, below; also where shapes stop being drawable
    local cell = Bitmap(control)
    cell:DisableHitTest()
    local function ControlScale()
        return rawget(control, 'KeptScale') or LayoutHelpers.GetPixelScaleFactor()
    end
    local function ControlPx()
        return kUnits * ControlScale()
    end
    local function GlobalShapeScale()
        local get = rawget(_G, 'ScfaUi_ShapeScale')
        local value = get and get()
        return type(value) == 'number' and value > 0 and value or nil
    end
    local function Pad(side)
        local l, t, r, b = Vector.Pad(frame.name)
        return ({ l, t, r, b })[side] * ControlPx()
    end
    cell.Left:Set(function() return math.floor(control.Left() - Pad(1)) end)
    cell.Top:Set(function() return math.floor(control.Top() - Pad(2)) end)
    cell.Width:Set(function() return math.floor(control.Left() + control.Width() + Pad(3)) - cell.Left() end)
    cell.Height:Set(function() return math.floor(control.Top() + control.Height() + Pad(4)) - cell.Top() end)
    cell.Depth:Set(function() return control.Depth() + (depth or 0) end)
    frame.cells = { { bitmap = cell, row = 0, column = 0 } }
    -- the world behind the frame's glass is blurred (backdrop.lua); the name is read each frame, as :Set changes it
    import('/scfa/modules/lua/ui/remaster/backdrop.lua').Add(cell, function(w, h)
        local l, t, r, b = Vector.Pad(frame.name)
        local glass = Vector.GlassOf(frame.name, w - l - r, h - t - b)
        if not glass then
            return nil
        end
        local out = {}
        for _, g in glass do
            table.insert(out, { g[1] + l, g[2] + t, g[3], g[4], g[5] })
        end
        return out
    end)
    -- Where the renderer draws vector shapes, the frame is layers on this one bitmap: they follow the control by
    -- their own anchors and the UI scale by ScfaUi_ShapeScale, so they are set again only for a new name, faction or
    -- (for frames that grow with their control) width. Elsewhere it is a picture drawn from SVG. When the renderer
    -- stops drawing shapes the engine calls OnShapesUnavailable and the picture takes over; when it draws them again
    -- (the GPU interface pass back on) the frame goes back to shapes.
    local drawn, pending, still = nil, nil, 0
    local shapesWidth = nil
    local shapesGlobalScale = nil
    local sized = Vector.ShapesFollowWidth(name)
    local function Key()
        return frame.name .. '|' .. cell.Width() .. 'x' .. cell.Height() .. '|' .. ControlPx()
    end
    local function Redraw(key)
        local path = Vector.Draw(frame.name, frame.skin, cell.Width(), cell.Height(), ControlPx())
        if path then
            cell:SetTexture(path)
            drawn = key
        end
    end
    local function ApplyShapes()
        -- the size matters only to frames that grow with their control, and may not be laid out yet
        local scale = ControlScale()
        local px = kUnits * scale
        local okw, w = pcall(control.Width)
        local okh, h = pcall(control.Height)
        shapesWidth = okw and w or nil
        local globalShape = GlobalShapeScale()
        shapesGlobalScale = globalShape
        local shapeScale = globalShape and (kUnits * scale / globalShape) or kUnits
        local layers = Vector.ShapesOf(frame.name, frame.skin, (okw and w or 0) / px, (okh and h or 0) / px)
        if layers then
            cell:SetShapes(layers, shapeScale)
        end
    end
    local function NeedsFrameUpdate()
        local fitted = rawget(control, 'KeptScale') ~= nil or
            (shapesGlobalScale ~= nil and math.abs(ControlScale() - shapesGlobalScale) > 0.0001)
        return sized or fitted
    end
    local function UseShapes()
        frame.svg = false
        ApplyShapes()
        -- per frame only to follow the width, or to keep a fitted dialog's shapes locked if global shape scale changes
        cell:SetNeedsFrameUpdate(NeedsFrameUpdate())
    end
    UseSvg = function()
        if frame.svg == false then
            cell:SetShapes(nil) -- only a frame that had shapes (frame.svg is nil until the first choice)
        end
        frame.svg = true
        cell:SetNeedsFrameUpdate(true)
        -- at once, so the frame never shows blank; a control not laid out yet is drawn by OnFrame
        local ok, key = pcall(Key)
        if ok then
            Redraw(key)
        end
    end
    cell.OnShapesUnavailable = function(self)
        -- tried again only after the renderer stopped drawing shapes and started again, or it would fail each frame
        frame.failed = true
        UseSvg()
    end
    cell.OnFrame = function(self, delta)
        if not frame.svg then
            local okw, w = pcall(control.Width)
            local curGlobal = GlobalShapeScale()
            local scaleMoved = rawget(control, 'KeptScale') ~= nil and curGlobal ~= shapesGlobalScale
            if (sized and okw and w ~= shapesWidth) or scaleMoved then
                ApplyShapes()
            end
            return
        end
        if not Vector.HasShapes(frame.name) then
            frame.failed = nil
        elseif not frame.failed then
            UseShapes()
            return
        end
        local key = Key()
        if key == drawn then
            pending = nil
            return
        end
        if not drawn then
            Redraw(key)
        elseif key ~= pending then
            pending, still = key, 0
        else
            still = still + (delta or 0)
            if still >= 0.12 then
                Redraw(key)
            end
        end
    end
    local function Refresh()
        if frame.svg then Redraw(Key()) else ApplyShapes() end
    end
    import('/scfa/modules/lua/ui/remaster/glasslevel.lua').Watch(cell, Refresh)
    frame.Set = function(self, other)
        if other == self.name or not Vector.Has(other) then
            return
        end
        self.name = other
        sized = Vector.ShapesFollowWidth(other)
        if not frame.svg and not Vector.HasShapes(other) then
            UseSvg()
        else
            Refresh()
            if not frame.svg then cell:SetNeedsFrameUpdate(NeedsFrameUpdate()) end
        end
    end
    frame.SetSkin = function(self, skinName)
        if skinName ~= self.skin then
            self.skin = skinName
            Refresh()
        end
    end
    frame.Show = function(self, shown)
        if shown then cell:Show() else cell:Hide() end
    end
    frame.Destroy = function(self)
        cell:Destroy()
        self.cells = {}
    end
    if Vector.HasShapes(name) then
        UseShapes()
    else
        UseSvg()
    end
    return frame
end

--- Lays frame `name` around `control`, `depth` above it (negative: below its other children). Returns the frame
--- (:Set(name) swaps to another frame, :Destroy()), or nil when it can't be drawn.
--- FAF's /lua/ui/game/replay_timeline.lua calls this too (issue #712): keep its arguments and result.
function Attach(control, name, skin, depth)
    return Vector.Has(name) and AttachVector(control, name, skin, depth) or nil
end
