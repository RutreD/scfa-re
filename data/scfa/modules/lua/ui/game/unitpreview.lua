-- The changelog preview's overlay in the game: which copy is which, each change of the changelog with what the
-- preview does with it (put back on the BEFORE copy, or why not), Restart (the fight from the start) and Back to the
-- launcher (Esc too). The scene itself: /scfa/modules/lua/sim/unitpreview.lua.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Shared = import('/scfa/modules/lua/sim/unitpreview.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local langMod
local function Lang()
    if langMod == nil then
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
    end
    return langMod or nil
end
local function T(text, ...)
    local m = Lang()
    if m then return m.T(text, unpack(arg)) end
    return arg.n > 0 and string.format(text, unpack(arg)) or text
end

local function TranslateWhy(why)
    if type(why) ~= 'string' or why == '' then
        return ''
    end
    if why == 'a cost or build time: not seen in a fight' then
        return T('a cost or build time: not seen in a fight')
    elseif why == 'not put back in the preview' then
        return T('not put back in the preview')
    elseif why == 'the unit has no such weapon value' then
        return T('the unit has no such weapon value')
    elseif why == 'the unit has no such value' then
        return T('the unit has no such value')
    end
    local _, _, val = string.find(why, '^changed again later: now (.+)$')
    if val then
        return T('changed again later: now %s', val)
    end
    return why
end

local panel = nil
local kBeforeColor = 'ffff9a3c' -- the BEFORE copy's range ring
local kAfterColor = 'ff3cd3ff'  -- the AFTER copy's

--- The copies' range rings around them, every frame, in the main world view (FAF's WorldView shapes, UI_DrawCircle).
local rings = {}
local ringShape = {
    OnRender = true,
    Render = function(self, delta)
        for _, ring in rings do
            local unit = GetUnitById(ring.id)
            if unit and not unit:IsDead() and ring.range and ring.range > 0 then
                UI_DrawCircle(unit:GetPosition(), ring.range, ring.before and kBeforeColor or kAfterColor, 0.3)
            end
        end
    end,
    Destroy = function(self) end,
}

--- The sim's scene (UserSync hook): which units the rings go around and how far.
function OnScene(scene)
    rings = scene.rings or {}
    local view = import('/lua/ui/game/worldview.lua').viewLeft
    if view and rawget(view, 'AddShape') or (view and view.AddShape) then
        view:AddShape(ringShape, 'scfa_preview_rings')
    end
    LOG('UNIT PREVIEW: ' .. table.getn(rings) .. ' range rings')
end

local function Back()
    LOG('UNIT PREVIEW: back to the launcher')
    ExitGame()
end

function Open(preview)
    local root = GetFrame(0)
    local bp = __blueprints[preview.unit]
    local plan = bp and Shared.Plan(preview, bp) or {}

    Theme.UseGameSkin()
    panel = Theme.Panel(root, C.panel, C.line, 'pop')
    Theme.Brackets(panel, C.accent)
    panel.Depth:Set(function() return root.Depth() + 500 end)
    -- On the left under the game's economy and menu bars: the scene stays in sight on the right.
    LayoutHelpers.SetWidth(panel, 470)
    panel.Left:Set(function() return root.Left() + Scale(12) end)
    panel.Top:Set(function() return root.Top() + Scale(150) end)

    local x = 18
    local caption = Theme.Caption(panel, T('Changelog preview') .. (preview.version and ('  -  ' .. preview.version) or ''), C.accent)
    LayoutHelpers.AtLeftTopIn(caption, panel, x, 16)
    local name = Theme.Text(panel, (preview.name or preview.unit or '') .. '  -  ' .. string.upper(preview.unit or ''), 16,
        C.text, true)
    name.Left:Set(caption.Left)
    name.Top:Set(function() return caption.Bottom() + Scale(6) end)
    local legend = Theme.Text(panel, T('BEFORE (top, orange ring): old values put back.  AFTER (bottom, cyan ring): as now.'),
        11, C.muted)
    legend.Left:Set(caption.Left)
    legend.Top:Set(function() return name.Bottom() + Scale(6) end)

    local before = legend
    local rows = 0
    for _, item in plan do
        local row = Group(panel)
        row:DisableHitTest()
        row.Left:Set(function() return panel.Left() + Scale(x) end)
        row.Right:Set(function() return panel.Right() - Scale(x) end)
        local after = before
        row.Top:Set(function() return after.Bottom() + Scale(rows == 0 and 12 or 4) end)
        LayoutHelpers.SetHeight(row, 20)
        row.Width:Set(function() return row.Right() - row.Left() end)
        local label = Theme.Text(row, item.label, 12, C.text)
        LayoutHelpers.AtLeftIn(label, row, 0)
        LayoutHelpers.AtVerticalCenterIn(label, row)
        local values = Theme.Text(row, (item.oldText or tostring(item.old)) .. '  ->  ' .. (item.newText or tostring(item.new)),
            12, C.gold)
        values.Left:Set(function() return row.Left() + Scale(120) end)
        LayoutHelpers.AtVerticalCenterIn(values, row)
        local state = Theme.Cell(row, 11, item.shown and C.good or C.subtle)
        state.Left:Set(function() return row.Left() + Scale(220) end)
        state.Right:Set(row.Right)
        LayoutHelpers.AtVerticalCenterIn(state, row)
        Theme.SetText(state, item.shown and T('old value on BEFORE') or TranslateWhy(item.why))
        before = row
        rows = rows + 1
    end
    if rows == 0 then
        local none = Theme.Text(panel, T('This change lists no values the preview can show.'), 12, C.subtle)
        none.Left:Set(caption.Left)
        none.Top:Set(function() return legend.Bottom() + Scale(12) end)
        before = none
    end

    local back = Theme.Button(panel, T('Back to launcher'), Back, 'primary', { icon = 'arrowLeft', width = 190 })
    local restart = Theme.Button(panel, T('Restart fight'), function()
        SimCallback({ Func = 'ScfaPreviewRestart', Args = {} })
    end, 'secondary', { icon = 'refresh', width = 150 })
    local last = before
    back.Right:Set(function() return panel.Right() - Scale(x) end)
    back.Top:Set(function() return last.Bottom() + Scale(16) end)
    restart.Right:Set(function() return back.Left() - Scale(10) end)
    restart.Top:Set(back.Top)
    panel.Height:Set(function() return back.Bottom() - panel.Top() + Scale(16) end)

    import('/lua/ui/uimain.lua').SetEscapeHandler(Back)

    local shown = 0
    for _, item in plan do
        shown = shown + (item.shown and 1 or 0)
    end
    LOG('UNIT PREVIEW: overlay for ' .. tostring(preview.unit) .. ': ' .. shown .. ' of ' .. table.getn(plan) ..
        ' changes put back')

    -- The launcher's screens walk (/launcherpreviewtest): a look at the fight, then back to the launcher.
    if GetCommandLineArg('/launcherpreviewtest', 0) then
        ForkThread(function()
            WaitSeconds(14)
            local lines = {}
            for _, item in plan do
                table.insert(lines, item.label .. ' ' .. (item.shown and 'shown' or ('not shown: ' .. tostring(item.why))))
            end
            LOG('UNIT PREVIEW TEST: ' .. table.concat(lines, '; '))
            -- /launchergamemenutest: the game's menu (Esc's tab) in the launcher's look, its Options (the game's own
            -- dialog with the remastered look off, ours with it on or on a phone), the Key bindings tab, closed again.
            if GetCommandLineArg('/launchergamemenutest', 0) then
                local GameMenu = import('/scfa/modules/lua/ui/game/gamemenu.lua')
                local FafOptions = import('/lua/ui/dialogs/options.lua')
                local fafCreate = FafOptions.CreateDialog
                local fafOpened = false
                FafOptions.CreateDialog = function(...)
                    fafOpened = true
                    return fafCreate(unpack(arg))
                end
                import('/lua/ui/game/tabs.lua').ToggleTab('main')
                WaitSeconds(1.5)
                local menu = GameMenu.Current()
                local labels = {}
                for _, button in (menu and menu.buttons or {}) do
                    table.insert(labels, button.action)
                end
                LOG('GAME MENU TEST: menu ' .. (menu and 'open' or 'not open') .. ': ' .. table.concat(labels, ', '))
                WaitSeconds(2)
                -- /launchergamemenuaction <action>: that entry instead of Options (KeyBindings)
                local press = GetCommandLineArg('/launchergamemenuaction', 1)
                press = press and press[1] or 'Options'
                -- KeyOverOptions: Options, then the key-bindings hotkey twice over it
                local overOptions = press == 'KeyOverOptions'
                if overOptions then
                    press = 'Options'
                end
                if press == 'KeyHotkey' then -- the key-bindings hotkey (FAF's keyactions.lua), with the menu closed
                    menu:Close()
                    import('/lua/ui/dialogs/keybindings.lua').CreateUI()
                end
                for _, button in (menu and menu.buttons or {}) do
                    if button.action == press then
                        button.onClick(button)
                    end
                end
                WaitSeconds(2)
                if overOptions then
                    local Keys = import('/lua/ui/dialogs/keybindings.lua')
                    for pass = 1, 2 do
                        Keys.CreateUI()
                        WaitSeconds(1.5)
                        local over = GameMenu.CurrentOptions()
                        LOG('GAME MENU TEST: hotkey over options ' .. pass .. ': ' ..
                            (over and ('open, tab ' .. tostring(over.view and over.view.tab)) or 'closed'))
                    end
                end
                local dialog = GameMenu.CurrentOptions()
                local view = dialog and dialog.view
                LOG('GAME MENU TEST: options window ' .. (dialog and 'ours' or (fafOpened and "the game's own" or 'none')) ..
                    ', remastered look ' .. tostring(import('/scfa/modules/lua/ui/remaster/remaster.lua').Enabled()) ..
                    ', launcher look ' .. import('/scfa/modules/lua/ui/launcher/look.lua').Name())
                LOG('GAME MENU TEST: options ' .. (dialog and 'open' or 'not open') .. ', menu closed ' ..
                    tostring(GameMenu.Current() == false) .. ', tab ' .. tostring(view and view.tab) .. ', rows ' ..
                    tostring(view and view.Shown and view:Shown()))
                WaitSeconds(2)
                if view and view.Refresh then -- the launcher's page (the remastered window has no Key bindings tab)
                    view.tab = 'keys'
                    view.top = 1
                    view:Refresh()
                end
                WaitSeconds(2)
                LOG('GAME MENU TEST: keys tab ' .. tostring(view and view.tab) .. ', keys view ' ..
                    tostring(view and view.keysView ~= nil))
                WaitSeconds(2)
                if dialog then
                    dialog:Close()
                end
                if fafOpened then
                    FafOptions.OnNISBegin() -- its Cancel
                end
                FafOptions.CreateDialog = fafCreate
                WaitSeconds(1)
                LOG('GAME MENU TEST: closed, options ' .. tostring(GameMenu.CurrentOptions() == false))
            end
            SimCallback({ Func = 'ScfaPreviewRestart', Args = {} })
            WaitSeconds(4)
            LOG('UNIT PREVIEW TEST: restarted')
            WaitSeconds(2)
            Back()
        end)
    end
end
