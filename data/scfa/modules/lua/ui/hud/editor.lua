-- Arranging the match's interface (Options > Interface > Arrange the interface): every part of FAF's HUD and of the touch
-- buttons gets a frame with its name over the running game, which the player drags to move the part and pulls at its
-- corner to change its size. The game goes on meanwhile; what is pressed here reaches neither it nor the map. A small
-- window in the middle, where FAF puts nothing, changes the size in steps, gives a part or all of them back to FAF's
-- layout, and ends it. places.lua has the parts and keeps their places.
--
-- A part moves with the mouse or a finger as it is dragged. Near FAF's own place and size it takes those, so that a part
-- can be put back by hand.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Dragger = import('/lua/maui/dragger.lua').Dragger
local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Places = import('/scfa/modules/lua/ui/hud/places.lua')
local Opened = import('/scfa/modules/lua/ui/griff/opened.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T
local C = Theme.Colors
local Scale = Theme.Scale

--- A frame's line, its corner that is pulled, and how near FAF's place a part takes it, in units.
local LINE, CORNER, NEAR = 2, 26, 8
--- One press on the size's buttons, and how near its own size a part takes that.
local STEP, NEAR_SIZE = 0.1, 0.04
--- How often the frames follow what their parts have become, in seconds.
local FOLLOW = 0.25

--- The map in the menus (StillMap): Seton's Clutch, of the game's own.
local STILL_MAP = '/maps/SCMP_009/SCMP_009.scmap'

--- The open editor, or false.
local open = false

--- What is open, or false: its `root`, `boxes` by the parts' ids, the `chosen` one and the `dragging` dragger.
function Current()
    if open and IsDestroyed(open.root) then
        open = false -- the screen under it went
        Places.SetArranging(false)
    end
    return open
end

--- A part's frame: its lines, its name, and the corner to pull.
local function Frame(root, part)
    local box = Group(root)
    box:DisableHitTest()
    box.part = part
    for _, var in { 'Left', 'Top', 'Right', 'Bottom' } do
        box[var]:Set(0)
    end
    box.Width:Set(function() return box.Right() - box.Left() end)
    box.Height:Set(function() return box.Bottom() - box.Top() end)
    box.fill = Bitmap(box)
    LayoutHelpers.FillParent(box.fill, box)
    box.lines = {}
    for i = 1, 4 do
        local side = i -- a local of its own: Lua 5.0's closures share the loop's
        local line = Bitmap(box)
        line.Left:Set(function() return side == 2 and box.Right() - Scale(LINE) or box.Left() end)
        line.Top:Set(function() return side == 4 and box.Bottom() - Scale(LINE) or box.Top() end)
        line.Width:Set(function() return side <= 2 and Scale(LINE) or box.Width() end)
        line.Height:Set(function() return side <= 2 and box.Height() or Scale(LINE) end)
        table.insert(box.lines, line)
    end
    box.back = Bitmap(box)
    box.back:SetSolidColor('d0081014')
    box.name = Theme.Text(box, '', 12, C.text, true)
    LayoutHelpers.AtVerticalCenterIn(box.name, box)
    box.name.Left:Set(function() -- a small part at the window's edge has less room than its name
        local width = box.name.Width()
        return math.floor(math.max(Scale(6), math.min((box.Left() + box.Right() - width) / 2,
            GetFrame(0).Width() - width - Scale(6))))
    end)
    LayoutHelpers.FillParentFixedBorder(box.back, box.name, -4)
    box.back.Depth:Set(function() return root.Depth() + 30 end) -- the names stay over all frames
    box.name.Depth:Set(function() return root.Depth() + 31 end)
    box.corner = Bitmap(box)
    box:ApplyFunction(function(control) control:DisableHitTest() end)
    return box
end

--- The corner of a part to pull, the one that looks into the window: 1 right or bottom, 0 left or top.
local function PulledCorner(left, top, right, bottom)
    local width, height = GetFrame(0).Width(), GetFrame(0).Height()
    return (left + right) / 2 > width * 2 / 3 and 0 or 1, (top + bottom) / 2 > height / 2 and 0 or 1
end

--- The menus show no match behind what is arranged: a still map stands for one, dark, as FAF's panels are.
local function StillMap(root)
    root:SetSolidColor('ff0a1014')
    local picture = import('/lua/ui/controls/mappreview.lua').MapPreview(root)
    if not picture:SetTextureFromMap(STILL_MAP) then
        picture:Destroy()
        return
    end
    picture:DisableHitTest()
    LayoutHelpers.AtCenterIn(picture, GetFrame(0))
    local function Side() return math.max(GetFrame(0).Width(), GetFrame(0).Height()) end
    picture.Width:Set(Side)
    picture.Height:Set(Side)
    local dim = Bitmap(root)
    dim:SetSolidColor('90000000')
    dim:DisableHitTest()
    LayoutHelpers.FillParent(dim, root)
end

local function Build()
    local editor = { boxes = {}, chosen = false }
    editor.before, editor.layout = Places.Copy()
    local frame = GetFrame(0)
    local root = Bitmap(frame)
    editor.root = root
    root:SetSolidColor('30000000')
    LayoutHelpers.FillParent(root, frame)
    root.Depth:Set(frame:GetTopmostDepth() + 1)
    local still = not Places.InMatch()
    if still then
        StillMap(root)
    end
    -- a finger is the mouse here, and Griff's buttons under it stay
    Opened.Add(root, false, false, false, true)

    local function SizeOf(box)
        local place = Places.PlaceOf(box.part.id)
        return place and place.scale or 1
    end

    --- Where the part is on the screen now, from its home and its place.
    local function OnScreen(part, home)
        local place = Places.PlaceOf(part.id)
        local scale, x, y = 1, 0, 0
        if place then
            scale, x, y = Places.Transform(place)
        end
        return home[1] * scale + x, home[2] * scale + y, home[3] * scale + x, home[4] * scale + y, scale
    end

    local function Look(box)
        local chosen = editor.chosen == box
        local own = Places.PlaceOf(box.part.id)
        local color = chosen and C.accent or own and C.gold or C.muted
        for _, line in box.lines do
            line:SetSolidColor(color)
        end
        -- without a match the frame is all there is to see of the part
        box.fill:SetSolidColor(still and (chosen and 'e0283a42' or 'c0101a1e') or chosen and '30ffffff' or '18ffffff')
        box.corner:SetSolidColor(color)
        local scale = own and own.scale or 1
        local name = T(box.part.title)
        Theme.SetText(box.name, scale ~= 1 and name .. '  ' .. math.floor(scale * 100 + 0.5) .. ' %' or name)
    end

    local function Put(box)
        local left, top, right, bottom = OnScreen(box.part, box.home)
        box.Left:Set(left)
        box.Top:Set(top)
        box.Right:Set(right)
        box.Bottom:Set(bottom)
        -- while it is pulled, the corner stays the one that the player holds
        if not box.toRight or not editor.dragging then
            box.toRight, box.toBottom = PulledCorner(left, top, right, bottom)
        end
        local side = math.floor(math.min(Scale(CORNER), (right - left) / 3, (bottom - top) / 3)) -- a small part has room to drag it
        box.corner.Width:Set(side)
        box.corner.Height:Set(side)
        box.corner.Left:Set(box.toRight == 1 and right - side or left)
        box.corner.Top:Set(box.toBottom == 1 and bottom - side or top)
        Look(box)
    end

    --- The frames of all parts that have a size, as they are now.
    local function Follow()
        for _, part in Places.Parts do
            local box = editor.boxes[part.id]
            local left, top, right, bottom = Places.Home(part)
            if left then
                if not box then
                    box = Frame(root, part)
                    editor.boxes[part.id] = box
                end
                box.home = { left, top, right, bottom }
                Put(box)
                if box:IsHidden() then
                    box:Show()
                end
            elseif box then
                box:Hide()
                if editor.chosen == box then
                    editor.chosen = false
                end
            end
        end
    end

    local bar

    local function Choose(box)
        local last = editor.chosen
        editor.chosen = box or false
        if last then
            Look(last)
            last.Depth:Set(function() return root.Depth() + 1 end)
        end
        if box then
            Look(box)
            box.Depth:Set(function() return root.Depth() + 10 end) -- over the others
        end
        bar:Paint()
    end

    --- Brings the part's left and top to `x`, `y` on the screen at `scale`.
    local function Move(box, x, y, scale)
        local home = box.home
        if math.abs(scale - 1) < NEAR_SIZE then
            scale = 1
        end
        if scale == 1 and math.abs(x - home[1]) < Scale(NEAR) and math.abs(y - home[2]) < Scale(NEAR) then
            x, y = home[1], home[2]
        end
        Places.Set(box.part, Places.To(home[1], home[2], home[3], home[4], x, y, scale))
        Put(box)
        bar:Paint()
    end

    --- The part's size becomes `scale`; the corner opposite the pulled one stays where it is.
    local function Resize(box, scale)
        local left, top, right, bottom = OnScreen(box.part, box.home)
        scale = math.max(Places.Least, math.min(Places.Most, scale))
        local width, height = (box.home[3] - box.home[1]) * scale, (box.home[4] - box.home[2]) * scale
        Move(box, box.toRight == 1 and left or right - width, box.toBottom == 1 and top or bottom - height, scale)
    end

    local function Holds(control, x, y)
        return x >= control.Left() and x < control.Right() and y >= control.Top() and y < control.Bottom()
    end

    --- The frame under a point, and whether that is its corner: the chosen one's corner first, then any other's, then the
    --- smallest frame, as a large one may lie behind it.
    local function At(x, y)
        local best, size, corner
        for _, box in editor.boxes do
            if not box:IsHidden() then
                if Holds(box.corner, x, y) and (not corner or box == editor.chosen) then
                    corner = box
                end
                local area = box.Width() * box.Height()
                if Holds(box, x, y) and (not best or area < size) then
                    best, size = box, area
                end
            end
        end
        return corner or best, corner ~= nil
    end

    --- The part goes with the mouse, or `pulls` changes its size.
    local function Drag(box, event, pulls)
        local startX, startY = event.MouseX, event.MouseY
        local left, top, right, bottom, scale = OnScreen(box.part, box.home)
        -- the corner that stays, and how far the pulled one is from it
        local fixedX, fixedY = box.toRight == 1 and left or right, box.toBottom == 1 and top or bottom
        local farX, farY = math.max(1, math.abs(startX - fixedX)), math.max(1, math.abs(startY - fixedY))
        local drag = Dragger()
        editor.dragging = drag
        drag.OnMove = function(self, x, y)
            if pulls then
                local ratio = math.max(math.abs(x - fixedX) / farX, math.abs(y - fixedY) / farY)
                Resize(box, math.floor(scale * ratio * 100 + 0.5) / 100)
            else
                Move(box, left + x - startX, top + y - startY, scale)
            end
        end
        drag.OnRelease = function(self, x, y)
            editor.dragging = false
            drag:Destroy()
        end
        drag.OnCancel = drag.OnRelease
        PostDragger(root:GetRootFrame(), event.KeyCode, drag)
    end

    root.HandleEvent = function(self, event)
        if event.Type == 'ButtonPress' or event.Type == 'ButtonDClick' then
            local box, corner = At(event.MouseX, event.MouseY)
            Choose(box)
            if box then
                Drag(box, event, corner)
            end
        elseif event.Type == 'WheelRotation' and editor.chosen then
            Resize(editor.chosen, SizeOf(editor.chosen) + (event.WheelRotation > 0 and 0.05 or -0.05))
        end
        return true
    end

    -- The window in the middle.
    bar = Theme.Panel(root, C.panel, C.line)
    LayoutHelpers.SetDimensions(bar, 380, 152)
    LayoutHelpers.AtCenterIn(bar, frame)
    bar.Depth:Set(function() return root.Depth() + 50 end)
    bar.HandleEvent = function(self, event)
        if event.Type == 'ButtonPress' then
            -- it may lie over what is arranged: it moves too
            local left, top, startX, startY = bar.Left(), bar.Top(), event.MouseX, event.MouseY
            local drag = Dragger()
            drag.OnMove = function(self, x, y)
                bar.Left:Set(math.max(0, math.min(left + x - startX, frame.Width() - bar.Width())))
                bar.Top:Set(math.max(0, math.min(top + y - startY, frame.Height() - bar.Height())))
            end
            drag.OnRelease = function() drag:Destroy() end
            drag.OnCancel = drag.OnRelease
            PostDragger(root:GetRootFrame(), event.KeyCode, drag)
        end
        return true
    end
    bar.title = Theme.Text(bar, T('Arrange the interface'), 16, C.text, true)
    LayoutHelpers.AtHorizontalCenterIn(bar.title, bar)
    bar.title.Top:Set(function() return bar.Top() + Scale(12) end)
    bar.about = Theme.Text(bar, '', 12, C.muted)
    LayoutHelpers.AtHorizontalCenterIn(bar.about, bar)
    bar.about.Top:Set(function() return bar.Top() + Scale(36) end)

    local function Button(label, width, left, top, kind, act)
        local button = Theme.Button(bar, label, act, kind, { width = width })
        LayoutHelpers.SetDimensions(button, width, 34)
        LayoutHelpers.AtLeftTopIn(button, bar, left, top)
        return button
    end
    local function Step(by)
        return function()
            if editor.chosen then
                Resize(editor.chosen, math.floor((SizeOf(editor.chosen) + by) * 10 + 0.5) / 10)
            end
        end
    end
    bar.less = Button('-', 44, 14, 60, 'secondary', Step(-STEP))
    bar.size = Theme.Text(bar, '', 14, C.text, true)
    bar.size.Left:Set(function() return bar.Left() + Scale(88) - bar.size.Width() / 2 end)
    bar.size.Top:Set(function() return bar.Top() + Scale(77) - bar.size.Height() / 2 end)
    bar.more = Button('+', 44, 118, 60, 'secondary', Step(STEP))
    bar.reset = Button(LOC('<LOC _Reset>Reset'), 92, 172, 60, 'secondary', function()
        if editor.chosen then
            Places.Set(editor.chosen.part, nil)
            Put(editor.chosen)
            bar:Paint()
        end
    end)
    bar.resetAll = Button(T('Reset all'), 92, 274, 60, 'secondary', function()
        for _, part in Places.Parts do
            if Places.PlaceOf(part.id) then
                Places.Set(part, nil)
            end
        end
        Follow()
        bar:Paint()
    end)
    bar.cancel = Button(T('Cancel'), 170, 14, 104, 'secondary', function() Close(false) end)
    bar.save = Button(T('Save'), 170, 196, 104, 'primary', function() Close(true) end)
    function bar:Paint()
        local box = editor.chosen
        Theme.SetText(self.about, box and T(box.part.title) or T('Drag a part. Pull its corner to change its size.'))
        Theme.SetText(self.size, box and math.floor(SizeOf(box) * 100 + 0.5) .. ' %' or '-')
    end

    UIUtil.MakeInputModal(root, function() Close(true) end, function() Close(false) end)
    local since = 0
    root.OnFrame = function(self, delta)
        since = since + delta
        if since >= FOLLOW and not editor.dragging then
            since = 0
            Follow()
        end
    end
    root:SetNeedsFrameUpdate(true)
    Follow()
    bar:Paint()
    return editor
end

--- Starts arranging; nothing when it is open already.
function Open()
    if Current() then
        return
    end
    Places.SetArranging(true)
    local ok, made = pcall(Build)
    if not ok then
        Places.SetArranging(false)
        error(made, 0)
    end
    open = made
end

--- The button in the options. In a match their window goes, as it covers what is arranged; in the menus it waits below.
function OpenFromOptions()
    if Current() then
        return
    elseif not Places.InMatch() then
        Open()
        return
    end
    local options = import('/scfa/modules/lua/ui/game/gamemenu.lua').CurrentOptions()
    if options then
        options:Close()
    else
        import('/lua/ui/dialogs/options.lua').ScfaCancel()
    end
    Open()
end

--- Ends it: `keep` the places, or take back what was changed.
function Close(keep)
    local editor = Current()
    if not editor then
        return
    end
    open = false
    Places.SetArranging(false)
    if keep then
        Places.Save()
    else
        Places.Restore(editor.before, editor.layout)
    end
    editor.root:Destroy()
end
