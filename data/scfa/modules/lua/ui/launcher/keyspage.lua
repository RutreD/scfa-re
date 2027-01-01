-- The Options page's Key bindings tab: every action with its key, FAF's three presets (GPG's default, hotbuild,
-- alternative hotbuild), the player's own presets saved by name, and a key changed by pressing it. The bindings are
-- FAF's own (keymapper.lua: UserKeyMapName, UserKeyMap and UserDebugKeyMap in the profile), applied to the game's
-- input as each change is made, as FAF's key binding screen does on its OK.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Prefs = import('/lua/user/prefs.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T, N, Mark = Lang.T, Lang.N, Lang.Mark
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local UI = import('/scfa/modules/lua/ui/core/ui.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local KeyMapper = import('/lua/keymap/keymapper.lua')

-- FAF's presets, by the names keymapper.ResetUserKeyMapTo takes.
local kPresets = {
    { 'defaultKeyMap.lua', Mark('GPG default') },
    { 'hotbuildKeyMap.lua', Mark('Hotbuild') },
    { 'alternativeKeyMap.lua', Mark('Alternative hotbuild') },
}
local kOwnPresets = 'scfa_key_presets' -- the player's presets: {name = {base, map, debug}}

-- The keys to tap where fingers play, as a touch screen has no keyboard: the digits and letters in a keyboard's rows,
-- whose Windows key codes are their characters, with Tab and Space beside the shortest row, then F1 to F12. Sizes in
-- units, from the dialog's top left.
local kTapRows = { '1234567890', 'QWERTYUIOP', 'ASDFGHJKL', 'ZXCVBNM' }
local kTapTab, kTapSpace, kTapF1, kTapFs = 9, 32, 112, 12
local kTapModifiers = { 'Ctrl', 'Alt', 'Shift' }
local kTapLeft, kTapTop, kTapWidth, kTapHeight, kTapGap = 26, 90, 592, 40, 5

local function Lower(text)
    return string.lower(tostring(text or ''))
end

--- A key as people read it: "Ctrl + Shift + F", through FAF's key names.
local function KeyText(key)
    if not key or key == '' then
        return ''
    end
    local ok, text = pcall(function() return import('/lua/ui/dialogs/keybindings.lua').FormatKeyName(key) end)
    return ok and text or key
end

--- All keys of an action, the one that Change key replaces first: "F1, Alt + 1".
local function KeysText(keys)
    local texts = {}
    for _, key in ipairs(keys or {}) do
        table.insert(texts, KeyText(key))
    end
    return table.concat(texts, ', ')
end

--- Adds the keys to tap to `children`, the nodes of the dialog that asks for a key (`codes`: FAF's names by key code).
--- onKey(code) is a tapped key, onModifier(name, lit) a modifier that a tap lights or puts out.
local function AddTapKeys(children, codes, onKey, onModifier)
    local function AddKey(code, left, width, row)
        table.insert(children, { 'button', label = KeyText(codes[code]), width = width, height = kTapHeight,
            at = { left = left, top = kTapTop + (row - 1) * (kTapHeight + kTapGap) },
            onClick = function() onKey(code) end })
    end
    local pitch = (kTapWidth + kTapGap) / string.len(kTapRows[1])
    for row, keys in kTapRows do
        local count = string.len(keys)
        local left = kTapLeft + (kTapWidth + kTapGap - count * pitch) / 2 -- in the middle, as a keyboard's rows
        for i = 1, count do
            AddKey(string.byte(keys, i), left + (i - 1) * pitch, pitch - kTapGap, row)
        end
    end
    local lastRow = table.getn(kTapRows)
    AddKey(kTapTab, kTapLeft, 72, lastRow)
    AddKey(kTapSpace, kTapLeft + kTapWidth - 72, 72, lastRow)
    pitch = (kTapWidth + kTapGap) / kTapFs
    for i = 0, kTapFs - 1 do
        AddKey(kTapF1 + i, kTapLeft + i * pitch, pitch - kTapGap, lastRow + 1)
    end
    for i, name in kTapModifiers do
        local modifier = name -- Lua 5.0 keeps one loop variable for every pass
        table.insert(children, { 'custom', at = { left = kTapLeft + (i - 1) * 77, bottom = 23 }, make = function(parent)
            return Theme.Choice(parent, modifier, 72, function(choice)
                choice.selected = not choice.selected
                choice:Paint(true)
                onModifier(modifier, choice.selected)
            end)
        end })
    end
end

--- The preset the bindings start from: FAF's preset name as the profile keeps it.
local function BaseName()
    local name = Lower(KeyMapper.GetDefaultKeyMapName())
    for _, preset in kPresets do
        if string.find(name, Lower(preset[1]), 1, true) then
            return preset[1]
        end
    end
    return kPresets[1][1]
end

--- Puts the profile's bindings into the game's input (FAF's key screen does this on OK).
local function ApplyToInput(replaced)
    KeyMapper.SaveUserKeyMap()
    import('/scfa/modules/lua/ui/game/hotbuildsets.lua').KeysChanged(replaced)
end

--- Every action as a row (category, name, key), the categories in FAF's order; `filter` matches any of them.
local function Rows(filter)
    local categories = import('/lua/keymap/keycategories.lua')
    local order = {}
    for index, category in categories.keyCategoryOrder or {} do
        order[Lower(category)] = index
    end
    local keysOf = KeyMapper.GetKeysByAction()
    local rows = {}
    for action, info in KeyMapper.GetKeyActions() do
        local category = Lower(info.category or 'none')
        local title = categories.keyCategories[category] or categories.keyCategories[info.category or 'none'] or
            category
        local keys = keysOf[action]
        local row = {
            key = action, action = action, name = KeyMapper.GetActionName(action) or action,
            category = category, categoryTitle = LOC(title), order = order[category] or 999,
            binding = keys and keys[1], keyText = KeysText(keys),
        }
        if filter == '' or string.find(Lower(row.name), filter, 1, true) or
            string.find(Lower(row.keyText), filter, 1, true) or string.find(Lower(row.categoryTitle), filter, 1, true) or
            string.find(Lower(action), filter, 1, true) then
            table.insert(rows, row)
        end
    end
    table.sort(rows, function(a, b)
        if a.order ~= b.order then
            return a.order < b.order
        end
        return Lower(a.name) < Lower(b.name)
    end)
    -- Each category's first row says the category.
    local last = nil
    for _, row in rows do
        row.section = row.category ~= last and Theme.Upper(row.categoryTitle) or ''
        last = row.category
        row.color = (row.binding and row.binding ~= '') and C.text or C.muted
    end
    return rows
end

function Build(launcher, parent, options)
    local view = { rows = {}, selected = nil }
    options.keysView = view

    local low = Theme.Low()
    local root = Group(parent)
    root.Left:Set(parent.Left)
    root.Right:Set(parent.Right)
    root.Top:Set(function() return options.search.Bottom() + Scale(low and 8 or 16) end)
    root.Bottom:Set(parent.Bottom)
    Theme.SizeFromEdges(root)
    view.root = root

    -- Presets: FAF's three, and the player's own. In a low window one button beside the search field has them all.
    local presetCaption = not low and Theme.Text(root, Theme.Upper(T('Preset')), 10, C.muted, true) or nil
    if presetCaption then
        LayoutHelpers.AtLeftTopIn(presetCaption, root, 0, 10)
    end
    view.presetChoices = {}
    local before = nil
    for _, preset in low and {} or kPresets do
        local name, label = preset[1], T(preset[2])
        local choice = Theme.Choice(root, label, 170, function()
            view:AskPreset(name, label)
        end)
        choice.preset = name
        if before then
            local after = before
            choice.Left:Set(function() return after.Right() + Scale(8) end)
        else
            choice.Left:Set(function() return presetCaption.Right() + Scale(14) end)
        end
        LayoutHelpers.AtTopIn(choice, root, 0)
        table.insert(view.presetChoices, choice)
        before = choice
    end
    view.mineButton = Theme.Button(root, T('My presets'), function() view:OpenMine() end, 'secondary',
        { icon = 'chevronDown', width = low and 200 or 170 })
    view.mineButton.Top:Set(options.search.Top)
    if low then
        view.mineButton.Left:Set(function() return options.search.Right() + Scale(10) end)
    else
        view.saveButton = Theme.Button(root, T('Save as my preset'), function() view:AskSave() end, 'secondary',
            { icon = 'plus', width = 200 })
        -- Beside the search field (the options' Apply and Revert are gone on this tab).
        view.saveButton.Right:Set(root.Right)
        view.saveButton.Top:Set(options.search.Top)
        view.mineButton.Right:Set(function() return view.saveButton.Left() - Scale(10) end)
    end

    -- In a game: the window with the player's hotbuild sets (one key, several units), beside the presets.
    if not low and SessionIsActive() and import('/scfa/modules/lua/ui/game/glasswin.lua').Available() then
        view.setsButton = Theme.Button(root, T('Hotbuild sets'), function()
            import('/scfa/modules/lua/ui/game/hotbuildglass.lua').Show(function()
                if not IsDestroyed(root) then
                    view:Refresh()
                end
            end)
        end, 'secondary', { icon = 'keyboard', width = 200 })
        view.setsButton.Right:Set(root.Right)
        LayoutHelpers.AtTopIn(view.setsButton, root, 0)
    end

    -- The actions.
    local panel = Theme.Panel(root, C.panel, C.line)
    Theme.Brackets(panel, C.accent)
    panel.Left:Set(root.Left)
    panel.Right:Set(root.Right)
    panel.Top:Set(low and root.Top or function() return view.presetChoices[1].Bottom() + Scale(14) end)
    panel.Bottom:Set(function() return root.Bottom() - Scale(low and 20 or 56) end)
    view.list = Widgets.VirtualList(panel, {
        { Mark('Category'), 0.2, function(item) return item.section end, C.accent },
        { Mark('Action'), 0.52, function(item) return item.name end },
        { Mark('Key'), 0.28, function(item) return item.keyText ~= '' and item.keyText or T('not bound') end, C.gold },
    }, function(item, double)
        view.selected = item
        view:PaintButtons()
        if double then
            view:AskKey(item)
        end
    end, { sort = false }) -- the actions in their categories
    view.list.Left:Set(function() return panel.Left() + Scale(16) end)
    view.list.Right:Set(function() return panel.Right() - Scale(12) end)
    view.list.Top:Set(function() return panel.Top() + Scale(low and 4 or 10) end)
    view.list.Bottom:Set(function() return panel.Bottom() - Scale(low and 4 or 10) end)
    Theme.SizeFromEdges(view.list)

    -- Under the list: what is chosen, Change key and Clear key; in a low window the buttons are in the search field's row.
    view.changeButton = Theme.Button(root, T('Change key'), function() view:AskKey(view.selected) end, 'primary',
        { icon = 'keyboard', width = low and 160 or 180 })
    view.changeButton.Right:Set(root.Right)
    view.clearButton = Theme.Button(root, T('Clear key'), function() view:ClearKey(view.selected) end, 'secondary',
        { width = low and 110 or 140 })
    view.clearButton.Right:Set(function() return view.changeButton.Left() - Scale(10) end)
    view.status = Theme.Cell(root, low and 12 or 13, C.muted)
    view.status.Left:Set(root.Left)
    if low then
        view.changeButton.Top:Set(options.search.Top)
        view.clearButton.Top:Set(options.search.Top)
        view.status.Right:Set(root.Right)
        LayoutHelpers.AtBottomIn(view.status, root, 0)
    else
        LayoutHelpers.AtBottomIn(view.changeButton, root, 6)
        LayoutHelpers.AtBottomIn(view.clearButton, root, 6)
        view.status.Right:Set(function() return view.clearButton.Left() - Scale(16) end)
        LayoutHelpers.AtVerticalCenterIn(view.status, view.changeButton)
    end

    ----------------------------------------------------------------------------------------------------------------

    function view:Say(text, color)
        self.statusText, self.statusColor = text, color or C.muted
        Theme.SetText(self.status, text or '')
        Theme.SetColor(self.status, self.statusColor)
    end

    function view:PaintButtons()
        local entry = self.selected
        self.changeButton:SetEnabled(entry ~= nil)
        self.clearButton:SetEnabled(entry ~= nil and entry.binding ~= nil and entry.binding ~= '')
        if entry then
            self:Say(Theme.Clicks('%s: %s. Double-click or Change key to set another.', entry.name,
                entry.keyText ~= '' and entry.keyText or T('not bound')))
        end
    end

    function view:Refresh()
        local filter = Lower(options.search.edit:GetText())
        self.rows = Rows(filter)
        self.list:SetItems(self.rows)
        -- The selection survives a refresh by its action.
        if self.selected then
            local wanted = self.selected.action
            self.selected = nil
            for _, row in self.rows do
                if row.action == wanted then
                    self.selected = row
                end
            end
        end
        self.list.selectedKey = self.selected and self.selected.key or false
        self.list:Paint()
        local base = BaseName()
        local own = Prefs.GetFromCurrentProfile('UserKeyMap') ~= nil
        for _, choice in self.presetChoices do
            choice.selected = choice.preset == base
            choice:Paint(false)
        end
        local count = 0
        for _ in Prefs.GetFromCurrentProfile(kOwnPresets) or {} do
            count = count + 1
        end
        if low then
            for _, preset in kPresets do
                if preset[1] == base then
                    self.mineButton:SetLabel(T(preset[2]))
                end
            end
        else
            self.mineButton:SetLabel(count > 0 and T('My presets (%d)', count) or T('My presets'))
            self.mineButton:SetEnabled(count > 0)
        end
        self:PaintButtons()
        if not self.selected and not self.statusText then
            local actions = table.getn(self.rows)
            self:Say(own and N(actions, '%d action, with your own changes. Pick one to change its key.',
                '%d actions, with your own changes. Pick one to change its key.') or
                N(actions, '%d action. Pick one to change its key.', '%d actions. Pick one to change its key.'))
        end
    end

    --- A yes/no question over the launcher; yes runs `onYes`.
    local function Confirm(title, text, yesText, onYes)
        return (UI.Dialog(launcher.root, { width = 520, height = 220, children = {
            { 'title', text = title, size = 16, color = C.text, at = { left = 26, top = 22 } },
            { 'paragraph', text = text, size = 14, color = C.muted, at = { left = 26, right = 26, top = 64 } },
            { 'button', id = 'yes', label = yesText, kind = 'primary', width = 200, at = { right = 26, bottom = 22 },
                onClick = function(dialog)
                    dialog:Close()
                    onYes()
                end },
            { 'button', label = T('Cancel'), kind = 'secondary', width = 120, at = { leftOf = 'yes', gap = 12, bottom = 22 },
                onClick = function(dialog) dialog:Close() end },
        } }))
    end

    --- FAF's preset `name` in place of the bindings (the player's own changes go, unless saved as a preset first).
    function view:UsePreset(name, label)
        KeyMapper.ResetUserKeyMapTo(name)
        ApplyToInput(true)
        LOG('LAUNCHER: key bindings: the ' .. tostring(label or name) .. ' preset')
        self:Say(T('The %s preset is in use.', tostring(label or name)), C.good)
        self:Refresh()
    end

    function view:AskPreset(name, label)
        if Prefs.GetFromCurrentProfile('UserKeyMap') == nil and BaseName() == name then
            return
        end
        Confirm(T('Use the %s preset', label),
            T("Every key binding becomes the %s preset's. Changes of your own go, unless you save them as a preset " ..
            'first.', label), T('Use %s', label), function() view:UsePreset(name, label) end)
    end

    --- Saves the bindings as the player's preset `name` (replacing one of that name).
    function view:SavePreset(name)
        local presets = Prefs.GetFromCurrentProfile(kOwnPresets) or {}
        presets[name] = { base = BaseName(), map = KeyMapper.GetCurrentKeyMap(), debug = KeyMapper.GetUserDebugKeyMap() }
        Prefs.SetToCurrentProfile(kOwnPresets, presets)
        if rawget(_G, 'SavePreferences') then
            SavePreferences()
        end
        LOG('LAUNCHER: key bindings saved as ' .. name)
        self:Say(T('Saved as your preset "%s".', name), C.good)
        self:Refresh()
    end

    function view:AskSave()
        local function Save(dialog)
            local name = dialog.nodes.field.edit:GetText()
            if string.find(name, '%S') then
                dialog:Close()
                view:SavePreset(name)
            end
        end
        UI.Dialog(launcher.root, { width = 480, height = 230, children = {
            { 'title', text = T('Save as my preset'), style = 'title', at = { left = 26, top = 22 } },
            { 'field', id = 'field', width = 428, hint = T('A name for these key bindings'), maxChars = 40,
                at = { left = 26, top = 84 }, focus = true, onEnter = Save },
            { 'button', id = 'save', label = T('Save'), kind = 'primary', width = 160, icon = 'check',
                at = { right = 26, bottom = 22 }, onClick = Save },
            { 'button', label = T('Cancel'), kind = 'secondary', width = 120, at = { leftOf = 'save', gap = 12, bottom = 22 },
                onClick = function(dialog) dialog:Close() end },
        } })
    end

    --- The player's preset `name` in place of the bindings.
    function view:LoadPreset(name)
        local preset = (Prefs.GetFromCurrentProfile(kOwnPresets) or {})[name]
        if not preset then
            return
        end
        Prefs.SetToCurrentProfile('UserKeyMapName', preset.base or kPresets[1][1])
        Prefs.SetToCurrentProfile('UserKeyMap', preset.map)
        Prefs.SetToCurrentProfile('UserDebugKeyMap', preset.debug)
        ApplyToInput(true)
        LOG('LAUNCHER: key bindings from the preset ' .. name)
        self:Say(T('Your preset "%s" is in use.', name), C.good)
        self:Refresh()
    end

    function view:DeletePreset(name)
        local presets = Prefs.GetFromCurrentProfile(kOwnPresets) or {}
        presets[name] = nil
        Prefs.SetToCurrentProfile(kOwnPresets, presets)
        if rawget(_G, 'SavePreferences') then
            SavePreferences()
        end
        self:Say(T('Your preset "%s" is deleted.', name))
        self:Refresh()
    end

    function view:OpenMine()
        local items = {}
        if low then
            local base = BaseName()
            for _, preset in kPresets do
                table.insert(items, { T(preset[2]), key = 'preset', name = preset[1],
                    color = preset[1] == base and C.accent or C.text })
            end
            table.insert(items, { T('Save as my preset'), key = 'save', color = C.text })
        end
        local names = {}
        for name in Prefs.GetFromCurrentProfile(kOwnPresets) or {} do
            table.insert(names, name)
        end
        table.sort(names)
        for _, name in names do
            table.insert(items, { T('Use "%s"', name), key = 'use', name = name, color = C.text })
        end
        for _, name in names do
            table.insert(items, { T('Delete "%s"', name), key = 'delete', name = name, color = C.bad })
        end
        return Widgets.Dropdown(self.mineButton, items, function(item)
            if item.key == 'preset' then
                view:AskPreset(item.name, item[1])
            elseif item.key == 'save' then
                view:AskSave()
            elseif item.key == 'use' then
                Confirm(T('Use your preset'), T('Every key binding becomes your preset "%s".', item.name),
                    T('Use it'), function() view:LoadPreset(item.name) end)
            else
                Confirm(T('Delete your preset'),
                    T('Your preset "%s" goes. The key bindings in use stay.', item.name),
                    T('Delete'), function() view:DeletePreset(item.name) end)
            end
        end, { width = 300 })
    end

    --- Binds `key` (FAF's spelling, "Ctrl-Shift-F") to the row's action; the key's other action loses it.
    function view:Assign(entry, key)
        KeyMapper.SetUserKeyMapping(key, entry.binding, entry.action)
        -- FAF's own rule: an order's Shift action follows its key ("attack" brings "shift_attack").
        local target = KeyMapper.GetShiftAction(entry.action, 'orders')
        if target and not KeyMapper.ContainsKeyModifiers(key) then
            KeyMapper.SetUserKeyMapping('Shift-' .. key, target.key, target.name)
        end
        ApplyToInput()
        LOG('LAUNCHER: key bindings: ' .. key .. ' for ' .. entry.action)
        self:Say(T('%s is on %s now.', entry.name, KeyText(key)), C.good)
        self:Refresh()
    end

    function view:ClearKey(entry)
        if not entry or not entry.binding then
            return
        end
        KeyMapper.ClearUserKeyMapping(entry.binding)
        local target = KeyMapper.GetShiftAction(entry.action, 'orders')
        if target and target.key then
            KeyMapper.ClearUserKeyMapping(target.key)
        end
        ApplyToInput()
        self:Say(T('%s has no key now.', entry.name))
        self:Refresh()
    end

    --- Waits for a key (with Ctrl, Alt and Shift as held) for the row's action, as FAF's key screen does.
    function view:AskKey(entry)
        if not entry then
            return
        end
        local pattern = nil
        local catcher, dialog
        local touch = Theme.Touch()
        local codes = KeyMapper.GetKeyCodeLookup()
        local names = import('/lua/keymap/keynames.lua').keyNames
        local function Close()
            catcher:AbandonKeyboardFocus()
            dialog:Close()
        end
        local children = {
            { 'title', text = touch and T('Tap a key') or T('Press a key'), at = { left = 26, top = touch and 12 or 22 } },
            { 'text', text = touch and T('For %s. Tap Ctrl, Alt or Shift too for a combination.', entry.name) or
                T('For %s. Hold Ctrl, Alt or Shift with it for a combination.', entry.name),
                style = 'muted', at = { left = 26, right = 26, top = touch and 36 or 60 } },
            { 'label', id = 'key', text = entry.binding and KeyText(entry.binding) or '...', style = 'key',
                at = touch and { right = 26, top = 8 } or { centerX = 0, top = 100 } },
            { 'paragraph', id = 'clash', style = 'warn', at = { left = 26, right = 26, top = touch and 56 or 150 } },
            -- Takes the keys while the dialog is open; the buttons made after it stay on top for the mouse.
            { 'custom', make = function(parent)
                catcher = Group(parent)
                LayoutHelpers.FillParent(catcher, parent)
                catcher:AcquireKeyboardFocus(false)
            end },
            { 'button', id = 'assign', label = T('Use this key'), kind = 'primary', width = 200, icon = 'check',
                at = { right = 26, bottom = 22 }, onClick = function()
                    if pattern then
                        Close()
                        view:Assign(entry, pattern)
                    end
                end },
            { 'button', label = T('Cancel'), kind = 'secondary', width = 120, at = { leftOf = 'assign', gap = 12, bottom = 22 },
                onClick = Close },
        }
        local lit, last = {}, nil -- the modifiers tapped, and the last key's code
        if touch then
            AddTapKeys(children, codes, function(code) view.TakeKey(code, lit) end, function(modifier, on)
                lit[modifier] = on
                if last then
                    view.TakeKey(last, lit)
                end
            end)
        end
        local cover
        cover, dialog = UI.Dialog(launcher.root, { width = touch and kTapLeft * 2 + kTapWidth or 560,
            height = touch and 380 or 270, children = children })
        cover.Close = Close
        local keyText, clash, assign = dialog.nodes.key, dialog.nodes.clash, dialog.nodes.assign
        assign:SetEnabled(false)
        --- A key pressed: its pattern (FAF's "Ctrl-Alt-Shift-Key" order) and who else has it.
        function view.TakeKey(code, modifiers)
            local key = codes[code]
            if not key then
                return
            end
            last = code
            local text = ''
            if key ~= 'Ctrl' and modifiers.Ctrl then
                text = text .. names['11'] .. '-'
            end
            if key ~= 'Alt' and modifiers.Alt then
                text = text .. names['12'] .. '-'
            end
            if key ~= 'Shift' and modifiers.Shift then
                text = text .. names['10'] .. '-'
            end
            if key == 'Esc' and pattern == key then
                Close() -- Esc can be chosen as any key; the second one leaves, and so does a phone's Back
                return
            end
            pattern = text .. key
            Theme.SetText(keyText, KeyText(pattern))
            assign:SetEnabled(true)
            local details = KeyMapper.GetKeyMappingDetails()[pattern]
            clash:SetText(details and details.id ~= entry.action and
                T('%s is in use for "%s". It moves to %s, and that action keeps no key.', KeyText(pattern),
                tostring(details.name), entry.name) or '',
                C.warn)
        end
        catcher.HandleEvent = function(self, event)
            if event.Type == 'KeyDown' then
                view.TakeKey(event.RawKeyCode, event.Modifiers)
                return true
            end
            return false
        end
        view.keyDialog = { Close = Close, Use = function() assign.onClick() end }
        return cover
    end

    return view
end
