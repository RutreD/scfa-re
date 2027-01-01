-- Hook appended to FAF's unitviewdetail.lua. Keep its weapon calculations,
-- modded blueprints and localization. Only the wheel's private text target
-- collects blocks. Stock calls continue to create the usual Maui controls.
if rawget(_G, 'Touch_Screen') and Touch_Screen() then
    local originalLines = CreateLines
    local target
    function CreateLines(control, blocks)
        if target and control == target then
            target.blocks = blocks
            return
        end
        return originalLines(control, blocks)
    end

    function GriffDetailBlocks(bp, measure, enhancement)
        local collector = {Value = {measure}}
        local previousOptions = options
        -- Use the full armament description for an explicit request only.
        -- Do not write to the profile or its shared options table.
        options = setmetatable({gui_render_armament_detail = 1}, {__index = previousOptions})
        target = collector
        local id = enhancement or bp.BlueprintId
        if enhancement then bp = nil end
        local ok, why = pcall(WrapAndPlaceText, bp, nil, id, collector)
        target = nil
        options = previousOptions
        if not ok then
            error(why)
        end
        return collector.blocks or {}
    end

    local mode = import('/scfa/modules/lua/ui/griff/griffmode.lua')
    local originalShow, originalEnhancement = Show, ShowEnhancement
    function Show(bp, builder, id)
        if mode.running then
            if mode.info then
                mode.preview = bp
                mode.enhancement = false
            end
            return
        end
        return originalShow(bp, builder, id)
    end

    function ShowEnhancement(bp, id, icon, prefix, unit)
        if not mode.running then
            return originalEnhancement(bp, id, icon, prefix, unit)
        end
        if mode.info and bp and id and icon then
            -- FAF uses the base unit's description key for presets.
            mode.enhancement = string.gsub(id, "_[^_]*$", "") .. "-" .. icon
            mode.preview = bp
        end
    end
end
