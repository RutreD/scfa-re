-- Engine hook (data/scfa, registered as a hook directory): appended to /lua/ui/dialogs/profile.lua.
--
-- Opened from the launcher, the profiles are a window of the menus (/scfa/modules/lua/ui/launcher/profilewindow.lua).
-- Fits FAF's Profile Manager and name-entry popup into small screens (phones) and tracks whether the Profile Manager
-- is open so Options opened from it hides the recursive Profile tab.
do
    local UiScale = import('/scfa/modules/lua/ui/uiscale.lua')
    local openCount = 0

    function ScfaIsOpen()
        return openCount > 0
    end

    local baseCreateDialog = CreateDialog
    function CreateDialog(...)
        local args = arg
        local panel = nil
        if import('/scfa/modules/lua/ui/windowlook.lua').Now('profiles') == 'menus' then
            local ok, made = pcall(function()
                return import('/scfa/modules/lua/ui/launcher/profilewindow.lua').Open(args[2] or GetFrame(0), args[1])
            end)
            if ok then
                panel = made
            else
                WARN('PROFILES: the menus\' window failed: ' .. tostring(made))
            end
        end
        panel = panel or UiScale.Fitted(640, 480, function()
            return baseCreateDialog(unpack(args))
        end)
        if panel then
            openCount = openCount + 1
            local counted = true
            local baseOnDestroy = panel.OnDestroy
            panel.OnDestroy = function(self)
                if counted then
                    counted = false
                    openCount = math.max(0, openCount - 1)
                end
                if baseOnDestroy then
                    baseOnDestroy(self)
                end
            end
        end
        return panel
    end

    local baseCreationDialog = CreationDialog
    function CreationDialog(...)
        local args = arg
        local UIUtil = import('/lua/ui/uiutil.lua')
        return UiScale.Fitted(480, 240, function()
            local baseModal = UIUtil.MakeInputModal
            local modal = nil
            UIUtil.MakeInputModal = function(control, onEnter, onEscape)
                modal = modal or control
                return baseModal(control, onEnter, onEscape)
            end
            local ok, why = pcall(baseCreationDialog, unpack(args))
            UIUtil.MakeInputModal = baseModal
            if not ok then
                error(why, 0)
            end
            return modal
        end)
    end
end
