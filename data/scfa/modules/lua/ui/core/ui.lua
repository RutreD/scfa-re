-- The engine's declarative interface layer, first step. A dialog is written as a table of what it holds and where each
-- piece sits, instead of code that makes each control and sets its edges:
--
--   UI.Dialog(root, { width = 520, height = 220, children = {
--       { 'title', text = 'Use the preset', at = { left = 26, top = 22 } },
--       { 'paragraph', text = body, size = 14, color = C.muted, at = { left = 26, right = 26, top = 64 } },
--       { 'button', id = 'yes', label = 'Use', kind = 'primary', width = 200, at = { right = 26, bottom = 22 },
--           onClick = function(dialog) dialog:Close() end },
--       { 'button', label = 'Cancel', width = 120, at = { leftOf = 'yes', gap = 12, bottom = 22 },
--           onClick = function(dialog) dialog:Close() end },
--   } })
--
-- Each node is made by the launcher's theme (theme.lua), so it looks as the same control made by hand. `at` holds
-- layout units (scaled by the UI scale as LayoutHelpers does): left, top, right and bottom are distances from the
-- parent's edges; topFromBottom puts the node's top that far above the parent's bottom; leftOf / rightOf = id puts the
-- node's right (left) edge `gap` units from that node's left (right); below = id puts its top `gap` units under that
-- node; alignLeft = id and alignTop = id give it that node's left or top; centerX = n centres it across the parent, n units right of the
-- middle. topAbove = id puts its top `gap` units above that node's top, bottomAbove = id its bottom `gap` units above
-- that node's top, centerYOn = id centres it on that node's middle. A relation can carry its own gap: rightOf =
-- { 'yours', 16 }; alignLeft and alignTop take one as an offset ({ 'body', 60 } is 60 units right of its left), alignRight
-- and alignBottom put the edge on that node's right or bottom (less the offset), centerIn = id centres it on that node.
-- width and height in `at` size the node in units. A node may name one made after it: every node is made first, then placed. A text node's style names an entry of Styles (its size, colour and
-- boldness), which size, color and bold in the node override. A 'custom' node runs make(parent, dialog) at its place in
-- the list, for what the kinds don't cover. A 'list' node is the launcher's list (Widgets.VirtualList): its columns,
-- items, onPick(item, dialog, double) and opts as VirtualList takes them, placed by `at` like any node (give it left, right,
-- top and bottom, or a height); dialog.nodes[id]:SetItems(items) fills it again later. Later steps solve this layout
-- in the engine. A 'group' node is an empty control holding its own children, placed inside it (fill = true sizes it from
-- its edges; hit = true lets it take the mouse); a 'tabs' node is the launcher's tab row (tabs = { {key, label}, ... },
-- onPick(key, dialog)); a 'loader' node is the theme's spinner; 'caption' is the theme's small capitals over a field,
-- 'checkbox' its check box (label, onToggle(dialog, ...)).

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local LazyVar = import('/lua/lazyvar.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')

local Scale = Theme.Scale
local C = Theme.Colors

--- Text styles by name: what a text node draws with unless it says otherwise.
Styles = {
    title = { size = 16, color = C.text },
    body = { size = 13, color = C.text },
    muted = { size = 13, color = C.muted },
    warn = { size = 13, color = C.warn },
    key = { size = 28, color = C.gold, bold = true },
}

-- The node's size, colour and boldness: its own, else its style's.
local function Look(spec)
    local style = spec.style and Styles[spec.style] or {}
    local bold = spec.bold
    if bold == nil then
        bold = style.bold
    end
    return spec.size or style.size, spec.color or style.color, bold
end

-- What a node kind makes on `parent`; texts that wrap or are cut get their text once they are placed (Place).
local kinds = {
    title = function(parent, spec)
        local size, color = Look(spec)
        return Theme.Title(parent, spec.text or '', size or 16, color)
    end,
    label = function(parent, spec)
        local size, color, bold = Look(spec)
        return Theme.Text(parent, spec.text or '', size or 13, color, bold)
    end,
    text = function(parent, spec)
        local size, color, bold = Look(spec)
        return Theme.Cell(parent, size or 13, color, bold)
    end,
    paragraph = function(parent, spec)
        local size, color = Look(spec)
        local paragraph = Theme.Paragraph(parent, size or 13, color)
        paragraph.maxLines = spec.maxLines
        return paragraph
    end,
    custom = function(parent, spec, dialog)
        return spec.make(parent, dialog)
    end,
    button = function(parent, spec, dialog)
        local onClick = spec.onClick
        return Theme.Button(parent, spec.label or '', function()
            if onClick then
                onClick(dialog)
            end
        end, spec.kind, { width = spec.width, height = spec.height, icon = spec.icon, caps = spec.caps, size = spec.textSize })
    end,
    list = function(parent, spec, dialog)
        local onPick = spec.onPick
        local list = Widgets.VirtualList(parent, spec.columns or {}, function(item, double)
            if onPick then
                onPick(item, dialog, double)
            end
        end, spec.opts)
        if spec.height then
            LayoutHelpers.SetHeight(list, spec.height)
        end
        return list
    end,
    -- a hairline across its place (give it left and right): spec.color, the theme's line colour otherwise
    rule = function(parent, spec)
        local rule = Theme.Rect(parent, spec.color or C.line)
        rule:DisableHitTest()
        rule.Height:Set(1)
        rule.Width:Set(function() return rule.Right() - rule.Left() end)
        return rule
    end,
    -- a scrolling document of blocks (Widgets.TextView), as large as its four edges
    document = function(parent, spec)
        local document = Widgets.TextView(parent)
        document.Width:Set(function() return document.Right() - document.Left() end)
        document.Height:Set(function() return document.Bottom() - document.Top() end)
        return document
    end,
    caption = function(parent, spec)
        return Theme.Caption(parent, spec.text or '', spec.color)
    end,
    checkbox = function(parent, spec, dialog)
        local onToggle = spec.onToggle
        return Theme.Checkbox(parent, spec.label or '', function(...)
            if onToggle then
                onToggle(dialog, unpack(arg))
            end
        end)
    end,
    group = function(parent, spec)
        local group = Group(parent)
        if not spec.hit then
            group:DisableHitTest()
        end
        return group
    end,
    tabs = function(parent, spec, dialog)
        local onPick = spec.onPick
        return Widgets.Tabs(parent, spec.tabs or {}, function(key)
            if onPick then
                onPick(key, dialog)
            end
        end)
    end,
    loader = function(parent, spec)
        return Theme.Loader(parent, spec.color, spec.small)
    end,
    field = function(parent, spec, dialog)
        local field = Theme.TextField(parent, spec.width, spec.hint, spec.icon, spec.maxChars)
        if spec.onEnter then
            field.edit.OnEnterPressed = function(self, value)
                spec.onEnter(dialog, value)
                return true
            end
        end
        return field
    end,
}

-- Sets the edges `at` names, relative to `parent` and to nodes made before this one.
local function Place(control, parent, at, nodes)
    if not at then
        return
    end
    local function Node(id)
        local node = nodes[id]
        if not node then
            error('ui.lua: no node "' .. tostring(id) .. '" before this one', 3)
        end
        return node
    end
    -- a relation's node and gap: an id (the shared gap) or { id, gap }
    local function Rel(value)
        if type(value) == 'table' then
            return Node(value[1]), value[2] or 0
        end
        return Node(value), at.gap or 0
    end
    -- an alignment's node and offset: an id (none) or { id, offset }
    local function Offset(value)
        if type(value) == 'table' then
            return Node(value[1]), value[2] or 0
        end
        return Node(value), 0
    end
    if at.left then
        LayoutHelpers.AtLeftIn(control, parent, at.left)
    elseif at.alignLeft then
        local node, offset = Offset(at.alignLeft)
        control.Left:Set(function() return node.Left() + Scale(offset) end)
    elseif at.rightOf then
        local node, gap = Rel(at.rightOf)
        control.Left:Set(function() return node.Right() + Scale(gap) end)
    elseif at.centerX then
        LayoutHelpers.AtHorizontalCenterIn(control, parent, at.centerX ~= 0 and at.centerX or nil)
    end
    if at.top then
        LayoutHelpers.AtTopIn(control, parent, at.top)
    elseif at.topFromBottom then
        local fromBottom = at.topFromBottom
        control.Top:Set(function() return parent.Bottom() - Scale(fromBottom) end)
    elseif at.below then
        local node, gap = Rel(at.below)
        control.Top:Set(function() return node.Bottom() + Scale(gap) end)
    elseif at.alignTop then
        local node, offset = Offset(at.alignTop)
        control.Top:Set(function() return node.Top() + Scale(offset) end)
    elseif at.topAbove then
        local node, gap = Rel(at.topAbove)
        control.Top:Set(function() return node.Top() - Scale(gap) end)
    elseif at.centerYOn then
        LayoutHelpers.AtVerticalCenterIn(control, (Rel(at.centerYOn)))
    end
    if at.right then
        LayoutHelpers.AtRightIn(control, parent, at.right)
    elseif at.leftOf then
        local node, gap = Rel(at.leftOf)
        control.Right:Set(function() return node.Left() - Scale(gap) end)
    elseif at.alignRight then
        local node, offset = Offset(at.alignRight)
        control.Right:Set(function() return node.Right() - Scale(offset) end)
    end
    if at.bottom then
        LayoutHelpers.AtBottomIn(control, parent, at.bottom)
    elseif at.bottomAbove then
        local node, gap = Rel(at.bottomAbove)
        control.Bottom:Set(function() return node.Top() - Scale(gap) end)
    elseif at.alignBottom then
        local node, offset = Offset(at.alignBottom)
        control.Bottom:Set(function() return node.Bottom() - Scale(offset) end)
    end
    if at.centerIn then
        LayoutHelpers.AtCenterIn(control, (Rel(at.centerIn)))
    end
    if at.width then
        LayoutHelpers.SetWidth(control, at.width)
    end
    if at.height then
        LayoutHelpers.SetHeight(control, at.height)
    end
end

-- The engine's layout of a build (ui_NativeLayout) -----------------------------------------------------------------
-- The same edges Place sets, solved in one engine call (ScfaUi_SolveLayout) when one of the build's inputs changed: the
-- root's edges, the sizes the controls keep themselves, the scale. Each edge Place would set reads the solved value.

-- The rule numbers of moho/ui/UiLayoutSolver.h.
local NEAR = { parentIn = 1, nodeNear = 2, nodeFar = 3, parentFarMinus = 4, nodeNearMinus = 5, centerInParent = 6,
    centerOnNode = 7 }
local FAR = { parentIn = 1, nodeNearMinus = 2, nodeFarMinus = 3 }
local nearFields, farFields, sizeFields = { 'Left', 'Top' }, { 'Right', 'Bottom' }, { 'Width', 'Height' }

-- Per kind and axis (x, y): true where the control keeps its own size (a text's advance, a set height), false where
-- its size follows its edges. A kind not listed (custom) is taken to follow its edges.
local ownSize = {
    title = { true, true }, label = { true, true }, text = { true, true }, caption = { true, true },
    button = { true, true }, checkbox = { true, true }, loader = { true, true },
    paragraph = { false, true }, rule = { false, true }, tabs = { false, true },
    document = { false, false }, group = { false, false },
}

local function OwnSize(entry, axis)
    local kind = entry.kind
    if kind == 'list' then
        return axis == 2 and entry.spec.height ~= nil
    elseif kind == 'field' then
        return axis == 2 or entry.spec.width ~= nil
    end
    local sizes = ownSize[kind]
    return sizes ~= nil and sizes[axis]
end

-- The rules of one entry's `at`, as Place reads them: { near, nearNode, nearOffset, nearOffsetGiven, far, farNode,
-- farOffset, sizeGiven, size } per axis, node numbers from `index`; nil and why for a node outside the build.
local function Rules(at, index, nodes)
    local axes = { { 0, -1, 0, 0, 0, -1, 0, 0, 0 }, { 0, -1, 0, 0, 0, -1, 0, 0, 0 } }
    if not at then
        return axes
    end
    local why
    local function Number(id)
        local control = nodes[id]
        local number = control and index[control]
        if not number then
            why = 'node "' .. tostring(id) .. '" is not in this build'
            return -1
        end
        return number
    end
    local function Rel(value)
        if type(value) == 'table' then
            return Number(value[1]), value[2] or 0
        end
        return Number(value), at.gap or 0
    end
    local function Offset(value)
        if type(value) == 'table' then
            return Number(value[1]), value[2] or 0
        end
        return Number(value), 0
    end
    local function Near(axis, rule, node, offset, given)
        local a = axes[axis]
        a[1], a[2], a[3], a[4] = rule, node or -1, offset or 0, given and 1 or 0
    end
    local function Far(axis, rule, node, offset)
        local a = axes[axis]
        a[5], a[6], a[7] = rule, node or -1, offset or 0
    end
    if at.left then
        Near(1, NEAR.parentIn, nil, at.left)
    elseif at.alignLeft then
        Near(1, NEAR.nodeNear, Offset(at.alignLeft))
    elseif at.rightOf then
        Near(1, NEAR.nodeFar, Rel(at.rightOf))
    elseif at.centerX then
        Near(1, NEAR.centerInParent, nil, at.centerX, at.centerX ~= 0)
    end
    if at.top then
        Near(2, NEAR.parentIn, nil, at.top)
    elseif at.topFromBottom then
        Near(2, NEAR.parentFarMinus, nil, at.topFromBottom)
    elseif at.below then
        Near(2, NEAR.nodeFar, Rel(at.below))
    elseif at.alignTop then
        Near(2, NEAR.nodeNear, Offset(at.alignTop))
    elseif at.topAbove then
        Near(2, NEAR.nodeNearMinus, Rel(at.topAbove))
    elseif at.centerYOn then
        Near(2, NEAR.centerOnNode, (Rel(at.centerYOn)))
    end
    if at.right then
        Far(1, FAR.parentIn, nil, at.right)
    elseif at.leftOf then
        Far(1, FAR.nodeNearMinus, Rel(at.leftOf))
    elseif at.alignRight then
        Far(1, FAR.nodeFarMinus, Offset(at.alignRight))
    end
    if at.bottom then
        Far(2, FAR.parentIn, nil, at.bottom)
    elseif at.bottomAbove then
        Far(2, FAR.nodeNearMinus, Rel(at.bottomAbove))
    elseif at.alignBottom then
        Far(2, FAR.nodeFarMinus, Offset(at.alignBottom))
    end
    if at.centerIn then
        local node = Number(type(at.centerIn) == 'table' and at.centerIn[1] or at.centerIn)
        Near(1, NEAR.centerOnNode, node)
        Near(2, NEAR.centerOnNode, node)
    end
    if at.width then
        axes[1][8], axes[1][9] = 1, at.width
    end
    if at.height then
        axes[2][8], axes[2][9] = 1, at.height
    end
    if why then
        return nil, why
    end
    return axes
end

local function UsesParent(near, far)
    return near == NEAR.parentIn or near == NEAR.parentFarMinus or near == NEAR.centerInParent or far == FAR.parentIn
end

-- Lays out `made` on `root` with the engine's solver; false and why when this build needs Place (a node outside the
-- build, a size or edge only the control could say, which might itself follow the layout, or rules in a circle).
local function NativePlace(root, made, nodes)
    local index, count = {}, 0
    for _, entry in made do
        if entry.control then
            index[entry.control] = count
            entry.number = count
            count = count + 1
        end
    end
    local list, rules = {}, {}
    for _, entry in made do
        if entry.control then
            local axes, why = Rules(entry.spec.at, index, nodes)
            if not axes then
                return false, why
            end
            local parent = entry.parent == root and -1 or index[entry.parent]
            if not parent then
                return false, 'a parent outside the build'
            end
            entry.axes, entry.parentNumber = axes, parent
            list[entry.number + 1] = entry
        end
    end
    -- the axes whose values someone reads: those with a rule, then what those rules name, transitively
    local wanted = {}
    local function Want(number, axis)
        local key = number * 2 + axis
        if wanted[key] then
            return
        end
        wanted[key] = true
        local entry = list[number + 1]
        local a = entry.axes[axis]
        if a[2] >= 0 then
            Want(a[2], axis)
        end
        if a[6] >= 0 then
            Want(a[6], axis)
        end
        if entry.parentNumber >= 0 and UsesParent(a[1], a[5]) then
            Want(entry.parentNumber, axis)
        end
    end
    local total = table.getn(list)
    for number = 1, total do
        local entry = list[number]
        for axis = 1, 2 do
            local a = entry.axes[axis]
            if a[1] ~= 0 or a[5] ~= 0 or a[8] ~= 0 then
                Want(number - 1, axis)
            end
        end
    end
    -- what each wanted axis reads from its control, and the root's edges the build reads
    local reads, rootAxes = {}, {}
    for number = 1, total do
        local entry = list[number]
        for axis = 1, 2 do
            local a = entry.axes[axis]
            if wanted[(number - 1) * 2 + axis] then
                if entry.parentNumber < 0 and UsesParent(a[1], a[5]) then
                    rootAxes[axis] = true
                end
                if a[1] == 0 and a[5] == 0 then
                    return false, 'an edge only the control sets'
                end
                if a[8] == 0 then
                    if OwnSize(entry, axis) then
                        a[8] = 2
                        table.insert(reads, { entry.control, sizeFields[axis], 6 + (number - 1) * 4 + 2 + axis })
                    elseif a[1] == 0 or a[5] == 0 or a[1] == NEAR.centerInParent or a[1] == NEAR.centerOnNode then
                        return false, 'a size that follows the edges, with one edge'
                    end
                end
            end
        end
        table.insert(rules, entry.parentNumber)
        for axis = 1, 2 do
            local a = entry.axes[axis]
            for k = 1, 9 do
                table.insert(rules, a[k])
            end
        end
    end
    local out = {}
    local zero = {}
    for i = 1, 6 + count * 4 do
        zero[i] = 0
    end
    if not ScfaUi_SolveLayout(rules, zero, LayoutHelpers.GetPixelScaleFactor(), out) then
        return false, 'rules in a circle'
    end

    local inputs = LazyVar.Create()
    inputs:Set(function()
        local values = {}
        for i = 1, 6 + count * 4 do
            values[i] = 0
        end
        for axis = 1, 2 do
            if rootAxes[axis] then
                values[axis] = root[nearFields[axis]]()
                values[2 + axis] = root[farFields[axis]]()
                values[4 + axis] = root[sizeFields[axis]]()
            end
        end
        for k = 1, table.getn(reads) do
            local read = reads[k]
            values[read[3]] = read[1][read[2]]()
        end
        return values
    end)
    local solvedFor, solvedScale
    local function Edge(slot)
        return function()
            local values = inputs()
            local scale = LayoutHelpers.GetPixelScaleFactor()
            if values ~= solvedFor or scale ~= solvedScale then
                if not ScfaUi_SolveLayout(rules, values, scale, out) then
                    error('ui.lua: the engine could not solve this layout')
                end
                solvedFor, solvedScale = values, scale
            end
            return out[slot]
        end
    end
    for number = 1, total do
        local entry = list[number]
        local base = (number - 1) * 6
        for axis = 1, 2 do
            local a = entry.axes[axis]
            if a[1] ~= 0 then
                entry.control[nearFields[axis]]:Set(Edge(base + axis))
            end
            if a[5] ~= 0 then
                entry.control[farFields[axis]]:Set(Edge(base + 2 + axis))
            end
            if a[8] == 1 then
                entry.control[sizeFields[axis]]:Set(Edge(base + 4 + axis))
            end
        end
    end
    return true
end

--- How the last builds were laid out: counts of `native` and `place`, and `why` the last one used Place.
NativeStats = { native = 0, place = 0 }

local DialogClass = {}
DialogClass.__index = DialogClass

--- Closes the dialog (its cover and all it holds).
function DialogClass:Close()
    if self.cover and not IsDestroyed(self.cover) then
        self.cover:Destroy()
    end
end

-- Makes the nodes of `children` on `parent` and those of their groups, in their order, into `made`.
local function Make(parent, children, dialog, nodes, made)
    for _, spec in children do
        local kind = spec[1] or spec.kind
        local make = kinds[kind]
        if not make then
            error('ui.lua: no node kind "' .. tostring(kind) .. '"', 3)
        end
        local control = make(parent, spec, dialog)
        if spec.id and control then
            nodes[spec.id] = control
        end
        table.insert(made, { spec = spec, kind = kind, control = control, parent = parent })
        if kind == 'group' and spec.children then
            Make(control, spec.children, dialog, nodes, made)
        end
    end
end

--- Makes the nodes of `children` on `parent`, in their order, and returns them by id. `dialog` is what button and
--- field handlers get.
function Build(parent, children, dialog)
    local nodes = dialog and dialog.nodes or {}
    local made = {}
    Make(parent, children, dialog, nodes, made)
    local native = false
    if rawget(_G, 'ScfaUi_NativeLayout') and ScfaUi_NativeLayout() then
        local why
        native, why = NativePlace(parent, made, nodes)
        if native then
            NativeStats.native = NativeStats.native + 1
        else
            NativeStats.place = NativeStats.place + 1
            NativeStats.why = why
        end
    end
    for _, entry in made do
        local spec, kind, control = entry.spec, entry.kind, entry.control
        if control then -- a custom node may make nothing to place
            if not native then
                Place(control, entry.parent, spec.at, nodes)
            end
            if kind == 'group' and spec.fill then
                Theme.SizeFromEdges(control)
            end
        end
        if (kind == 'text' or kind == 'paragraph') and spec.text then
            control:SetText(spec.text)
        end
        if kind == 'field' and spec.focus then
            control.edit:AcquireFocus()
        end
    end
    -- A list fills the height it has: its items once every node it may lean on is placed.
    for _, entry in made do
        if entry.kind == 'list' and entry.spec.items then
            entry.control:SetItems(entry.spec.items)
        end
    end
    return nodes
end

--- A dialog over `root` (Widgets.Modal: a dimmed cover and a framed panel in the middle, shown with the engine's
--- transition) holding `spec.children`; spec.width and spec.height in units, spec.modal Modal's options. Returns the
--- cover, as Modal does, and the dialog: dialog.nodes by id, dialog:Close().
function Dialog(root, spec)
    local cover = Widgets.Modal(root, spec.width, spec.height, spec.modal)
    local dialog = setmetatable({ cover = cover, panel = cover.panel, nodes = {} }, DialogClass)
    Build(cover.panel, spec.children or {}, dialog)
    return cover, dialog
end

-- ---------------------------------------------------------------------------------------------------------------------
-- The in-game glass look (remaster/glass.lua): a window's nodes made by its canvas, placed at design pixels from the
-- window's top left as the canvas places them. `at` = { x, y, w, h }; `depth` is the canvas's depth inside the window.
--
--   UI.Glass(canvas, list, {
--       { 'glass', w = 420, h = 200, cut = 10 },
--       { 'text', text = 'Recall', size = 21, face = 'title', align = 'middle', at = { x = 210, y = 34 } },
--       { 'button', id = 'yes', label = 'Yes', size = 17, at = { x = 80, y = 140, w = 120, h = 40 },
--           onClick = function() end },
--   })
--
-- Kinds: glass (the blurred world behind: w, h, cut), picture (key, body: SVG in design pixels, drawn again only when
-- key or its size changes), solid (color), area (on(event) takes the mouse), text (text, size, color, face, align: its
-- baseline at x, y), button (label, size, onClick, look: the canvas's button options), chip (label, on, onClick),
-- tabs (tabw, labels, icons, open, onPick: a rail across x .. x + w at height y), sign (faction, color, size), custom
-- (make(canvas, list) for what the kinds don't cover). Nodes are made in the list's order; later ones draw over
-- earlier ones at the same depth.

local glassKinds = {
    glass = function(canvas, list, spec)
        canvas.Glass(spec.w, spec.h, spec.cut)
    end,
    picture = function(canvas, list, spec, at)
        return canvas.Picture(list, at.x, at.y, at.w, at.h, spec.depth or 1, spec.key, spec.body)
    end,
    solid = function(canvas, list, spec, at)
        return canvas.Solid(list, at.x, at.y, at.w, at.h, spec.depth or 1, spec.color)
    end,
    area = function(canvas, list, spec, at)
        return canvas.Area(list, at.x, at.y, at.w, at.h, spec.depth or 2, spec.on)
    end,
    text = function(canvas, list, spec, at)
        return canvas.Text(list, at.x, at.y, spec.text or '', spec.size, spec.color, spec.face, spec.align, spec.depth)
    end,
    button = function(canvas, list, spec, at)
        return canvas.Button(list, at.x, at.y, at.w, at.h, spec.label, spec.size, spec.onClick, spec.look)
    end,
    chip = function(canvas, list, spec, at)
        return canvas.Chip(list, at.x, at.y, at.w, spec.label, spec.on, spec.onClick)
    end,
    tabs = function(canvas, list, spec, at)
        return canvas.Tabs(list, at.x, at.w, at.y, spec.tabw, spec.labels, spec.icons, spec.open, spec.onPick)
    end,
    sign = function(canvas, list, spec, at)
        return canvas.Sign(list, spec.faction, spec.color, at.x, at.y, spec.size, spec.depth)
    end,
    custom = function(canvas, list, spec)
        return spec.make(canvas, list)
    end,
}

local kNoPlace = {}

--- Makes `children` with `canvas` (Glass.Canvas) into `list`, the window's parts, and returns them by id.
function Glass(canvas, list, children)
    local nodes = {}
    for _, spec in children do
        local kind = spec[1] or spec.kind
        local make = glassKinds[kind]
        if not make then
            error('ui.lua: no glass node kind "' .. tostring(kind) .. '"', 2)
        end
        local control = make(canvas, list, spec, spec.at or kNoPlace)
        if spec.id and control then
            nodes[spec.id] = control
        end
    end
    return nodes
end
