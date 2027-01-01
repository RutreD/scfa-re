-- Added in our engine implementation (issue #1412): the player's profiles as the menus draw them, in place of the
-- original dialog (/lua/ui/dialogs/profile.lua) when the launcher opens it. What the buttons do is profilelist.lua's. The
-- original's button to the options is left out: the launcher's page of options is where this window comes from, or one
-- click away.

local UIUtil = import('/lua/ui/uiutil.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local MenuWindow = import('/scfa/modules/lua/ui/launcher/menuwindow.lua')
local ProfileList = import('/scfa/modules/lua/ui/launcher/profilelist.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')

local C = Theme.Colors
local Edge = MenuWindow.Edge

local current = false

--- The window on screen, or false.
function Current()
    return current
end

--- Opens it over `over`; `exitBehavior()` runs as it goes. Returns the window's control.
function Open(over, exitBehavior)
    local model = ProfileList.Model()
    local win, nodes

    local function Refresh()
        local rows = {}
        for i, name in model.list do
            table.insert(rows, { key = i, name = name })
        end
        nodes.list.selectedKey = model.current
        nodes.list:SetItems(rows)
        nodes.list:Paint()
        nodes.delete:SetEnabled(model.current ~= false and table.getn(rows) > 1)
    end
    local function Use(row)
        if row.key ~= model.current then
            model.Use(row.key)
            Refresh()
        end
    end
    local function None()
        win.Tell(LOC('<LOC PROFILE_0008>You must create at least one profile'))
    end
    local function Finish()
        local waits = false
        local kept = model.Finish(function(proceed, cancel)
            waits = true
            local function Then(answer)
                return function()
                    win.Close(exitBehavior)
                    answer()
                end
            end
            win.Ask(LOC('<LOC options_0001>You have modified an option which requires you to restart Forged Alliance. ' ..
                'Selecting OK will exit the game, selecting Cancel will revert the option to its prior setting.'),
                Then(proceed), Then(cancel), { yes = LOC('<LOC _Ok>Ok'), no = LOC('<LOC _Cancel>Cancel') })
        end)
        if not kept then
            None()
        elseif not waits then
            win.Close(exitBehavior)
        end
    end
    local function Cancel()
        if model.Cancel() then
            win.Close(exitBehavior)
        else
            None()
        end
    end
    local function Create()
        win.AskText(LOC('<LOC profile_0000>Enter your Name'), { most = 20,
            onChar = function(code) return code == UIUtil.VK_TAB end, -- a tab in a name breaks multiplayer
            take = function(name)
                local wrong = model.Create(name)
                if not wrong then
                    Refresh()
                end
                return wrong
            end })
    end
    local function Delete()
        if table.getn(model.list) < 2 then
            return
        end
        win.Ask(LOC('<LOC PROFILE_0000>Are you sure you want to delete this profile?'), function()
            local gone = model.Delete()
            Refresh()
            if gone then
                win.Ask(LOC('<LOC PROFILE_0016>Would you like to move all the save game and replay files associated with this ' ..
                    'profile to the recycle bin?'), function() RemoveProfileDirectories(gone) end)
            end
        end)
    end

    local function Fill(opened)
        win, current = opened, opened
        win.model = model
        nodes = win.nodes
        local OnDestroy = win.root.OnDestroy
        win.root.OnDestroy = function(self)
            if current == win then
                current = false
            end
            OnDestroy(self)
        end
        win.Buttons({ { 'delete', LOC('<LOC PROFILE_0006>Delete'), 'danger', Delete },
            { 'create', LOC('<LOC PROFILE_0004>Create'), 'secondary', Create } }, {
            { 'cancel', LOC('<LOC _Cancel>Cancel'), 'secondary', function() win.Cancel() end },
            { 'ok', LOC('<LOC _Ok>Ok'), 'primary', Finish, 130 } })
        Refresh()
        LOG('PROFILES: open (menus), ' .. table.getn(model.list) .. ' profiles')
    end

    MenuWindow.Open(over, {
        fill = Fill,
        name = 'profiles', title = LOC('<LOC PROFILE_0001>Profile Manager'), width = 600, height = Widgets.DialogHeight(480),
        onEnter = Finish, leave = Cancel,
        onKey = function(code)
            if code == MenuWindow.Delete then
                Delete()
                return true
            end
            return MenuWindow.ArrowKey(nodes.list, code, Use)
        end,
        children = {
            { 'list', id = 'list', at = { left = Edge, right = Edge, top = 62, bottom = 74 },
                columns = { { Lang.Mark('Name'), 1, function(row) return row.name end } },
                onPick = function(row, _, double)
                    Use(row)
                    if double then
                        Finish()
                    end
                end,
                opts = { sort = false } },
        },
    })
    return win.root
end
