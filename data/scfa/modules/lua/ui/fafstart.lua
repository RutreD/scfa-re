-- Added in our engine implementation (issue #712): the engine's own changes to FAF's interface that are on by default
-- are opt-in in a game or replay that FAF's client started, so FAF's players see FAF's interface until they choose
-- otherwise. Such an option has three states: false, true, and 'auto' (its default), which is on except there.

--- Whether FAF's client started this run (GetEngineInfo().FafClientStart); false on an engine without the field.
function FromFafClient()
    local info = rawget(_G, 'GetEngineInfo')
    if not info then
        return false
    end
    local ok, engine = pcall(info)
    return ok and type(engine) == 'table' and engine.FafClientStart == true
end

--- Whether the option `key` is on: true or false as the player set it, and 'auto' (or no value) on unless FAF's client
--- started this run.
function On(key)
    local value = import('/lua/user/prefs.lua').GetOption(key)
    if value == true or value == false then
        return value
    end
    return not FromFafClient()
end

--- Rows that joined a preset after profiles on it had been saved: the mark a profile gets, the row, its value, and
--- the preset (Ultra, 'high', when none is named).
local PresetRows = {
    { 'scfa_grass_in_ultra', 'grass_tufts', 1 },
    { 'scfa_wrecks_in_ultra', 'wreck_glow', 1 },
    { 'scfa_hitmarks_in_ultra', 'hit_marks', 1 },
    { 'scfa_relief_in_ultra', 'ground_relief', 1 },
    { 'scfa_shieldwaves_in_ultra', 'shield_ripples', 1 },
    { 'scfa_wet_units_in_ultra', 'unit_wet', 1 },
    { 'scfa_sun_disc_in_ultra', 'sun_disc', 1 },
    -- On by default, and off in Original, which keeps the shipped picture.
    { 'scfa_hidden_units_in_original', 'hidden_units', 'off', 'original' },
    { 'scfa_far_trees_in_original', 'far_trees', 0, 'original' },
}

--- The limits that Frame rate limit has as numbers.
local FixedLimits = { 60, 90, 100, 120, 144, 165, 200, 240 }

--- The state of Frame rate limit nearest to a shortest frame of so many milliseconds (FAF's Frametime, 2 to 16).
local function LimitOfFrametime(milliseconds)
    local fps = 1000 / milliseconds
    if fps >= 300 then
        return 'off' -- Unlimited
    end
    local nearest = FixedLimits[1]
    for _, limit in FixedLimits do
        if math.abs(limit - fps) < math.abs(nearest - fps) then
            nearest = limit
        end
    end
    return 'fps' .. nearest
end

--- Issue #1113: Target frame rate is what 3D resolution holds on Adaptive, and nothing else holds one. The new values of
--- the three rows for a profile from before, whose `options` have no Highest 3D resolution yet.
local function AdaptiveOf(options)
    local scale, target = tonumber(options.render_scale), tonumber(options.render_scale_fps)
    local new = {}
    if target and target <= 0 then
        -- Off, and Android's Automatic, which held the frame rate limit, are gone.
        local limit = { fps90 = 90, fps120 = 120, fps144 = 144 }
        new.render_scale_fps = target < 0 and limit[options.fps_limit] or 60
    end
    if scale == 0 then
        new.render_scale_highest = 0 -- was Automatic: no more than its 1.5 million pixels
    elseif scale and target and target > 0 and options.graphics_api ~= 'd3d11' then
        -- A frame rate was held under a size the player had picked: Adaptive, up to that size, or to the window's.
        -- Direct3D 11 holds none: the size stays.
        new.render_scale = 0
        new.render_scale_highest = scale > 100 and scale or 100
    end
    return new
end

-- The last AdaptiveOf and what it was made from, for the copy of that profile that GetCurrent took before and gave the
-- new row's default (optionslogic.lua). Used once, and not for another profile.
local adaptiveTaken = nil

--- Rows that another row took in, so that one thing has one row. What a profile held in them becomes the state of the
--- row that stayed, and they go.
local function TakeInFormerRows(options)
    -- The simple lights did something only while the others were off.
    if tonumber(options.dynamic_lights_optin) == 1 and (options.dynlights_quality or 'off') == 'off' then
        options.dynlights_quality = 'simple'
    end
    -- Rays took the place of whatever level was on, and did nothing with ambient occlusion off.
    if tonumber(options.ray_traced_ao_optin) == 1 and tonumber(options.ambient_occlusion) ~= 0 then
        options.ambient_occlusion = 'rays'
    end
    if tonumber(options.ray_water_optin) == 1 then
        options.water_reflections = 2
    end
    -- The glow of light brighter than white comes with HDR and the wide glow.
    for _, key in { 'dynamic_lights_optin', 'ray_traced_ao_optin', 'ray_water_optin', 'hdr_bloom' } do
        options[key] = nil
    end
end

--- FAF's GetCurrent saves every option's default into the profile, so most profiles hold the old defaults of these
--- options (the target priority panel on, Remastered UI look 'replay'), which would keep them on in a run FAF's client
--- started. Once per profile `options` (the profile's saved options) turns a saved old default into the new one; a value
--- the player chose otherwise stays. Returns true when it changed the table, which the caller saves.
--- A profile on a preset gets each row that joined that preset later (PresetRows) once too; a later choice stays.
function MigrateSavedDefaults(options)
    if type(options) ~= 'table' then
        return false
    end
    local changed = false
    if not options.scfa_defaults_712 then
        if options.scfa_target_priority == true then
            options.scfa_target_priority = 'auto'
        end
        if options.scfa_ui_remaster == 'replay' then
            options.scfa_ui_remaster = false
        end
        options.scfa_defaults_712 = true
        changed = true
    end
    -- The Android app has the Remastered UI look on by default (remaster.lua Default); its profiles from before hold
    -- the old default, Off, which turns On once, as above.
    if not options.scfa_defaults_android_remaster and OnAndroid() then
        if options.scfa_ui_remaster == false then
            options.scfa_ui_remaster = true
        end
        options.scfa_defaults_android_remaster = true
        changed = true
    end
    -- Issue #1186: FAF's Frametime is gone. With vertical sync off it was the limit in a match while Frame rate limit
    -- was Off, its default 8 too, so Off becomes that limit once. A profile without a Frame rate limit starts at the
    -- display's rate, unless its Frametime was changed.
    if not options.scfa_defaults_1186 then
        local milliseconds = tonumber(options.frametime)
        local limit = options.fps_limit
        local counted = limit == 'off' or ((limit == nil or limit == 'display') and milliseconds ~= 8)
        if options.vsync == 0 and milliseconds and milliseconds > 0 and counted then
            options.fps_limit = LimitOfFrametime(milliseconds)
        end
        options.scfa_defaults_1186 = true
        changed = true
    end
    if not options.scfa_defaults_1113 then
        local taken = adaptiveTaken
        adaptiveTaken = nil
        if options.render_scale_highest == nil then
            taken = { scale = options.render_scale, target = options.render_scale_fps, new = AdaptiveOf(options) }
            adaptiveTaken = taken
        end
        if taken and taken.scale == options.render_scale and taken.target == options.render_scale_fps then
            for key, value in taken.new do
                options[key] = value
            end
        else
            -- The device's class changed in this start and gave the row its size (ScfaFollowDeviceClass): that stays.
            options.render_scale_fps = AdaptiveOf({ render_scale_fps = options.render_scale_fps,
                fps_limit = options.fps_limit }).render_scale_fps or options.render_scale_fps
        end
        options.scfa_defaults_1113 = true
        changed = true
    end
    if not options.scfa_one_row_each then
        TakeInFormerRows(options)
        options.scfa_one_row_each = true
        changed = true
    end
    for _, row in PresetRows do
        local mark, key, value = row[1], row[2], row[3]
        if not options[mark] then
            if options.scfa_visual_preset == (row[4] or 'high') then
                options[key] = value
            end
            options[mark] = true
            changed = true
        end
    end
    return changed
end

--- Whether this is the Android app (look.lua Platform); false when that can't be told.
function OnAndroid()
    local ok, look = pcall(import, '/scfa/modules/lua/ui/launcher/look.lua')
    return ok and type(look) == 'table' and look.Platform ~= nil and look.Platform() == 'android' or false
end
