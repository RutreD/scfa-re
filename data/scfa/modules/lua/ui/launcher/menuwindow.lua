-- Added in our engine implementation (issue #1412): what the menus' own drawings of the game's windows share
-- (savewindow.lua, presetwindow.lua, profilewindow.lua): a dialog of the launcher over the screen that asked for it, its
-- title and cross, a row of buttons that keep their labels in every language, Enter, Esc and a phone's Back, and the
-- questions a window asks. The cover is above everything on screen: the window can open over a page or the lobby room.

local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Anim = import('/scfa/modules/lua/ui/launcher/anim.lua')
local Share = import('/scfa/modules/lua/ui/room/roomactions.lua').Share
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local UI = import('/scfa/modules/lua/ui/core/ui.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local Typing = import('/scfa/modules/lua/ui/typing.lua')

local C = Theme.Colors
local Scale = Theme.Scale

--- Units from a window's edge to what it holds, and between two buttons.
Edge = 24
--- The code of the Delete key, among UIUtil's VK_ ones.
Delete = 46
local kGap = 10
local kButton = 34

local function Error()
    PlaySound(Sound({ Cue = 'UI_Menu_Error_01', Bank = 'Interface' }))
end

--- Opens a window over the control `over`. `o`: name, title, width and height (units; no larger than the screen leaves
--- it), children (nodes as UI.Dialog's, below the title and above the buttons), fill(win) the rest of it, onEnter(),
--- onCancel() when the player leaves it (Esc, Back, the cross, win.Cancel()), leave() in place of closing then,
--- onKey(code) for another key (a UIUtil.VK_ code) while no field has the keys, true when it used it.
--- Returns the window: root, panel, nodes, and
---   Cancel()                 leaves it as Esc does
---   Close(done)              takes it away, then calls `done`; a second call does nothing
---   Buttons(left, right)     the row at the foot: lists of { id, label, kind, onClick, width it likes to have }
---   Ask(text, yes, no, labels)  a question; `yes()` or `no()` once it is answered. `labels` { yes, no } other words
---                            than Yes and No
---   Tell(text, done)         something to read, with OK
---   AskText(title, o)        a name to type: o.text, o.most letters, o.onChar(code) true to refuse a letter, and
---                            o.take(text), which returns what is wrong with it or nil when it was taken
function Open(over, o)
    local frame = GetFrame(over:GetRootFrame():GetTargetHead())
    local root = Group(over, o.name)
    local win = { root = root, closed = false }
    LayoutHelpers.FillParent(root, frame)
    root.Depth:Set(frame:GetTopmostDepth() + 1)
    Anim.Ensure(root)
    local GiveKeysBack = Typing.Take(root)
    local questions = {} -- those that are open, the newest last: what Enter means there

    function win.Close(done)
        if win.closed then
            return
        end
        win.closed = true
        RemoveInputCapture(root)
        Anim.Leave(root)
        GiveKeysBack()
        if done then
            done()
        end
    end
    function win.Cancel()
        if win.closed then
            return
        elseif o.leave then
            o.leave()
        else
            win.Close(o.onCancel)
        end
    end
    local function Enter()
        local question = questions[table.getn(questions)]
        if question then
            question.enter()
        elseif not win.closed and o.onEnter then
            o.onEnter()
        end
    end

    local children = { { 'title', id = 'heading', text = o.title, size = 18, color = C.text, at = { left = Edge, top = 20 } },
        { 'button', id = 'cross', label = '', kind = 'ghost', icon = 'close', width = 38, at = { right = 14, top = 12 },
            onClick = function() win.Cancel() end } }
    for _, child in o.children do
        table.insert(children, child)
    end
    -- the keys go to the root while no field has them: Esc closes the newest dialog, a question before the window
    UIUtil.MakeInputModal(root, Enter, function() Widgets.CloseNewest() end)
    local HandleEvent = root.HandleEvent
    root.HandleEvent = function(self, event)
        if event.Type == 'KeyDown' and not questions[1] and not win.closed and o.onKey and o.onKey(event.RawKeyCode) then
            return true
        end
        return HandleEvent(self, event)
    end

    function win.Buttons(left, right)
        local panel, all, wants = win.panel, {}, {}
        for _, side in { left, right } do
            for _, spec in side do
                local click = spec[4]
                local button = Theme.Button(panel, spec[2], function() click() end, spec[3], { height = kButton })
                LayoutHelpers.AtBottomIn(button, panel, 20)
                win.nodes[spec[1]] = button
                table.insert(all, button)
                table.insert(wants, { Scale(spec[5] or 110), function(size)
                    button.text:SetFont(button.face, size + (button.frame and 2 or 0))
                    return button.text:GetStringAdvance(button.text:GetText()) + Scale(24)
                end })
            end
        end
        local count = table.getn(all)
        local room = panel.Width() - Scale(2 * Edge + kGap * (count - 1))
        local size, widths = Share(wants, room, { 13, 12, 11, 10 })
        for i, button in all do
            button.text:SetFont(button.face, size + (button.frame and 2 or 0))
            button.Width:Set(widths[i])
        end
        local lefts, x = table.getn(left), Scale(Edge)
        for i = 1, lefts do
            local at = x
            all[i].Left:Set(function() return panel.Left() + at end)
            x = x + widths[i] + Scale(kGap)
        end
        x = Scale(Edge)
        for i = count, lefts + 1, -1 do
            local at, button = x, all[i]
            button.Left:Set(function() return panel.Right() - at - button.Width() end)
            x = x + widths[i] + Scale(kGap)
        end
    end

    -- A dialog over the window: `enter()` on Enter, `left()` when it is closed without an answer.
    local function Question(spec, enter, left)
        local question = { enter = enter }
        spec.modal = { dim = '90020508' } -- the window under it stays readable
        local cover, dialog = UI.Dialog(root, spec)
        function question.Close(done)
            for i, one in questions do
                if one == question then
                    table.remove(questions, i)
                    cover:Destroy()
                    if done then
                        done()
                    end
                    return
                end
            end
        end
        cover.Close = function() question.Close(left) end
        table.insert(questions, question)
        return question, dialog
    end
    local function Words(text)
        return { 'paragraph', text = text, size = 14, color = C.text, maxLines = 6, at = { left = Edge, right = Edge, top = 26 } }
    end
    function win.Ask(text, yes, no, labels)
        labels = labels or { yes = LOC('<LOC _Yes>Yes'), no = LOC('<LOC _No>No') }
        local question
        local function Yes() question.Close(yes) end
        question = Question({ width = 480, height = 190, children = {
            Words(text),
            { 'button', id = 'yes', label = labels.yes, kind = 'primary', width = 120, at = { right = Edge, bottom = 20 },
                onClick = Yes },
            { 'button', id = 'no', label = labels.no, width = 120, at = { leftOf = 'yes', gap = kGap, bottom = 20 },
                onClick = function() question.Close(no) end },
        } }, Yes, no)
    end
    function win.Tell(text, done)
        local question
        local function Done() question.Close(done) end
        question = Question({ width = 480, height = 190, children = {
            Words(text),
            { 'button', label = LOC('<LOC _Ok>Ok'), kind = 'primary', width = 120, at = { right = Edge, bottom = 20 },
                onClick = Done },
        } }, Done, done)
    end
    -- The game's own messages over this window (uiutil.lua QuickDialog), such as a save that can't be loaded, are its
    -- questions. False for one it has no form for.
    function root.scfaMessage(text, label1, click1, label2, click2, label3)
        if label3 or not label1 then
            return false
        elseif label2 then
            win.Ask(LOC(text), click1, click2, { yes = LOC(label1), no = LOC(label2) })
        else
            win.Tell(LOC(text), click1)
        end
        return true
    end
    function win.AskText(title, asked)
        local question, dialog
        local function Take()
            local wrong = asked.take(dialog.nodes.field.edit:GetText())
            if wrong then
                Error()
                dialog.nodes.wrong:SetText(wrong)
            else
                dialog.nodes.field.edit:AbandonFocus()
                question.Close()
            end
        end
        question, dialog = Question({ width = 480, height = 230, children = {
            { 'title', text = title, size = 16, color = C.text, at = { left = Edge, top = 22 } },
            { 'field', id = 'field', width = 480 - 2 * Edge, maxChars = asked.most, at = { left = Edge, top = 62 }, focus = true,
                onEnter = Take },
            { 'paragraph', id = 'wrong', size = 13, color = C.warn, maxLines = 4, at = { left = Edge, right = Edge, top = 106 } },
            { 'button', id = 'take', label = LOC('<LOC _Ok>Ok'), kind = 'primary', width = 120, at = { right = Edge, bottom = 20 },
                onClick = Take },
            { 'button', label = LOC('<LOC _Cancel>Cancel'), width = 120, at = { leftOf = 'take', gap = kGap, bottom = 20 },
                onClick = function() question.Close() end },
        } }, Take)
        local edit = dialog.nodes.field.edit
        edit.OnCharPressed = function(self, code)
            if asked.onChar and asked.onChar(code) then
                Error()
                return true
            end
            return false
        end
        edit.OnEscPressed = function()
            Widgets.CloseNewest()
            return true
        end
        edit:SetText(asked.text or '')
    end

    local ok, why = pcall(function()
        local cover, dialog = UI.Dialog(root, { width = o.width, height = o.height, children = children })
        cover.Close = win.Cancel
        win.panel, win.nodes = cover.panel, dialog.nodes
        dialog.nodes.cross._scfaLabel = 'close'
        o.fill(win)
    end)
    if not ok then
        root:Destroy() -- nothing half built stays over the menus: its cover takes every click
        GiveKeysBack()
        error(why, 0)
    end
    return win
end

--- Scrolls `list` (Widgets.VirtualList) so that its row `at` shows.
function BringIntoView(list, at)
    local first, shown = list:Scrolled()
    if at < first then
        list:ScrollToFloat(at)
    elseif at > first + shown - 1 then
        list:ScrollToFloat(at - shown + 1)
    end
end

--- A list's choice moved by the arrow keys: `code` pressed while `list` shows its rows; Pick(item)
--- takes the row above or below the chosen one. Returns whether it was an arrow.
function ArrowKey(list, code, Pick)
    local step = code == UIUtil.VK_DOWN and 1 or code == UIUtil.VK_UP and -1 or nil
    local count = table.getn(list.shown)
    if not step or count == 0 then
        return step ~= nil
    end
    local at = list.selectedKey and list:IndexOf(list.selectedKey)
    at = math.max(1, math.min(count, at and at + step or 1))
    local item = list.shown[at]
    list.selectedKey = item.key
    list:Paint()
    BringIntoView(list, at)
    Pick(item)
    return true
end
