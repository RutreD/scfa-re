-- Engine hook (data/scfa, registered as a hook directory): appended to /lua/ui/dialogs/profile.lua.
--
-- Fits FAF's Profile Manager and name-entry popup into small screens (phones) and tracks whether the Profile Manager
-- is open so Options opened from it hides the recursive Profile tab.
do
    local UiScale = import('/scfa/modules/lua/ui/uiscale.lua')
    local openCount = 0

    function ScfaIsOpen()
        return openCount > 0
    end

    local baseCreateDialog = CreateDialog
    function CreateDialog(exitBehavior)
        local panel = UiScale.Fitted(640, 480, function()
            return baseCreateDialog(exitBehavior)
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
    function CreationDialog(parent, callback)
        local UIUtil = import('/lua/ui/uiutil.lua')
        return UiScale.Fitted(480, 240, function()
            local baseModal = UIUtil.MakeInputModal
            local modal = nil
            UIUtil.MakeInputModal = function(control, onEnter, onEscape)
                modal = modal or control
                return baseModal(control, onEnter, onEscape)
            end
            local ok, why = pcall(baseCreationDialog, parent, callback)
            UIUtil.MakeInputModal = baseModal
            if not ok then
                error(why, 0)
            end
            return modal
        end)
    end
end
