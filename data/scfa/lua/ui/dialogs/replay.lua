-- Engine hook (data/scfa, mounted by the engine at /scfa and registered as a hook directory): appended to FAF's
-- /lua/ui/dialogs/replay.lua, so this file's locals are FAF's.
--
-- The dialog that saves and loads replays is the window that saves and loads games with the replays in it, in the look
-- of the screen that opens it; the original one fits a window with fewer units than it is large, as a phone's
-- (saveload.lua beside this file does the same for saved games).
do
    local kDrawings = { menus = '/scfa/modules/lua/ui/launcher/savewindow.lua', battle = '/scfa/modules/lua/ui/game/saveglass.lua' }
    local fafCreateDialog = CreateDialog

    --- What the engine says (enginetext.lua) in the player's language.
    local function Said(text)
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/enginetext.lua')
        return ok and type(m) == 'table' and type(m.Say) == 'function' and m.Say(text) or text
    end

    -- FAF's own dialog closes whatever came of the save: what couldn't be saved is said on the screen behind it.
    local fafOver = false
    function CopyCurrentReplay(profile, name)
        local saved, why = _G.CopyCurrentReplay(profile, name)
        if saved == false and fafOver then
            UIUtil.ShowInfoDialog(fafOver, Said(why), '<LOC _Ok>')
        end
        return saved, why
    end

    -- What FAF's dialog does with the chosen file.
    local function Use(over, isLoad)
        return function(file, root, kill)
            if isLoad then
                if LaunchReplaySession(file.fspec) == true then
                    SetFrontEndData('replay_filename', file.fspec)
                    over:Destroy()
                    MenuCommon.MenuCleanup()
                else
                    UIUtil.ShowInfoDialog(root, LOCF('<LOC REPLAY_0000>Unable to launch replay: %s', Basename(file.fspec, true)),
                        '<LOC _Ok>')
                end
                return
            end
            local function Save()
                local saved, why = CopyCurrentReplay(file.profile, file.fname)
                if saved == false then
                    UIUtil.ShowInfoDialog(root, Said(why), '<LOC _Ok>')
                else
                    kill()
                end
            end
            if forbiddenSaveNames[string.lower(file.fname)] or forbiddenSaveNames[file.fname] then
                UIUtil.ShowInfoDialog(root, LOCF('<LOC filepicker_0005>The file %s is protected and can not be overwritten.',
                    file.fname), '<LOC _Ok>')
            elseif GetSpecialFileInfo(file.profile, file.fname, file.type) then
                UIUtil.QuickDialog(root, '<LOC filepicker_0003>A file already exits with that name. Are you sure you want to overwrite it?',
                    '<LOC _Yes>', Save, '<LOC _No>', nil, nil, nil, true, { worldCover = false, enterButton = 1, escapeButton = 2 })
            else
                Save()
            end
        end
    end

    function CreateDialog(over, isLoad, exitBehavior)
        fafOver = false
        local drawing = kDrawings[import('/scfa/modules/lua/ui/windowlook.lua').Now('replays')]
        if drawing then
            local ok, why = pcall(function() import(drawing).Open(over, isLoad, Use(over, isLoad), exitBehavior, 'Replay') end)
            if ok then
                return
            end
            WARN('REPLAY DIALOG: the updated dialog failed: ' .. tostring(why))
            pcall(function() import(drawing).Abandon() end)
        end
        import('/scfa/modules/lua/ui/uiscale.lua').Fitted(740, 620, function()
            local before = {}
            over:ApplyFunction(function(child) before[child] = true end)
            fafOver = over
            fafCreateDialog(over, isLoad, exitBehavior)
            -- FAF doesn't return the dialog: it is the new control with the brackets around it.
            local dialog = nil
            over:ApplyFunction(function(child)
                if not before[child] and child.brackets then
                    dialog = child
                end
            end)
            return dialog
        end)
    end
end
