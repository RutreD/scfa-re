-- Engine hook (data/scfa, mounted at /scfa): appended to FAF's /lua/keymap/hotbuild.lua.
--
-- Hotbuild sets (/scfa/modules/lua/ui/game/hotbuildsets.lua): what a press of a set's key does. It is here because it
-- shares FAF's cycle: the row of pictures, the time after which it starts over, and the Shift and Alt versions. So do
-- the taps on a build icon in the touch scheme Griff Enhanced (docs/playing/TOUCH_CONTROLS.md).

--- The build icon of `id` was tapped, with builders selected: the building to plan. The first tap's is the icon's own,
--- and each further one's within FAF's cycle time that of the next tech (hotbuildsets.lua TechsOf).
function ScfaTap(id)
    local selection = GetSelectedUnits()
    local _, _, buildable = GetUnitCommandData(selection)
    local techs = import('/scfa/modules/lua/ui/game/hotbuildsets.lua').TechsOf(id,
        EntityCategoryGetUnitList(ModifyBuildables(buildable, selection)), unitkeygroups)
    local count = table.getn(techs)
    hideCycleMap()
    if count == 1 then
        -- What ended the last cycle's time with the row above: the next tap on its icon starts over.
        cyclePos = 0
        return id
    end
    cycleUnits(count, id, techs, selection)
    -- FAF's place for the row, three quarters down the screen, is over the panel's tabs on a phone or a tablet. In FAF's
    -- left layout the panel is a column beside the row, which stays there.
    local panel = Construction.controls.constructionGroup
    cycleMap.Top:Set(function()
        local own = GetFrame(0).Bottom() * .75
        if panel.Right() <= cycleMap.Left() or panel.Left() >= cycleMap.Right() then
            return own
        end
        return math.min(own, panel.Top() - cycleMap.Height())
    end)
    hotbuildCyclePreview()
    return techs[cyclePos]
end

--- The key of `set` was pressed: selected engineers take its next row, factories build the row of their layer and tech.
function ScfaPress(set)
    local selection = GetSelectedUnits()
    if not selection then
        return
    end
    local Sets = import('/scfa/modules/lua/ui/game/hotbuildsets.lua')
    local shift = IsKeyDown('Shift')
    local modifier = shift and 'Shift' or IsKeyDown('MENU') and 'Alt' or ''
    hideCycleMap()
    local engineers = EntityCategoryFilterDown(categories.ENGINEER - categories.STRUCTURE + categories.xrl0403, selection)
    if not table.empty(engineers) then
        local _, _, buildable = GetUnitCommandData(selection)
        local presses = Sets.Presses(set, string.lower(engineers[1]:GetBlueprint().General.FactionName),
            EntityCategoryGetUnitList(ModifyBuildables(buildable, selection)))
        local count = table.getn(presses)
        if count == 0 then
            return
        end
        local icons = {}
        for i, press in presses do
            icons[i] = press.icon
        end
        cycleUnits(count, Sets.ActionOf(set), icons, selection, modifier)
        hotbuildCyclePreview()
        local press = presses[cyclePos]
        ClearBuildTemplates()
        CommandMode.StartCommandMode('build', { name = press.unit })
        if press.data then
            SetActiveBuildTemplate(press.data)
        end
        return
    end

    local units = TranslateExFacUnits(selection) or selection
    local orders = Sets.Orders(set, units, shift and 5 or 1, function(group)
        local _, _, buildable = GetUnitCommandData(group)
        return EntityCategoryGetUnitList(buildable)
    end)
    -- one order for the whole selection goes to it as it is; else each group is selected for its own
    local whole = units == selection and table.getn(orders) == 1 and
        table.getn(orders[1].units) == table.getn(selection)
    for _, order in orders do
        if not whole then
            SelectUnits(order.units)
        end
        for _, item in order.items do
            IssueBlueprintCommand('UNITCOMMAND_BuildFactory', item.id, item.count)
        end
    end
    if orders[1] then
        if not whole then
            SelectUnits(selection)
        end
        Construction.RefreshUI()
    end
end
