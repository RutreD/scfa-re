-- Added in our engine implementation (issue #1412): the saved games, missions and replays as the menus draw them, in
-- place of the original dialog (/lua/ui/dialogs/saveload.lua, replay.lua) when the launcher or the lobby room opens it.
-- The list is savelist.lua's; what a choice does stays the original dialog's callback, with the same file record.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local FilePicker = import('/lua/ui/controls/filepicker.lua')
local Prefs = import('/lua/user/prefs.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local MenuWindow = import('/scfa/modules/lua/ui/launcher/menuwindow.lua')
local SaveList = import('/scfa/modules/lua/ui/savelist.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')

local Mark = Lang.Mark
local C = Theme.Colors
local Edge = MenuWindow.Edge

-- By file type: the window's name to load and to save, and what an empty list says.
local kWords = {
    SaveGame = { '<LOC _Load_Game>Load Game', '<LOC _Save_Game>Save Game', '<LOC scfa_save_0001>No saved games' },
    Replay = { '<LOC uireplay_0001>Replay', '<LOC uireplay_0003>Save Replay', '<LOC scfa_save_0002>No replays' },
}
kWords.CampaignSave = kWords.SaveGame

local kFields = { Name = 'name', Date = 'stamp', Profile = 'owner' } -- by a column's title

local current = false

--- The window on screen, or false.
function Current()
    return current
end

local function Error()
    PlaySound(Sound({ Cue = 'UI_Menu_Error_01', Bank = 'Interface' }))
end

--- Opens it over `over` with the arguments of FAF's CreateDialog: `callback(fileInfo, root, kill)` runs on Save or Load and
--- calls `kill(cancelled)` when it is done with the window; `exitBehavior(cancelled)` runs as it goes. Returns the
--- window's control, with FAF's `cancelButton`.
function Open(over, isLoad, callback, exitBehavior, fileType)
    fileType = fileType or 'SaveGame'
    local model = SaveList.Model(fileType, Prefs.GetCurrentProfile().Name, SaveList.Engine())
    local everybody = isLoad and fileType ~= 'CampaignSave' -- FAF offers other profiles' files only here
    local words = kWords[fileType]
    local win, list, edit, nodes

    local function Say(code)
        local message = code and FilePicker.errorMsg[code]
        nodes.wrong:SetText(message and LOCF(message, FilePicker.maxFilenameSize) or '')
    end
    local function Kill(cancelled)
        win.Close(function()
            if exitBehavior then
                exitBehavior(cancelled or false)
            end
        end)
    end
    local function Choose()
        local code = not model.picked and FilePicker.IsFilenameInvalid(edit:GetText()) -- a file has a name that works
        Say(code)
        if code then
            Error()
            return
        end
        edit:AbandonFocus() -- a question it asks takes Enter and Esc
        ForkThread(callback, model.Chosen(edit:GetText()), win.root, Kill)
    end
    local function PaintPicked()
        list.selectedKey = model.picked and model.picked.key or false
        list:Paint()
    end
    -- The row `entry` is chosen (false: none), and its name stands in the field.
    local function Pick(entry)
        model.Pick(entry, function(name) edit:SetText(name) end)
        PaintPicked()
    end
    local function Show()
        list:SetItems(model.list)
        Theme.SetVisible(nodes.empty, table.getn(model.list) == 0)
    end
    local function Delete()
        edit:AbandonFocus()
        if not model.picked then
            win.Tell(LOC('<LOC file_0002>You must select a file to delete first.'))
            return
        end
        local gone = model.picked
        win.Ask(LOC('<LOC file_0001>Are you sure you want to move this file to the recycle bin?'), function()
            if gone.name == Prefs.GetFromCurrentProfile(fileType) then
                Prefs.SetToCurrentProfile(fileType, nil)
            end
            model.Remove(gone)
            if not win.closed then
                Pick(false)
                Show()
            end
        end)
    end

    local function Fill(opened)
        win, current = opened, opened
        win.model = model
        nodes = win.nodes
        list, edit = nodes.list, nodes.field.edit
        local OnDestroy = win.root.OnDestroy
        win.root.OnDestroy = function(self)
            if current == win then
                current = false
            end
            OnDestroy(self)
        end

        -- "Show only my files", where FAF has it, and what is wrong with a name beside it.
        if everybody then
            local mine = Theme.Checkbox(win.panel, LOC('<LOC uifilepicker_0001>Show only my files'), function(box)
                model.Mine(box.on)
                Pick(false)
                Show()
            end)
            LayoutHelpers.AtLeftIn(mine, win.panel, Edge)
            LayoutHelpers.AtBottomIn(mine, win.panel, 106)
            mine:SetOn(true)
            nodes.mine = mine
            nodes.wrong.Left:Set(function() return mine.Right() + Theme.Scale(20) end)
        else
            nodes.wrong.Left:Set(list.Left)
        end
        local field = nodes.field -- a small screen makes the window narrower than it asked for
        field.Width:Set(function() return field.Right() - field.Left() end)

        edit.OnCharPressed = function(self, charcode)
            if FilePicker.IsCharInvalid(charcode) then
                Error()
                Say('invalidchars')
                return true
            end
            if STR_Utf8Len(self:GetText()) >= self:GetMaxChars() then
                Error()
                Say('toolong')
            else
                Say(nil)
            end
            return false
        end
        -- a typed name picks the row that has it
        nodes.field:OnChange(function(text)
            if model.Typed(text) then
                PaintPicked()
            end
        end)
        edit.OnEnterPressed = function()
            Choose()
            return true -- keeps the words
        end
        edit.OnEscPressed = function()
            win.Cancel()
            return true
        end
        local OnNonTextKeyPressed = edit.OnNonTextKeyPressed
        edit.OnNonTextKeyPressed = function(self, code, modifiers)
            if not MenuWindow.ArrowKey(list, code, Pick) then
                OnNonTextKeyPressed(self, code, modifiers)
            end
        end

        win.Buttons({ { 'delete', LOC('<LOC PROFILE_0006>Delete'), 'danger', Delete } }, {
            { 'cancel', LOC('<LOC _Cancel>Cancel'), 'secondary', win.Cancel },
            { 'choose', LOC(isLoad and '<LOC uisaveload_0001>Load' or '<LOC uisaveload_0002>Save'), 'primary', Choose, 150 } })

        list.sort:Set('Date', true)
        Show()
        edit:SetText(Prefs.GetFromCurrentProfile(fileType) or '')
        if not Theme.Touch() then -- its keyboard would cover the files
            edit:AcquireFocus()
        end
        win.root.cancelButton = { OnClick = function() win.Cancel() end } -- FAF presses it when a cinematic starts
        LOG('SAVE DIALOG: open (menus), ' .. table.getn(model.list) .. ' files')
    end

    MenuWindow.Open(over, {
        fill = Fill,
        name = 'saved games', title = LOC(isLoad and words[1] or words[2]), width = 760, height = Widgets.DialogHeight(620),
        onEnter = Choose,
        onCancel = function()
            if exitBehavior then
                exitBehavior(true)
            end
        end,
        onKey = function(code)
            if code == MenuWindow.Delete then
                Delete()
                return true
            end
            return MenuWindow.ArrowKey(list, code, Pick)
        end,
        children = {
            { 'list', id = 'list', at = { left = Edge, right = Edge, top = 62, bottom = 148 },
                columns = {
                    { Mark('Name'), 0.5, function(entry) return entry.name end },
                    { Mark('Date'), 0.26, function(entry) return entry.date end, C.muted, least = 120 },
                    { Mark('Profile'), 0.24, function(entry) return entry.owner end, C.muted },
                },
                onPick = function(entry, _, double)
                    Pick(entry)
                    if double then
                        Choose()
                    end
                end,
                opts = { order = function(entries, column, down)
                    model.SortBy(kFields[column] or 'stamp', column ~= nil and not down)
                    return entries
                end } },
            { 'label', id = 'empty', text = LOC(words[3]), size = 14, color = C.muted, at = { centerX = 0, top = 130 } },
            { 'field', id = 'field', hint = LOC('<LOC uifilepicker_0000>Filename'), maxChars = FilePicker.maxFilenameSize,
                width = 760 - 2 * Edge, at = { left = Edge, right = Edge, topFromBottom = 102 } },
            { 'text', id = 'wrong', size = 13, color = C.warn, at = { right = Edge, bottom = 115 } },
        },
    })
    return win.root
end
