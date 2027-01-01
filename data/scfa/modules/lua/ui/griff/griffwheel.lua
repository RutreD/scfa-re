-- Optional Griff layout. Orders are the live FAF controls, including the
-- active skin, overrides, secondary clicks, and any mod-provided checkboxes.
-- Factory queue controls live on the construction panel, outside the order grid.
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local Dragger = import('/lua/maui/dragger.lua').Dragger
local Layout = import('/lua/maui/layouthelpers.lua')
local UI = import('/lua/ui/uiutil.lua')
local WrapText = import('/lua/maui/text.lua').WrapText
local Tooltips = import('/lua/ui/help/tooltips.lua').Tooltips or {}
local Mode = import('/scfa/modules/lua/ui/griff/griffmode.lua')
local german = string.lower(tostring(rawget(_G, '__language') or 'us')) == 'de'
local CommandMode = import('/lua/ui/game/commandmode.lua')
local WorldView = import('/lua/ui/game/worldview.lua')
local frame
local directions = {
    {0, -1}, {.707, -.707}, {1, 0}, {.707, .707},
    {0, 1}, {-.707, .707}, {-1, 0}, {-.707, -.707},
}
local slots = table.getn(directions)
local empty = '/game/orders/basic-empty_bmp.dds'

-- Only log transitions, never frame polling or the positions of units.
local function Trace(message)
    if rawget(_G, 'LOG') then LOG('Griff wheel: ' .. message) end
end

-- The grid destroys and replaces controls on a change of selection. Keep the
-- old references only for identity checks, never dispatch to a replacement.
local function Available(control)
    if not control or IsDestroyed(control) then return false end
    if not control:IsHidden() then return true end
    return frame and frame.contracted and not frame.hiddenBefore[control]
end

local function Enabled(control)
    return Available(control) and not control:IsDisabled() and type(control.OnClick) == 'function'
end

-- Only contract the orders panel. Construction, tech tabs and the factory queue are siblings.
-- Maui propagates Hide to the whole tree. Remember separately hidden buttons and mixed-state markers
-- before the transition, then keep reading enabled controls from the live grid (including replacements).
local function StockPanel(w, collapse)
    local orders = import('/lua/ui/game/orders.lua')
    local controls = orders.controls
    local bg = controls and controls.bg
    if w.contracted and (w.contracted ~= bg or not collapse) then
        if w.contracted == bg and not IsDestroyed(bg) and bg:IsHidden() then orders.Expand() end
        w.contracted, w.hiddenBefore = nil, nil
    end
    if not collapse or not bg or IsDestroyed(bg) or bg:IsHidden() then return end
    local grid = controls.orderButtonGrid
    if not grid or not orders.Contract or not orders.Expand then return end
    local hidden = {}
    local function Remember(c)
        if c and not IsDestroyed(c) and c:IsHidden() then hidden[c] = true end
    end
    local columns, rows = grid:GetDimensions()
    for row = 1, rows do
        for column = 1, columns do
            local c = grid:GetItem(column, row)
            if c and not IsDestroyed(c) then
                Remember(c)
                Remember(c._mixedIcon)
                Remember(c.mixedModeIcon)
                Remember(c.mixedIcon)
            end
        end
    end
    w.contracted, w.hiddenBefore = bg, hidden
    orders.Contract()
end

function ReadOrders(grid)
    local orders = {}
    if grid then
        local columns, rows = grid:GetDimensions()
        for row = 1, rows do
            for column = 1, columns do
                local source = grid:GetItem(column, row)
                if Enabled(source) then
                    table.insert(orders, source)
                end
            end
        end
    end
    return orders
end

function Direction(dx, dy, radius)
    local distance = dx * dx + dy * dy
    if distance < radius * radius * .24 or distance > radius * radius * 2.2 then
        return nil
    end
    local best, score = nil, 0
    for i, vector in directions do
        local dot = dx * vector[1] + dy * vector[2]
        if dot > score then
            best, score = i, dot
        end
    end
    return best
end

local function Position(control, parent, x, y, w, h)
    control.Left:Set(parent.Left() + math.floor(x))
    control.Top:Set(parent.Top() + math.floor(y))
    control.Width:Set(math.floor(w))
    control.Height:Set(math.floor(h))
end

local function Label(parent, words, size)
    local label = UI.CreateText(parent, words, size, UI.bodyFont)
    label:SetDropShadow(true)
    label:DisableHitTest()
    Layout.AtCenterIn(label, parent)
    return label
end

local function Button(parent, words, onPress)
    local control = Bitmap(parent, UI.SkinnableFile(empty))
    control.label = Label(control, words, 16)
    control.HandleEvent = function(self, event)
        if event.Type == 'ButtonPress' or event.Type == 'ButtonDClick' then
            onPress(self, event)
        end
        return true
    end
    return control
end

local function Visible(control, wanted)
    if wanted and control:IsHidden() then control:Show() end
    if not wanted and not control:IsHidden() then control:Hide() end
end

local function Caption(button, words)
    if words ~= button.caption then
        button.label:SetText(words)
        button.caption = words
    end
end

local function Fit(button, words)
    local label, width = button.label, button.Width()
    if button.full == words and button.fitWidth == width then return end
    button.full, button.fitWidth = words, width
    if label:GetStringAdvance(words) > width - 4 then
        local count = math.min(STR_Utf8Len(words), 48)
        repeat
            count = count - 1
            local shorter = STR_Utf8SubString(words, 1, count) .. '...'
            if label:GetStringAdvance(shorter) <= width - 4 then
                words = shorter
                break
            end
        until count <= 1
    end
    Caption(button, words)
end

local function Covered(control, opened)
    for i = 1, table.getn(opened), 4 do
        if control.Left() < opened[i+2] and control.Right() > opened[i]
            and control.Top() < opened[i+3] and control.Bottom() > opened[i+1] then
            return true
        end
    end
    return false
end

local function Same(a, b)
    if table.getn(a) ~= table.getn(b) then return false end
    for i, value in a do
        if b[i] ~= value then return false end
    end
    return true
end

-- The selection is a set. FAF can return fresh wrappers or reorder its members between press and release.
local function SameSelection(a, b)
    if not b or table.getn(a) ~= table.getn(b) then return false end
    for i, unit in a do
        if unit ~= b[i] then
            if IsDestroyed(unit) or IsDestroyed(b[i]) then return false end
            if unit:GetEntityId() ~= b[i]:GetEntityId() then
                if table.getn(a) == 1 then return false end
                local ids = {}
                for _, member in a do
                    if IsDestroyed(member) then return false end
                    ids[member:GetEntityId()] = true
                end
                for _, member in b do
                    if IsDestroyed(member) or not ids[member:GetEntityId()] then return false end
                    ids[member:GetEntityId()] = nil
                end
                return true
            end
        end
    end
    return true
end

local function Fold(w)
    w.open = false
    w.hot = nil
    w.orders = {}
    w.revision = w.revision + 1
    Visible(w.dial, false)
    Visible(w.more, false)
end

-- The stock construction panel owns these checkboxes, including the behaviour of external
-- factories. Its visibility is independent of the contracted orders grid.
local function ProductionButton(button)
    if button and not IsDestroyed(button) and not button:IsHidden() and not button:IsDisabled()
        and type(button.OnClick) == 'function' and type(button.IsChecked) == 'function'
        and button.icon and not IsDestroyed(button.icon) and not button.icon:IsHidden() and button.icon.OnTexture then
        return button
    end
end

local function LiveOrders(w)
    local orders = ReadOrders(import('/lua/ui/game/orders.lua').controls.orderButtonGrid)
    if not w.factories then return orders end
    local construction = import('/lua/ui/game/construction.lua')
    if not construction.GriffProductionControls then return orders end
    local selection, pause, loop = construction.GriffProductionControls()
    if not SameSelection(w.units, selection) then return orders end
    pause, loop = ProductionButton(pause), ProductionButton(loop)
    if pause then table.insert(orders, pause) end
    if loop then table.insert(orders, loop) end
    return orders, pause, loop
end

local function OrderName(w, source)
    if source == w.pause then
        if source:IsChecked() then return german and 'Weiter' or 'Resume' end
        return 'Pause'
    elseif source == w.loop then
        return german and 'Endlos' or 'Repeat'
    end
    local tip = source and Tooltips[source._curHelpText]
    if tip and tip.title then return LOC(tip.title) end
    local data = source and source._data
    return tostring(data and data.bitmapId or source and source._order or '')
end

local function Use(w, slot, modifiers)
    if frame ~= w or not w.open or not Mode.running or w.dial:IsHidden() or w.bank ~= w.drawnBank then return end
    local source = w.orders[w.bank * slots + slot]
    if not SameSelection(w.units, GetSelectedUnits()) or not Enabled(source) then return end
    local orders, pause, loop = LiveOrders(w)
    if orders[w.bank * slots + slot] ~= source or pause ~= w.pause or loop ~= w.loop then return end
    -- Close first. Some orders synchronously rebuild the selection and grid.
    -- Forward the real mouse/Griff modifiers (including Shift and right press).
    w.lastName = OrderName(w, source)
    w.lastOrder = source._order
    w.feedback = .75
    Fold(w)
    source:OnClick(modifiers)
    if (source == pause or source == loop) and not IsDestroyed(source) then
        if source == pause then
            w.lastName = source:IsChecked() and (german and 'Pausiert' or 'Paused') or (german and 'Läuft' or 'Running')
        else
            w.lastName = source:IsChecked() and (german and 'Endlos an' or 'Repeat on')
                or (german and 'Endlos aus' or 'Repeat off')
        end
        Trace(w.lastName)
    end
end

local function Pick(w, x, y)
    return Direction(x - w.dial.Left() - w.side / 2, y - w.dial.Top() - w.side / 2, w.radius)
end

local function Drag(w, button, event)
    local revision = w.revision
    local dragger = Dragger()
    dragger.OnMove = function(self, x, y)
        if frame == w and w.revision == revision then w.hot = Pick(w, x, y) end
    end
    dragger.OnRelease = function(self, x, y)
        w.hot = nil
        dragger:Destroy()
        if frame ~= w or w.revision ~= revision then return end
        local at = Pick(w, x, y)
        if at then
            Use(w, at, event.Modifiers)
        else
            Fold(w)
        end
    end
    dragger.OnCancel = function()
        if frame == w and w.revision == revision then Fold(w) end
        dragger:Destroy()
    end
    PostDragger(button:GetRootFrame(), event.KeyCode, dragger)
end

-- Keep the image, caption and indicators purely visual. The ring itself
-- dispatches the whole sector. Maui Show() recursively reveals descendants,
-- so visibility below a switched parent must be applied last.
local function Decoration(parent, color)
    local control = Bitmap(parent)
    control:SetSolidColor(color)
    control:DisableHitTest()
    return control
end

local function Icon(w)
    local icon = Bitmap(w.dial)
    icon:DisableHitTest()
    icon.label = Label(icon, '', 14)
    icon.mixed = Bitmap(icon, UI.UIFile('/game/orders-panel/question-mark_bmp.dds'))
    icon.mixed:DisableHitTest()
    Layout.AtRightTopIn(icon.mixed, icon, -2, 1)
    icon.mixed:Hide()
    icon.mark = Decoration(icon, 'ff78faff')
    icon.name = Decoration(w.dial, 'cc06151e')
    icon.name.label = Label(icon.name, '', 12)
    return icon
end

local function Mixed(marker)
    return Available(marker) and marker:GetAlpha() > 0
end

local function RefreshIcon(w, icon, source, hot, armed, labels)
    Visible(icon, source ~= nil)
    Visible(icon.name, source and labels)
    if not source then return end
    local states = source._states
    local state = states and (hot and states.over or states.normal)
    local production = source == w.pause or source == w.loop
    local texture = production and source.icon.OnTexture or (state and state[source._checkState])
    if not texture then
        local data = source._data
        texture = data and data.bitmapId and UI.SkinnableFile('/game/orders/' .. data.bitmapId .. '_btn_up.dds')
            or UI.SkinnableFile(empty)
    end
    if icon.texture ~= texture then
        icon:SetTexture(texture)
        icon.texture = texture
    end
    local text = source.buttonText and source.buttonText:GetText() or ''
    local name = OrderName(w, source)
    Caption(icon, not production and not states and text == '' and name or text)
    if labels then
        Fit(icon.name, name)
        if hot ~= icon.hot then
            icon.name.label:SetColor(hot and 'ff90fbff' or 'ffeaf6ff')
            icon.hot = hot
        end
    end
    Visible(icon.mark, hot or source._checkState == 'checked' or (armed and armed == source._order))
    Visible(icon.mixed, Mixed(source._mixedIcon) or Mixed(source.mixedModeIcon) or Mixed(source.mixedIcon))
end

local function CloseInfo(w)
    Mode.CloseInfo()
    w.panel:Hide()
    w.blueprint = nil
    w.lines = {}
    w.page = 1
end

local function Page(w, step)
    local pages = math.max(1, math.ceil(table.getn(w.lines) / w.rows))
    w.page = math.max(1, math.min(pages, w.page + step))
    for index, label in w.labels do
        local item = w.lines[(w.page - 1) * w.rows + index]
        label:SetText(item and item.text or '')
        label:SetColor(item and item.color or 'ffffffff')
    end
    w.number:SetText(tostring(w.page) .. ' / ' .. tostring(pages))
    Visible(w.previous, w.page > 1)
    Visible(w.next, w.page < pages)
end

-- Construct lines only on an explicit Info request or a preview inside an
-- already open sheet. Use FAF's own DPS, reload, splash and death calculations.
local function Describe(w, bp)
    w.blueprint = bp
    w.page = 1
    w.lines = {}
    local measure = w.labels[1]
    local width = measure.Width()
    local function Add(text, color)
        if text and text ~= '' then
            for _, line in WrapText(text, width, function(s) return measure:GetStringAdvance(s) end) do
                table.insert(w.lines, {text = line, color = color})
            end
        end
    end
    local defense = bp.Defense or {}
    local shield = defense.Shield or {}
    local name = bp.General and bp.General.UnitName or bp.Name or bp.Description or bp.BlueprintId
    Add(LOC(name or Mode.enhancement or ''), 'ff8ae8ff')
    if Mode.enhancement then
        Add(LOC(bp.Slot or ''), 'ffa4ed9c')
    else
        Add('HP ' .. tostring(defense.MaxHealth or 0) .. '    ' .. (german and 'Schild ' or 'Shield ')
            .. tostring(shield.ShieldMaxHealth or 0), 'ffa4ed9c')
    end
    for _, weapon in bp.Weapon or {} do
        if (weapon.FireOnDeath or weapon.WeaponCategory == 'Death') and not weapon.EnabledByEnhancement then
            local text = german and 'Bei Zerstörung: ' or 'On destruction: '
            if weapon.NukeInnerRingDamage then
                local outer = weapon.NukeOuterRingDamage or 0
                text = text .. string.format('%g (R %g) / %g (R %g)', weapon.NukeInnerRingDamage + outer,
                    weapon.NukeInnerRingRadius or 0, outer, weapon.NukeOuterRingRadius or 0)
            else
                text = text .. string.format('%g (R %g)', weapon.Damage or 0, weapon.DamageRadius or 0)
            end
            Add(text, 'ffffab85')
        end
    end
    local detail = import('/lua/ui/game/unitviewdetail.lua')
    local ok, blocks = pcall(detail.GriffDetailBlocks, bp, measure, Mode.enhancement)
    if ok then
        for _, block in blocks do
            for _, line in block.lines do
                Add(line, block.color)
            end
        end
    else
        WARN('Griff: detail: ' .. tostring(blocks))
        -- Older FAF versions or unusual mod data can lack the full formatter.
        for _, weapon in bp.Weapon or {} do
            if weapon.WeaponCategory and not weapon.FireOnDeath and weapon.WeaponCategory ~= 'Death' then
                Add(tostring(weapon.DisplayName or weapon.Label) .. string.format('  %g (R %g)',
                    weapon.Damage or 0, weapon.DamageRadius or 0), 'ffffcc8a')
            end
        end
    end
    Page(w, 0)
end

-- The portrait, page key and Info are siblings of the wheel. The hit boxes
-- below it never overlap sectors, even on the smallest supported layout.
local function PlaceDial(w, x, y)
    local side, scale = w.side, w.scale
    local left, top = w.right - side, w.trayTop - side - 6 * scale
    if x and y then
        left = math.max(0, math.min(w.width - side, x - w.parent.Left() - side / 2))
        top = math.max(0, math.min(top, y - w.parent.Top() - side / 2))
    end
    Position(w.dial, w.parent, left, top, side, side)
    Position(w.ring, w.dial, 0, 0, side, side)
    local middle = side / 2
    local hub = side * .25
    Position(w.hub, w.dial, middle - hub/2, middle - hub/2, hub, hub)
    w.radius = side * .337
    w.labelsFit = side >= 297 * scale
    local size = side * (w.labelsFit and .146 or .188)
    local words = math.floor(scale * 16)
    for i, vector in directions do
        local icon = w.icons[i]
        local cx, cy = middle + vector[1] * w.radius, middle + vector[2] * w.radius
        local iy = cy - size / 2 - (w.labelsFit and words / 2 or 0)
        Position(icon, w.dial, cx - size/2, iy, size, size)
        Position(icon.mark, icon, 0, size - 3 * scale, size, 3 * scale)
        Position(icon.name, w.dial, cx - side * .108, iy + size, side * .216, words)
    end
end

local function Place(w, width, height, scale)
    local function Pixels(value) return math.floor(value * scale) end
    local top = math.min(Pixels(86), math.floor(height * .15))
    local bottom = height - math.min(Pixels(164), math.floor(height * .31))
    local room = math.max(1, bottom - top)
    local key = Pixels(56)
    w.right = width - Pixels(78)
    w.trayTop = math.min(bottom - key, math.floor(height * .69))
    w.side = math.min(Pixels(342), math.floor(width * .405), w.trayTop - top - Pixels(6))
    w.fits = w.side >= Pixels(133) and width >= Pixels(610)
    if not w.fits then return end
    local dockLeft = w.right - Pixels(254)
    Position(w.dock, w.parent, dockLeft, w.trayTop, Pixels(194), key)
    Position(w.portrait, w.dock, Pixels(6), Pixels(6), Pixels(44), Pixels(44))
    Position(w.title, w.dock, Pixels(52), Pixels(6), Pixels(134), Pixels(22))
    Position(w.action, w.dock, Pixels(52), Pixels(28), Pixels(134), Pixels(22))
    Position(w.info, w.parent, w.right - key, w.trayTop, key, key)
    Position(w.more, w.parent, dockLeft - Pixels(82), w.trayTop, Pixels(78), key)
    PlaceDial(w)
    local wide = math.min(Pixels(416), width - Pixels(440))
    local tall = room
    Position(w.panel, w.parent, Pixels(10), top, wide, tall)
    Position(w.previous, w.panel, Pixels(8), tall - key - Pixels(4), key, key)
    Position(w.next, w.panel, wide - 2 * key - Pixels(14), tall - key - Pixels(4), key, key)
    Position(w.close, w.panel, wide - key - Pixels(8), tall - key - Pixels(4), key, key)
    Layout.AtLeftBottomIn(w.number, w.panel, 74, 22)
    local lineHeight = Pixels(19)
    w.rows = math.max(1, math.floor((tall - key - Pixels(18)) / lineHeight))
    for _, label in w.labels do label:Destroy() end
    w.labels = {}
    for i = 1, w.rows do
        local label = UI.CreateText(w.panel, '', 15, UI.bodyFont)
        label.Left:Set(w.panel.Left() + Pixels(12))
        label.Top:Set(w.panel.Top() + Pixels(9) + (i - 1) * lineHeight)
        label.Width:Set(wide - Pixels(24))
        label:DisableHitTest()
        table.insert(w.labels, label)
    end
    w.blueprint = nil
    w.revision = w.revision + 1
end

local function Toggle(w, x, y)
    if w.open then
        Fold(w)
    elseif w.ready and Mode.running and SameSelection(w.units, GetSelectedUnits()) then
        CloseInfo(w)
        w.open = true
        w.drawnBank = nil
        w.bank = 0
        w.feedback = 0
        PlaceDial(w, x, y)
    end
end

-- Map shortcuts use the existing world view's first-refusal hook. Leave
-- normal middle drag, wheel zoom, right orders and other mods' handlers alone.
local function BindMap(w, view)
    if w.view and not IsDestroyed(w.view) and w.view.HandleEvent == w.handleMap then
        w.view.HandleEvent = w.previousEvent
    end
    w.view = view
    if not view or IsDestroyed(view) then return end
    local previous = view.HandleEvent
    w.previousEvent = previous
    w.handleMap = function(self, event)
        local m = event.Modifiers
        if frame == w and w.view == self and w.ready and Mode.running and m and
            (event.Type == 'ButtonPress' or event.Type == 'ButtonDClick') then
            if m.Ctrl and m.Middle then
                Toggle(w, event.MouseX, event.MouseY)
                return true
            elseif w.open and (m.Left or m.Right) then
                Fold(w)
                return true
            end
        end
        if previous then return previous(self, event) end
        return false
    end
    view.HandleEvent = w.handleMap
end

local function Key(parent, words, callback)
    local button = Button(parent, words, callback)
    button.Depth:Set(101)
    button:SetTexture('/scfa/textures/ui/griff-key.dds')
    button:Hide()
    return button
end

function Create(parent)
    local w = {
        parent = parent, icons = {}, orders = {}, units = {}, labels = {}, bank = 0, revision = 0,
        open = false, lines = {}, page = 1, feedback = 0,
    }
    frame = w
    Mode.CloseInfo()
    w.dial = Group(parent)
    w.dial.Depth:Set(98)
    w.dial:DisableHitTest()
    w.ring = Bitmap(w.dial, '/scfa/textures/ui/griff-wheel.dds')
    w.ring.HandleEvent = function(self, event)
        if event.Type == 'ButtonPress' or event.Type == 'ButtonDClick' then
            local slot = Pick(w, event.MouseX, event.MouseY)
            if slot then Use(w, slot, event.Modifiers) else Fold(w) end
        elseif event.Type == 'MouseMotion' or event.Type == 'MouseEnter' then
            w.hot = Pick(w, event.MouseX, event.MouseY)
        elseif event.Type == 'MouseExit' then
            w.hot = nil
        end
        return true
    end
    for i = 1, slots do w.icons[i] = Icon(w) end
    w.hub = Button(w.dial, german and 'Ziehen' or 'Drag', function(self, event) Drag(w, self, event) end)
    w.hub.Depth:Set(100)
    w.hub:SetSolidColor('00000000')
    w.hub.label:SetColor('ffbcedfa')
    w.dial:Hide()

    w.dock = Key(parent, '', function(self, event)
        if event.Type == 'ButtonDClick' or (event.Modifiers and event.Modifiers.Right) then
            -- The floating handle used to bring an off-screen selection back into view.
            if not w.ready or not Mode.running or not SameSelection(w.units, GetSelectedUnits()) then return end
            Fold(w)
            CloseInfo(w)
            import('/scfa/modules/lua/ui/griff/griff.lua').ToGroup(1)
        else
            Toggle(w)
        end
    end)
    w.dock:SetTexture('/scfa/textures/ui/griff-selection.dds')
    w.portrait = Bitmap(w.dock)
    w.portrait:DisableHitTest()
    w.title = Decoration(w.dock, '00000000')
    w.title.label = Label(w.title, '', 15)
    w.action = Decoration(w.dock, '00000000')
    w.action.label = Label(w.action, '', 14)
    w.action.label:SetColor('ff8ae8ff')
    w.more = Key(parent, '', function()
        if not w.open then return end
        local pages = math.ceil(table.getn(w.orders) / slots)
        if pages > 1 then
            w.bank = math.mod(w.bank + 1, pages)
            w.hot = nil
            w.revision = w.revision + 1
        end
    end)
    w.panel = Bitmap(parent)
    w.panel:SetSolidColor('f4081c29')
    w.panel.Depth:Set(103)
    w.panel.HandleEvent = function(self, event)
        if event.Type == 'WheelRotation' then
            Page(w, event.WheelRotation > 0 and -1 or 1)
        end
        return true
    end
    w.number = UI.CreateText(w.panel, '', 15, UI.bodyFont)
    w.number:DisableHitTest()
    w.previous = Button(w.panel, '<', function() Page(w, -1) end)
    w.next = Button(w.panel, '>', function() Page(w, 1) end)
    w.close = Button(w.panel, 'X', function() CloseInfo(w) end)
    for _, key in {w.previous, w.next, w.close} do
        key:SetTexture('/scfa/textures/ui/griff-key.dds')
    end
    w.panel:Hide()
    w.info = Key(parent, 'Info', function()
        if not w.ready or not SameSelection(w.units, GetSelectedUnits()) then return end
        if Mode.info then
            CloseInfo(w)
        else
            Fold(w)
            Mode.info = true
        end
        Trace(Mode.info and 'Info requested' or 'Info closed')
    end)
    BindMap(w, WorldView.viewLeft)
    local detail = import('/lua/ui/game/unitviewdetail.lua')
    if detail.View then detail.Hide() end
    Mode.running = true
    return w
end

function Close()
    local w = frame
    frame = nil
    Mode.running = false
    Mode.CloseInfo()
    if w then
        if w.contracted then StockPanel(w, false) end
        BindMap(w, nil)
        for _, piece in {w.dial, w.panel, w.more, w.info, w.dock} do
            if piece and not IsDestroyed(piece) then piece:Destroy() end
        end
    end
end

local function SelectionChanged(w, units)
    Fold(w)
    CloseInfo(w)
    w.units, w.feedback, w.lastOrder = units, 0, nil
    w.factories, w.pause, w.loop = false, nil, nil
    local count = table.getn(units)
    if count == 0 then return end
    w.factories = true
    for _, unit in units do
        if IsDestroyed(unit) or not unit.IsInCategory or
            not (unit:IsInCategory('FACTORY') or unit:IsInCategory('EXTERNALFACTORY')) then
            w.factories = false
            break
        end
    end
    local bp = units[1]:GetBlueprint()
    w.selectionBP = bp
    local id = bp.BaseBlueprintId or bp.BlueprintId
    local portrait = UI.UIFile('/icons/units/' .. id .. '_icon.dds', true)
    w.portrait:SetTexture(DiskGetFileInfo(portrait) and portrait
        or '/textures/ui/common/game/unit_view_icons/unidentified.dds')
    local name = LOC(bp.General and bp.General.UnitName or bp.Description or id)
    if not name or name == '' then name = LOC(bp.Description or id) end
    for i = 2, count do
        if not IsDestroyed(units[i]) and units[i]:GetBlueprint().BlueprintId ~= bp.BlueprintId then
            name = german and 'Einheiten' or 'units'
            break
        end
    end
    w.selectionName = tostring(count) .. 'x ' .. name
end

local function DrawOrders(w, armed)
    local orders, pause, loop = LiveOrders(w)
    if not Same(w.orders, orders) or w.pause ~= pause or w.loop ~= loop then
        w.orders = orders
        w.pause, w.loop = pause, loop
        w.hot = nil
        w.revision = w.revision + 1
    end
    local pages = math.ceil(table.getn(orders) / slots)
    if w.bank >= pages then w.bank = 0 end
    Visible(w.dial, true)
    Visible(w.more, pages > 1)
    if pages > 1 then
        Caption(w.more, tostring(w.bank + 1) .. ' / ' .. tostring(pages) .. ' >')
    end
    if w.bank ~= w.drawnBank then
        Trace('showing page ' .. tostring(w.bank + 1) .. ', ' .. tostring(table.getn(orders)) .. ' orders')
        w.drawnBank = w.bank
    end
    for i, icon in w.icons do
        RefreshIcon(w, icon, orders[w.bank * slots + i], w.hot == i, armed, w.labelsFit)
    end
    local hot = w.hot and orders[w.bank * slots + w.hot]
    if pages == 0 then return german and 'Keine Befehle' or 'No orders' end
    return hot and OrderName(w, hot) or (german and 'Schließen' or 'Close')
end

-- Report() has already read the selection for the handle. Only scan the
-- live command grid when the player opens the dial or dispatches an order.
function Frame(opened, hidden, delta, reported)
    local w = frame
    if w.view ~= WorldView.viewLeft then
        Fold(w)
        CloseInfo(w)
        BindMap(w, WorldView.viewLeft)
    end
    local units = reported or GetSelectedUnits() or {}
    local width, height = w.parent.Width(), w.parent.Height()
    local scale = Layout.GetPixelScaleFactor()
    if width ~= w.width or height ~= w.height or scale ~= w.scale then
        w.width, w.height, w.scale = width, height, scale
        Place(w, width, height, scale)
    end
    if not SameSelection(w.units, units) and (not units[1] or not IsDestroyed(units[1])) then
        SelectionChanged(w, units)
    end
    w.ready = w.fits and units[1] and not IsDestroyed(units[1]) and not hidden
        and Griff_DraftPlans() < 0 and not Covered(w.dock, opened) and not Covered(w.info, opened)
        and not (w.view and (IsDestroyed(w.view) or w.view:IsInputLocked()))
    if not hidden then StockPanel(w, w.fits and units[1] and not IsDestroyed(units[1])) end
    Visible(w.dock, w.ready)
    Visible(w.info, w.ready)
    if not w.open then
        Visible(w.dial, false)
        Visible(w.more, false)
    end
    if not Mode.info then Visible(w.panel, false) end
    if not w.ready then
        if w.open then Fold(w) end
        if Mode.info then CloseInfo(w) end
        return
    end
    Fit(w.title, w.selectionName)
    local mode = CommandMode.GetCommandMode()
    local armed = mode[1] == 'order' and type(mode[2]) == 'table' and mode[2].name
    if w.open and (Covered(w.dial, opened) or Covered(w.more, opened)) then Fold(w) end
    local action = german and 'Befehle  >' or 'Orders  >'
    if w.open then
        action = DrawOrders(w, armed)
    elseif (armed and armed == w.lastOrder) or w.feedback > 0 then
        w.feedback = w.feedback - (delta or 0)
        action = w.lastName
    end
    Fit(w.action, action)
    Caption(w.info, Mode.info and 'X' or 'Info')
    if Mode.info then
        if Covered(w.panel, opened) then
            CloseInfo(w)
            return
        end
        local bp = Mode.preview or w.selectionBP
        Visible(w.panel, true)
        if bp ~= w.blueprint then
            Describe(w, bp)
            Trace('Info displayed, ' .. tostring(table.getn(w.lines)) .. ' lines')
        end
    end
end
