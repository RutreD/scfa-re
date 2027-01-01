-- Engine hook (data/scfa, appended to FAF's /lua/ui/game/construction.lua): with the touch scheme Griff (issue #480,
-- docs/playing/TOUCH_CONTROLS.md "The draft"), a build icon of this panel puts its building into Griff's draft instead of FAF's
-- ghost (griff.lua BuildIconClicked, after FAF's own handler). The panel's buttons take the handler when they are made,
-- after this runs. FAF's build mode keys arm the build mode themselves (buildmode.lua) and never come here; a
-- template's key comes without a mouse button (BuildTemplate) and a template's click is no build item's, so both stay
-- FAF's.
do
    local fafOnClickHandler = OnClickHandler
    local warned = false
    function OnClickHandler(button, modifiers)
        -- The icon's item is taken before FAF's handler runs: its RefreshUI puts the panel's grid back on its first page
        -- and gives each button the item of its slot there, so on a page further on (the T1 engineer's radar and sonar
        -- are its last icons) the button no longer holds the building whose build mode it armed, and the draft would
        -- never open.
        local item = button.Data
        local grid = controls.choices
        local page = grid and grid.top
        fafOnClickHandler(button, modifiers)
        if not rawget(_G, 'Griff_Wanted') or not Griff_Wanted() then
            return
        end
        local ok, why = pcall(function()
            if import('/scfa/modules/lua/ui/griff/griff.lua').BuildIconClicked(item, modifiers) and grid.top ~= page then
                -- Further taps are for the same icon, so it stays under the finger.
                grid.top = page
                grid:CalcVisible()
            end
        end)
        if not ok and not warned then
            warned = true
            WARN('Griff: a build icon: ' .. tostring(why))
        end
    end
end

-- Only expose the buttons of the current production panel. FAF reuses extraBtn1 to save a
-- template on the selection and templates tabs. The wheel must never send a repeat click there.
function GriffProductionControls()
    local tab = controls.constructionTab
    if not tab or IsDestroyed(tab) or not tab:IsChecked() or not sortedOptions then return end
    local repeatButton
    if activeTab and not IsDestroyed(activeTab) and nestedTabKey and nestedTabKey[activeTab.ID] == 'construction' then
        repeatButton = controls.extraBtn1
    end
    return sortedOptions.selection, controls.extraBtn2, repeatButton
end
