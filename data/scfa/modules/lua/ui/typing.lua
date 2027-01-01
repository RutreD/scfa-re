-- Added in our engine implementation (issue #1412): who has the keyboard while a window is open. A line being typed in
-- keeps every key, and the lobby's chat line always is one: a window that opens takes the keyboard from it, and gives it
-- back as it closes.

--- Takes the keyboard from the line that has it; `control` is any control of that screen. Returns the function that gives
--- it back, unless the line is gone, shows or hides otherwise than before, or another one has the keyboard by then.
function Take(control)
    local typing = control:GetCurrentFocusControl()
    if not typing or not typing.AbandonFocus then
        return function() end
    end
    typing:AbandonFocus()
    local hidden = typing:IsHidden() -- the original lobby's line is, behind the room
    return function()
        if not IsDestroyed(typing) and typing:IsHidden() == hidden and not typing:GetCurrentFocusControl() then
            typing:AcquireFocus()
        end
    end
end
