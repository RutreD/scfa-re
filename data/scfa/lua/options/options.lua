-- Engine hook (data/scfa, mounted by the engine at /scfa and
-- registered as a hook directory): appended to /lua/options/options.lua.
--
-- Adds the renderer choice to the Video tab. The engine reads the option
-- `graphics_api` once, when it creates the device (CScApp::CreateDevice), so a
-- change needs a restart; `restart = true` makes the options screen say so and
-- offer it. `auto` takes the newest renderer that starts (Direct3D 12, Vulkan,
-- Direct3D 11, Direct3D 9). A command-line switch (/d3d9, /d3d11, /d3d12,
-- /vulkan, /D3D10) overrides the option, and a chosen renderer that cannot
-- start falls back to Direct3D 9.
--
-- The entry, FAF's too, shows only the renderers this build has (ScfaRenderers); with a single one, as on Linux,
-- macOS and Android, there is nothing to choose and the entry is left out.
--
-- FAF's own options.lua may carry these entries (issue #327); an entry whose key
-- is already in the tab is left out here, so it shows once, with FAF's text.
--
-- A Video entry of this engine's graphics additions carries `advanced = true`: the options screen lists it
-- under the Advanced header, after the original game's entries, with the render feature registry's entries
-- (optionslogic.lua, ScfaGroupAdvanced).

local function HasOptionKey(items, key)
    for _, item in items do
        if item.key == key then
            return true
        end
    end
    return false
end

do
    local graphicsApi = {
        title = "Graphics API",
        key = 'graphics_api',
        type = 'toggle',
        default = 'auto',
        restart = true,
        tip = "The renderer the game draws with. Automatic uses the newest one this PC can start. "
            .. "Takes effect after a restart; if the chosen renderer cannot start, the game uses Direct3D 9.",
        custom = {
            states = {
                { text = "<LOC OPTIONS_GRAPHICS_API_AUTO>Automatic (newest available)", key = 'auto' },
                { text = "Direct3D 9", key = 'd3d9' },
                { text = "Direct3D 11", key = 'd3d11' },
                { text = "Direct3D 12", key = 'd3d12' },
                { text = "Vulkan", key = 'vulkan' },
            },
        },
    }

    local video = options and options.video
    if video and video.items and not HasOptionKey(video.items, graphicsApi.key) then
        -- After Vertical Sync, with the other display settings; at the end of
        -- the tab when that entry is missing.
        local position = table.getn(video.items) + 1
        for index, item in video.items do
            if item.key == 'vsync' then
                position = index + 1
                break
            end
        end
        table.insert(video.items, position, graphicsApi)
    end
end

-- Issue #1186: FAF's Frametime set the shortest frame too, beside Frame rate limit (moho/render/FrameLimiter.cpp), and
-- nobody could tell which one counted. That one is the only one now; what a profile had set is taken over once
-- (MigrateSavedDefaults in modules/lua/ui/fafstart.lua).
do
    local items = options and options.video and options.video.items
    for index, item in items or {} do
        if item.key == 'frametime' then
            table.remove(items, index)
            break
        end
    end
end

-- Issue #566: where and on which card the game draws. Display (key display_monitor): the display full screen and
-- Borderless window go on, applied at once (SC_Display); Automatic keeps the display the window is on. Graphics card
-- (key graphics_adapter): the card the renderer draws on, by name, after a restart; Automatic takes the fastest (a
-- discrete card before an integrated one on Vulkan; on Windows' Direct3D the card Windows gives the game). The engine
-- fills both lists when the renderer has started (moho::SetupDisplayAndCardSettings); the states here are what an
-- options screen shows before that.
do
    local video = options and options.video
    if video and video.items then
        local display = {
            title = "Display",
            key = 'display_monitor',
            type = 'toggle',
            default = 0,
            verify = true,
            set = function(key, value, startup)
                if not startup then
                    ConExecute("SC_Display " .. tostring(value or 0))
                end
            end,
            custom = {
                states = {
                    { text = "Automatic (where the window is)", key = 0 },
                },
            },
        }
        local card = {
            title = "Graphics card",
            key = 'graphics_adapter',
            type = 'toggle',
            default = 'auto',
            restart = true,
            custom = {
                states = {
                    { text = "Automatic (the fastest)", key = 'auto' },
                },
            },
        }
        -- A new profile starts in a borderless window at the display's own resolution, not in FAF's (and retail's)
        -- 1024x768 full screen, which changes the display's mode. The engine sets the same default with the list.
        for _, item in video.items do
            if item.key == 'primary_adapter' then
                item.default = 'borderless'
                -- What FAF saves in place of 'overridden', the default while the command line sets the mode: 1024x768.
                item.ignore = function(value)
                    if value == 'overridden' then
                        return 'borderless'
                    end
                end
                local states = item.custom and item.custom.states
                local listed = false
                for _, state in states or {} do
                    listed = listed or state.key == 'borderless'
                end
                if states and not listed then
                    table.insert(states, 1, { text = "Borderless window (desktop resolution)", key = 'borderless' })
                end
                break
            end
        end
        -- Display before Primary Adapter: a change of both moves the game first, then sets the mode there.
        if not HasOptionKey(video.items, display.key) then
            local position = 1
            for index, item in video.items do
                if item.key == 'primary_adapter' then
                    position = index
                    break
                end
            end
            table.insert(video.items, position, display)
        end
        -- The card next to the Graphics API, which also takes a restart.
        if not HasOptionKey(video.items, card.key) then
            local position = table.getn(video.items) + 1
            for index, item in video.items do
                if item.key == 'graphics_api' then
                    position = index + 1
                    break
                end
            end
            table.insert(video.items, position, card)
        end
    end
end

-- After the card, which takes its place from the Graphics API's.
do
    local renderers = rawget(_G, 'ScfaRenderers')
    local items = options and options.video and options.video.items
    if renderers and items then
        local built, count = { auto = true }, 0
        for _, key in renderers() do
            built[key] = true
            count = count + 1
        end
        for index, item in items do
            if item.key == 'graphics_api' then
                if count < 2 then
                    table.remove(items, index)
                else
                    local states = {}
                    for _, state in item.custom.states do
                        if built[state.key] then
                            table.insert(states, state)
                        end
                    end
                    item.custom.states = states
                end
                break
            end
        end
    end
end

-- The replay viewer's keyframes: saved game states it moves back to. Compressed, in replay_keyframes next to the exe
-- (scfa_replay_keyframes in the temporary folder when the exe's folder can't be written).
do
    local gameplay = options and options.gameplay
    if gameplay and gameplay.items then
        local function Add(item)
            if not HasOptionKey(gameplay.items, item.key) then
                table.insert(gameplay.items, item)
            end
        end
        Add({
            title = "Replay keyframe cache (MB)",
            key = 'replay_keyframe_budget',
            type = 'slider',
            default = 2048,
            tip = "Disk space a replay may use for its saved positions, in the replay_keyframes folder next to the game, or in "
                .. "scfa_replay_keyframes in the system's temporary folder when the game's folder can't be written. "
                .. "Over this, the oldest are thinned out, and moving far back takes longer. Cleared when the next replay starts.",
            set = function(key, value, startup)
                ConExecute("replay_KeyframeMaxMB " .. tostring(value))
            end,
            custom = {
                min = 256,
                max = 16384,
                inc = 256,
            },
        })
        Add({
            title = "Replay keyframe spacing (seconds)",
            key = 'replay_keyframe_spacing',
            type = 'slider',
            default = 30,
            tip = "Game time between a replay's saved positions. Closer ones make moves shorter and use more of the cache. "
                .. "The background preparation takes a new value from the next replay.",
            set = function(key, value, startup)
                ConExecute("replay_KeyframeEvery " .. tostring(math.floor(value) * 10))
            end,
            custom = {
                min = 10,
                max = 300,
                inc = 10,
            },
        })
        Add({
            title = "Replay background preparation",
            key = 'replay_keyframe_prepare',
            type = 'toggle',
            default = 1,
            tip = "A hidden low-priority copy of the game saves positions ahead of a replay you watch, so a first jump forward "
                .. "can load one. Off saves CPU, and jumps forward play through the game instead.",
            set = function(key, value, startup)
                ConExecute("replay_PrepareKeyframes " .. tostring(value))
            end,
            custom = {
                states = {
                    {text = "<LOC _On>", key = 1},
                    {text = "<LOC _Off>", key = 0},
                },
            },
        })
    end
end

-- Transport cargo pre-orders and drop ghosts (ui_TransportPreOrders):
do
    local command = 'ui_TransportPreOrders'
    local function Supported()
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local gameplay = options and options.gameplay
    if Supported() and gameplay and gameplay.items and not HasOptionKey(gameplay.items, 'transport_preorders') then
        local entry = {
            title = "Transport Cargo Pre-orders",
            key = 'transport_preorders',
            type = 'toggle',
            default = 0,
            tip = "Allow issuing pre-orders and previewing drop ghosts for units inside transports.",
            set = function(key, value, startup)
                -- A missing or malformed preference takes the default (off).
                if value ~= 1 then
                    value = 0
                end
                ConExecute("ui_TransportPreOrders " .. tostring(value))
            end,
            custom = {
                states = {
                    { text = "<LOC _On>", key = 1 },
                    { text = "<LOC _Off>", key = 0 },
                },
            },
        }

        local position = table.getn(gameplay.items) + 1
        for index, item in ipairs(gameplay.items) do
            if item.key == 'assist_to_upgrade' or item.title == '<LOC OPTIONS_0323>Commands' then
                position = index + 1
                break
            end
        end
        table.insert(gameplay.items, position, entry)
    end
end

-- Planned factory pre-orders (ui_FactoryPreOrders): off unless the player turns it on.
do
    local command = 'ui_FactoryPreOrders'
    local function Supported()
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local gameplay = options and options.gameplay
    if Supported() and gameplay and gameplay.items and not HasOptionKey(gameplay.items, 'factory_preorders') then
        local entry = {
            title = "Planned Factory Pre-orders",
            key = 'factory_preorders',
            type = 'toggle',
            default = 0,
            tip = "Select a factory an engineer is ordered to build before it is started, and give it build orders, "
                .. "a rally point and repeat. They are sent to the factory when its construction starts.",
            set = function(key, value, startup)
                -- A missing or malformed preference takes the default (off).
                if value ~= 1 then
                    value = 0
                end
                ConExecute("ui_FactoryPreOrders " .. tostring(value))
            end,
            custom = {
                states = {
                    { text = "<LOC _On>", key = 1 },
                    { text = "<LOC _Off>", key = 0 },
                },
            },
        }

        local position = table.getn(gameplay.items) + 1
        for index, item in ipairs(gameplay.items) do
            if item.key == 'transport_preorders' or item.key == 'assist_to_upgrade' then
                position = index + 1
                break
            end
        end
        table.insert(gameplay.items, position, entry)
    end
end

-- Queue over reclaim and over dying structures (ui_QueueOverReclaim, ui_QueueOverDying): client-only placement checks,
-- assist orders from factories to the units they make (ui_ShareFactoryAssist), and where a building goes whose place is
-- taken (ui_SnapBlockedBuildings): off unless the player turns them on. Own units shown acting on an order before the
-- server has answered (net_ClientPredict): on unless the player turns it off.
do
    local function Supported(command)
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local function Toggle(command, key, title, tip)
        return {
            title = title,
            key = key,
            type = 'toggle',
            default = 0,
            tip = tip,
            set = function(key, value, startup)
                -- A missing or malformed preference takes the default (off).
                if value ~= 1 then
                    value = 0
                end
                ConExecute(command .. " " .. tostring(value))
            end,
            custom = {
                states = {
                    { text = "<LOC _On>", key = 1 },
                    { text = "<LOC _Off>", key = 0 },
                },
            },
        }
    end

    local gameplay = options and options.gameplay
    if gameplay and gameplay.items then
        local entries = {}
        if Supported('ui_QueueOverReclaim') and not HasOptionKey(gameplay.items, 'queue_over_reclaim') then
            table.insert(entries, Toggle('ui_QueueOverReclaim', 'queue_over_reclaim', "Queue Over Reclaim",
                "Allow placing a building over a structure that one of your queued reclaim orders targets, "
                .. "to replace a misplaced factory, a power generator or an extractor."
                .. " Only in games where every player runs this engine."))
        end
        if Supported('ui_QueueOverDying') and not HasOptionKey(gameplay.items, 'queue_over_dying') then
            table.insert(entries, Toggle('ui_QueueOverDying', 'queue_over_dying', "Queue Over Dying Structures",
                "Allow placing a building over a destroyed structure while it is still collapsing. "
                .. "The engineer goes there and builds as soon as the structure is gone."
                .. " Only in games where every player runs this engine."))
        end
        if Supported('ui_ShareFactoryAssist') and not HasOptionKey(gameplay.items, 'share_factory_assist') then
            table.insert(entries, Toggle('ui_ShareFactoryAssist', 'share_factory_assist',
                "Factory Assist Orders",
                "Allow factories to issue assist orders for produced units (target assistance or ground rally point). " ..
                "Assisting another factory as the first command copies its build queue; queuing with Shift makes " ..
                "produced units assist it."))
        end
        if Supported('ui_ShareFactoryAssistDisableQueueCopy') and not HasOptionKey(gameplay.items, 'share_factory_assist_disable_queue_copy') then
            table.insert(entries, Toggle('ui_ShareFactoryAssistDisableQueueCopy', 'share_factory_assist_disable_queue_copy',
                "Factory Assist: Skip Build Queue Copy",
                "With Factory Assist Orders enabled, assisting another factory as the first command makes produced " ..
                "units assist it instead of copying its build queue."))
        end
        -- Not where the game takes a touch screen's fingers: a building stays where it is tapped.
        local touch = rawget(_G, 'Touch_Screen') and Touch_Screen()
        if not touch and Supported('ui_SnapBlockedBuildings')
            and not HasOptionKey(gameplay.items, 'snap_blocked_buildings') then
            table.insert(entries, Toggle('ui_SnapBlockedBuildings', 'snap_blocked_buildings', "Snap Blocked Buildings",
                "A building that can't be placed because another one is in the way moves beside it, to the nearest place "
                .. "without a gap. Places that give an adjacency bonus come first, and the cursor decides the side. "
                .. "A place that is free is never changed."))
        end
        if Supported('net_ClientPredict') and not HasOptionKey(gameplay.items, 'client_predict') then
            local entry = Toggle('net_ClientPredict', 'client_predict', "Faster Unit Response",
                "In games on a game server, your units usually start acting on an order on your screen before the "
                .. "server has answered (client prediction). Off: your units are shown exactly where the server has "
                .. "them, and act on an order about 0.6 to 1 second after the click, depending on your ping. The game "
                .. "itself is the same either way.")
            entry.default = 1
            entry.set = function(key, value, startup)
                -- On is the engine's own default: at the start only Off is set, so a /con on the command line holds.
                if value == 0 then
                    ConExecute('net_ClientPredict 0')
                elseif not startup then
                    ConExecute('net_ClientPredict 1')
                end
            end
            table.insert(entries, entry)
        end

        local position = table.getn(gameplay.items) + 1
        for index, item in ipairs(gameplay.items) do
            if item.key == 'factory_preorders' or item.key == 'transport_preorders'
                or item.key == 'assist_to_upgrade' then
                position = index + 1
                if item.key == 'factory_preorders' then
                    break
                end
            end
        end
        for offset, entry in ipairs(entries) do
            table.insert(gameplay.items, position + offset - 1, entry)
        end
    end
end

-- Allied intel range rings (range_RenderAlliedIntel): merge allied Radar, Sonar, Omni, and CounterIntel into overlays.
do
    local command = 'range_RenderAlliedIntel'
    local function Supported()
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local gameplay = options and options.gameplay
    if Supported() and gameplay and gameplay.items and not HasOptionKey(gameplay.items, 'allied_intel_ranges') then
        local entry = {
            title = "Allied Intel Range Rings",
            key = 'allied_intel_ranges',
            type = 'toggle',
            default = 1,
            tip = "Include allied Radar, Sonar, Omni, and Counter-Intel rings in range overlays (buildings only or all units).",
            set = function(key, value, startup)
                if value ~= 0 and value ~= 1 and value ~= 2 then
                    value = 1
                end
                ConExecute("range_RenderAlliedIntel " .. tostring(value))
            end,
            custom = {
                states = {
                    { text = "<LOC _Off>", key = 0 },
                    { text = "Buildings only", key = 1 },
                    { text = "All units", key = 2 },
                },
            },
        }

        local position = table.getn(gameplay.items) + 1
        for index, item in ipairs(gameplay.items) do
            if item.key == 'queue_over_reclaim' then
                position = index + 1
                break
            end
        end
        table.insert(gameplay.items, position, entry)
    end
end

-- Queue editing from the game view (ui_QueueReorder, ui_QueueTakeFirstKeepsRest): client-only,
-- sent as ordinary orders. Older executables have neither command, so neither option is shown.
-- Queue editing is off unless the player turns it on, so the game plays like the original by default.
do
    local function Supported(command)
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local function Toggle(command, key, title, tip, default)
        return {
            title = title,
            key = key,
            type = 'toggle',
            default = default,
            tip = tip,
            set = function(key, value, startup)
                -- A missing or malformed preference takes the default.
                if value ~= 0 and value ~= 1 then
                    value = default
                end
                ConExecute(command .. " " .. tostring(value))
            end,
            custom = {
                states = {
                    { text = "<LOC _On>", key = 1 },
                    { text = "<LOC _Off>", key = 0 },
                },
            },
        }
    end

    local gameplay = options and options.gameplay
    if gameplay and gameplay.items then
        local entries = {}
        if Supported('ui_AssistConstructionOrders') and not HasOptionKey(gameplay.items, 'assist_construction_orders') then
            table.insert(entries, Toggle('ui_AssistConstructionOrders', 'assist_construction_orders',
                "Assist Construction Orders",
                "Allow engineers to assist queued or unbuilt building blueprints by right-clicking them directly, " ..
                "or by issuing an explicit Repair order on the blueprint.", 0))
        end
        if Supported('ui_QueueReorder') and not HasOptionKey(gameplay.items, 'queue_reorder') then
            table.insert(entries, Toggle('ui_QueueReorder', 'queue_reorder', "Queue Editing",
                "Hold Shift and Alt and right-click a queued order to make the selected units do it first. " ..
                "Hold Alt when you drop a dragged order on another one to move it there in the queue. " ..
                "Off while Alt forces attack-move.", 0))
        end
        if Supported('ui_QueueTakeFirstKeepsRest') and not HasOptionKey(gameplay.items, 'queue_take_first_keeps_rest') then
            table.insert(entries, Toggle('ui_QueueTakeFirstKeepsRest', 'queue_take_first_keeps_rest',
                "Queue Editing: Keep Earlier Orders",
                "On: an order done first goes to the front and the units keep the orders that were before it. " ..
                "Off: those units drop the orders that were before it.", 1))
        end
        if Supported('ui_ReclaimPropZoom') and not HasOptionKey(gameplay.items, 'reclaim_prop_zoom') then
            table.insert(entries, {
                title = "Reclaim Prop Selection Zoom",
                key = 'reclaim_prop_zoom',
                type = 'slider',
                default = 150,
                tip = "Camera zoom threshold below which props (trees, rocks, wrecks) can be picked for reclaim. Default: 150.",
                set = function(key, value, startup)
                    value = tonumber(value) or 150
                    if value < 10 or value > 1000 then
                        value = 150
                    end
                    ConExecute("ui_ReclaimPropZoom " .. tostring(value))
                end,
                custom = {
                    min = 10,
                    max = 1000,
                    inc = 10,
                },
            })
        end

        local position = table.getn(gameplay.items) + 1
        for index, item in ipairs(gameplay.items) do
            if item.key == 'transport_preorders' or item.key == 'assist_to_upgrade' then
                position = index + 1
                if item.key == 'transport_preorders' then
                    break
                end
            end
        end
        for offset, entry in ipairs(entries) do
            table.insert(gameplay.items, position + offset - 1, entry)
        end
    end
end


-- Local rendering only. Older executables must neither show this option nor
-- receive an unknown command when preferences are applied at startup.
do
    local command = 'ren_SplatBudgetTier'
    local function Supported()
        -- The engine's Lua reports C functions as 'cfunction'.
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local video = options and options.video
    if video and video.items and Supported() then
        local position = table.getn(video.items) + 1
        local present = false
        for index, item in ipairs(video.items) do
            if item.key == 'splat_budget_tier' then
                present = true
            elseif item.key == 'fidelity' then
                position = index + 1
            end
        end
        if not present then
            table.insert(video.items, position, {
                title = 'Ground splat limit',
                key = 'splat_budget_tier',
                advanced = true,
                type = 'toggle',
                default = 0,
                set = function(key, value, startup)
                    if not Supported() then
                        return
                    end
                    -- Do not concatenate unvalidated preference text into a command.
                    if value ~= 0 and value ~= 1 and value ~= 2 and value ~= 3 then
                        value = 0
                    end
                    ConExecute(command .. ' ' .. tostring(value))
                end,
                custom = {
                    states = {
                        { text = 'Original', key = 0 },
                        { text = 'Enhanced (about 4x)', key = 1 },
                        { text = 'Very high (about 10x)', key = 2 },
                        { text = 'Extreme (about 20x)', key = 3 },
                    },
                },
            })
        end
    end
end

-- Shadow maps up to 4096, for the renderers newer than Direct3D 9. The engine holds Direct3D 9 at 2048 (Shadow::Init).
do
    local video = options and options.video
    if video and video.items then
        for _, item in video.items do
            if item.key == 'shadow_resolution' and item.custom then
                item.custom.max = 4096
                break
            end
        end
    end
end

-- The Graphics preset (scfa_visual_preset; its keys original, balanced, enhanced, high show as Low, Medium, High,
-- Ultra) sets FAF's own quality rows too, so one choice sets the whole tab and FAF's Fidelity presets row can go
-- (optionslogic.lua). Each level takes the rows FAF's preset of the same name set (Low, Medium, High, Ultra); units
-- take the shaders modern lighting reaches only at High fidelity. Texture detail counts down (0 is the sharpest).
-- Medium has High's shaders and textures: with FAF's Medium ones the water is flat and the ground soft. On a phone and a
-- weak computer it has FAF's (optionslogic.lua ScfaClassDefaults).
do
    local video = options and options.video
    local levels = {
        fidelity = { original = 0, balanced = 2, enhanced = 2, high = 2 },
        shadow_quality = { original = 0, balanced = 1, enhanced = 2, high = 3 },
        texture_level = { original = 2, balanced = 0, enhanced = 0, high = 0 },
        level_of_detail = { original = 0, balanced = 1, enhanced = 2, high = 2 },
        render_skydome = { original = 0, balanced = 1, enhanced = 1, high = 1 },
    }
    if video and video.items then
        for _, item in video.items do
            if levels[item.key] ~= nil and not item.presetKeys then
                item.presetKeys = levels[item.key]
            end
        end
    end
end

-- Fast enlarging (ren_RenderScaleFast), on Android: with 3D resolution on Automatic or below 100 %, one pass brings the
-- world to the screen in place of the upscale, sharpening, FXAA and Post passes. On until the player turns it off.
do
    local function Supported(command)
        -- The engine's Lua reports C functions as 'cfunction'.
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local video = options and options.video
    if video and video.items and Supported('ren_RenderScaleFast') then
        table.insert(video.items, {
            title = 'Fast enlarging',
            key = 'render_scale_fast',
            follows = 'render_scale',
            type = 'toggle',
            default = 1,
            tip = 'With 3D resolution on Adaptive or below 100 %: one pass brings the world to the screen in '
                .. 'place of the upscale, its sharpening, the colour grading\'s and FXAA, much faster on a large screen '
                .. 'such as a tablet\'s. '
                .. 'The picture is a little softer and FXAA is left out; the interface stays sharp. SMAA, temporal '
                .. 'anti-aliasing or Sharpening above Low keep the usual passes.',
            set = function(key, value, startup)
                ConExecute('ren_RenderScaleFast ' .. (tonumber(value) == 1 and '1' or '0'))
            end,
            custom = {
                states = {
                    { text = '<LOC _On>', key = 1 },
                    { text = '<LOC _Off>', key = 0 },
                },
            },
        })
    end
end

-- HDR lighting (ren_Hdr, ren_HdrCurve), on Direct3D 11, 12 and Vulkan: off until the player turns it on.
do
    local function Supported(command)
        -- The engine's Lua reports C functions as 'cfunction'.
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local video = options and options.video
    if video and video.items and Supported('ren_Hdr') then
        local position = table.getn(video.items) + 1
        for index, item in ipairs(video.items) do
            if item.key == 'atmosphere' then
                position = index + 1
            end
        end
        table.insert(video.items, position, {
            title = 'HDR lighting',
            key = 'hdr',
            advanced = true,
            follows = 'atmosphere',
            type = 'toggle',
            default = 0,
            presetKeys = { original = 0, balanced = 0, enhanced = 0, high = 1 }, -- High: Film
            tip = 'Direct3D 12 and Vulkan: the world is lit with room above white, so explosions, the sun and bright '
                .. 'lights keep their detail. Soft changes only the brightest parts; Film shapes the whole picture like a film camera, '
                .. 'which also shifts the colours of selection brackets and range rings.',
            set = function(key, value, startup)
                local mode = tonumber(value) or 0
                if mode == 2 then
                    ConExecute('ren_HdrCurve 2')
                elseif mode == 1 then
                    ConExecute('ren_HdrCurve 1')
                end
                ConExecute('ren_Hdr ' .. (mode > 0 and '1' or '0'))
            end,
            custom = {
                states = {
                    { text = 'Soft', key = 2 },
                    { text = 'Film', key = 1 },
                    { text = '<LOC _Off>', key = 0 },
                },
            },
        })
    end
end

-- Computed sky and clouds (ren_SkySim, ren_Clouds) on Direct3D 12 and Vulkan, and weather (ren_Weather) on
-- Direct3D 9, 12 and Vulkan: off until the player turns them on.
do
    local function Supported(command)
        -- The engine's Lua reports C functions as 'cfunction'.
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local video = options and options.video
    if video and video.items and Supported('ren_SkySim') then
        local position = table.getn(video.items) + 1
        for index, item in ipairs(video.items) do
            if item.key == 'hdr' or item.key == 'atmosphere' then
                position = index + 1
            end
        end
        table.insert(video.items, position, {
            title = 'Sky look',
            key = 'sky_sim',
            advanced = true,
            follows = 'hdr',
            type = 'toggle',
            default = 0,
            presetKeys = { original = 0, balanced = 0, enhanced = 0, high = 2 }, -- High: with clouds
            tip = 'Direct3D 12 and Vulkan: a sky lit by the map\'s sun, in the map\'s own colours, with or without '
                .. 'clouds. Clouds show only above the horizon, never over the battlefield.',
            set = function(key, value, startup)
                local mode = tonumber(value) or 0
                ConExecute('ren_Clouds ' .. (mode == 2 and '1' or '0'))
                ConExecute('ren_SkySim ' .. (mode > 0 and '1' or '0'))
            end,
            custom = {
                states = {
                    { text = 'With clouds', key = 2 },
                    { text = 'Clear sky', key = 1 },
                    { text = 'Classic', key = 0 },
                },
            },
        })
        -- The clouds' moving shadows darken the whole battlefield in turn: a choice of their own, off by default and
        -- left alone by the visual presets.
        local nextPosition = position + 1
        if Supported('ren_CloudShadows') then
            table.insert(video.items, nextPosition, {
                title = 'Cloud shadows',
                key = 'cloud_shadows',
                advanced = true,
                follows = 'sky_sim',
                type = 'toggle',
                default = 0,
                tip = 'Direct3D 12 and Vulkan, with Sky look on With clouds: the clouds\' shadows drift over '
                    .. 'the ground and the units, darkening the picture where they pass.',
                set = function(key, value, startup)
                    local level = tonumber(value) or 0
                    ConExecute('ren_CloudShadows ' .. (level == 2 and '0.45' or (level == 1 and '0.25' or '0')))
                end,
                custom = {
                    states = {
                        { text = 'Full', key = 2 },
                        { text = 'Light', key = 1 },
                        { text = '<LOC _Off>', key = 0 },
                    },
                },
            })
            nextPosition = nextPosition + 1
        end
        -- Grass (grass_tufts) is a render feature now (VisualPresetFeatures.cpp): the Ultra preset turns it on.
        if Supported('ren_Weather') then
            table.insert(video.items, nextPosition, {
                title = 'Weather',
                key = 'weather',
                advanced = true,
                follows = 'sky_sim',
                type = 'toggle',
                default = 0,
                tip = 'Direct3D 9, 12 and Vulkan: rain, snow or a storm on any map, seen only by you. Wet ground and '
                    .. 'snow build up over a minute. Fades out when zoomed far out so units stay easy to see. '
                    .. '"From the map" shows the weather set by the author of the map; "Changing" lets rain come '
                    .. 'and go by itself.',
                set = function(key, value, startup)
                    ConExecute('ren_Weather ' .. tostring(tonumber(value) or 0))
                end,
                custom = {
                    states = {
                        { text = 'Rain', key = 1 },
                        { text = 'Snow', key = 2 },
                        { text = 'Storm', key = 3 },
                        { text = 'From the map', key = 4 },
                        { text = 'Changing', key = 5 },
                        { text = '<LOC _Off>', key = 0 },
                    },
                },
            })
        end
    end
end

-- The Visual preset (scfa_visual_preset), water quality, reflections, caustics, simulation and detail (water_quality,
-- water_reflections, water_caustics, water_sim, water_detail) and the sharper near shadows (shadow_cascades) are entries
-- of the render feature registry too (src/moho/render/VisualPresetFeatures.cpp): the engine picks their defaults for
-- the graphics card (issue #553).

-- Texture filtering (texture_anisotropy), anti-aliasing (fxaa_on), temporal anti-aliasing (taa), sharpening
-- (sharpen_level), colour grading (grade_on), the wide glow (bloom_wide_level), the render scale (render_scale), sun
-- shafts and height fog (atmosphere) and the ray-traced bounce light (ray_bounce_optin) are Options > Video entries of the render feature registry (src/moho/render/ImageQualityFeatures.cpp, optionslogic.lua), which lists each for the graphics
-- API that is running. The ones that were Lua blocks here keep their option keys and number keys, so saved profiles keep working.

-- Ambient occlusion: the entry (key 'ambient_occlusion') is built from the engine's render feature registry
-- (src/moho/render/AmbientOcclusion.cpp, optionslogic.lua) for the graphics API that runs, one option for every
-- occlusion kernel: Off, Standard (ren_Ao's own, the old On), the GTAO levels Low, Medium and High, and Ray traced
-- (ren_RayAo) where the graphics card traces rays. The keys of Off ("0") and Standard ("-1") are the values the old
-- On / Off toggle stored. Rows that other rows took in (the ray-traced ambient light and water reflections, the simple
-- lights, the HDR bloom) are moved over by MigrateSavedDefaults (/scfa/modules/lua/ui/fafstart.lua).

-- Interface text (ren_MsdfText), on every renderer: MSDF fonts (multi-channel signed distance fields: one atlas per
-- font, sharp at any size and scale) or the original Windows (GDI) glyphs. A mod's own font has no GDI version and keeps
-- its atlas either way. Shown only by an engine that has the commands. While the remastered UI look is on, text uses
-- MSDF fonts whatever is chosen here (/scfa/modules/lua/ui/interfacetext.lua): with the look On the options screens
-- show the row as MSDF fonts and locked; with In replays, replays use them.
-- Built here, among the Video entries FAF's own copy sits with, and moved to Interface after the look below.
do
    local InterfaceText = import('/scfa/modules/lua/ui/interfacetext.lua')

    local video = options and options.video
    if video and video.items and InterfaceText.Supported('ren_MsdfText')
        and InterfaceText.Supported('ren_MsdfTextMinSize') then
        -- FAF's options.lua carries this entry too (FAForever/fa#7372), with a third choice, Small text original: the
        -- entry is taken over here with the two choices and the remastered look's rule.
        -- found in Video, where FAF puts it, or in Interface, should FAF move it there
        local item = nil
        for _, tab in { video, options.ui } do
            for _, existing in tab and tab.items or {} do
                if existing.key == 'interface_text' then
                    item = existing
                    break
                end
            end
            if item then
                break
            end
        end
        if not item then
            item = { title = 'Interface text', key = 'interface_text', type = 'toggle' }
            table.insert(video.items, item)
        end
        item.default = 2
        item.tip = 'MSDF fonts is a modern scalable font renderer built on multi-channel signed distance fields: text '
            .. 'stays sharp at any size of the interface. Original draws text with the Windows glyphs, as the original '
            .. 'game does. The remastered UI look always uses MSDF fonts.'
        -- Original first: the game's options window draws two choices as a switch, the second one lit.
        item.custom = {
            states = {
                { text = '<LOC OPTIONS_INTERFACE_TEXT_ORIGINAL>Original', key = 0 },
                { text = '<LOC OPTIONS_INTERFACE_TEXT_MSDF>MSDF fonts', key = 2 },
            },
        }
        item.set = function(key, value, startup)
            InterfaceText.Apply(value)
        end
        item.locked = InterfaceText.Locked
    end
end

-- FAF's UI Scale controls the HUD. The launcher and lobby have their own layout
-- and text choices. Only the HUD can follow the display after initial setup.
do
    if rawget(_G, 'GetDisplayScale') then
        local UiScale = import('/scfa/modules/lua/ui/uiscale.lua')

        -- A touch screen's steps above 200 %, where FAF's and the text sizes below end.
        local function AddTouchSteps(states)
            for _, step in UiScale.Steps do
                if step > 2 then
                    table.insert(states, { text = step * 100 .. "%", key = step })
                end
            end
        end

        for _, tab in options do
            local items = type(tab) == 'table' and tab.items
            if items then
                for index, item in items do
                    if item.key == 'ui_scale' then
                        item.title = "Interface size"
                        item.quantity = 'size'
                        item.default = UiScale.DefaultGameScale and UiScale.DefaultGameScale() or item.default
                        item.restart = nil
                        AddTouchSteps(item.custom.states)
                        item.set = function(key, value, startup)
                            if not startup and type(value) == 'number' then
                                UiScale.OnChosen(value)
                            end
                        end
                        if not HasOptionKey(items, 'ui_scale_auto') then
                            table.insert(items, index + 1, {
                                title = "Interface size follows the display",
                                quantity = 'size',
                                key = 'ui_scale_auto',
                                type = 'toggle',
                                -- Reset to defaults follows the display; a profile without the setting yet gets
                                -- it from uiscale.lua's StartupScale (on for UI Scale unset or 100 %).
                                default = true,
                                set = function(key, value, startup)
                                    if not startup then
                                        UiScale.OnFollowChosen(value == true)
                                    end
                                end,
                                custom = {
                                    states = {
                                        {
                                            text = "<LOC _On>",
                                            key = true,
                                            -- the size that it comes to on this display (optionspage.lua, StateName)
                                            scfaNote = function()
                                                local scale = UiScale.FollowedScale and UiScale.FollowedScale()
                                                return scale and math.floor(scale * 100 + 0.5) .. '%'
                                            end,
                                        },
                                        { text = "<LOC _Off>", key = false },
                                    },
                                },
                            })
                        end
                        if not HasOptionKey(items, 'menu_scale') then
                            local textSizes = { { text = "Match menu size", key = 0 } }
                            for _, percent in ipairs({80, 90, 100, 110, 125, 150, 175, 200}) do
                                table.insert(textSizes, { text = percent .. "%", key = percent / 100 })
                            end
                            AddTouchSteps(textSizes)
                            table.insert(items, index, {
                                title = "Pre-game menu size",
                                quantity = 'size',
                                key = 'menu_scale',
                                type = 'toggle',
                                default = UiScale.DefaultMenuScale and UiScale.DefaultMenuScale() or 1,
                                set = UiScale.OnMenuChosen,
                                custom = { states = item.custom.states },
                            })
                            table.insert(items, index + 1, {
                                title = "Pre-game text size",
                                quantity = 'size',
                                key = 'menu_text_scale',
                                type = 'toggle',
                                default = 0,
                                set = UiScale.OnMenuChosen,
                                custom = { states = textSizes },
                            })
                        end
                        break
                    end
                end
            end
        end
    end
end

-- Reduce motion (/scfa/modules/lua/ui/launcher/anim.lua): the launcher's page, dialog, list and hover animations
-- put at their end at once. After the interface scale entries, where the interface's own settings are.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_reduce_motion') then
            local at = nil
            for index, item in items do
                if item.key == 'ui_scale_auto' or (item.key == 'ui_scale' and not at) then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Reduce motion",
                    key = 'scfa_reduce_motion',
                    type = 'toggle',
                    default = false,
                    custom = {
                        states = {
                            { text = "<LOC _Off>", key = false },
                            { text = "<LOC _On>", key = true },
                        },
                    },
                })
                break
            end
        end
    end
end

-- Remastered UI look (/scfa/modules/lua/ui/remaster/remaster.lua): the in-game interface in the remastered look.
-- Off (the default), In replays or On; switched during a game or a replay, the interface is laid out again at once.
-- After "Use Factional UI Skin", which also changes how the interface looks.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_ui_remaster') then
            local at = nil
            for index, item in items do
                if item.key == 'skin_change_on_start' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Remastered UI look",
                    key = 'scfa_ui_remaster',
                    type = 'toggle',
                    default = import('/scfa/modules/lua/ui/remaster/remaster.lua').Default(),
                    set = function(key, value, startup)
                        import('/scfa/modules/lua/ui/remaster/remaster.lua').OnChosen(value, startup)
                    end,
                    custom = {
                        states = {
                            { text = "<LOC _Off>", key = false },
                            { text = "In replays", key = 'replay' },
                            { text = "<LOC _On>", key = true },
                        },
                    },
                })
                break
            end
        end
    end
end

-- Interface text goes to Interface, after Remastered UI look, which decides it while on (FAF's copy of the entry sits in
-- Video or Interface; the option's key, and so the saved choice, stays the same).
do
    local video = options and options.video
    local ui = options and options.ui
    if video and video.items and ui and ui.items then
        local item = nil
        for _, tab in { video, ui } do
            for index, existing in tab.items do
                if existing.key == 'interface_text' then
                    item = table.remove(tab.items, index)
                    break
                end
            end
            if item then
                break
            end
        end
        if item then
            local at = table.getn(ui.items)
            for index, existing in ui.items do
                if existing.key == 'scfa_ui_remaster' then
                    at = index
                end
            end
            table.insert(ui.items, at + 1, item)
        end
    end
end

-- Target priority (/scfa/modules/lua/ui/game/prioglass.lua): the Advanced target priorities mod's panel built in, beside
-- the fire-state choices, with the selection's priority on the orders panel. Auto by default, which is on except in a
-- game FAF's client started (/scfa/modules/lua/ui/fafstart.lua); after Remastered UI look.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_target_priority') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_ui_remaster' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Target priority panel",
                    key = 'scfa_target_priority',
                    type = 'toggle',
                    default = 'auto',
                    set = function(key, value, startup)
                        if not startup then
                            local Orders = import('/lua/ui/game/orders.lua')
                            if Orders.ScfaRefreshPriority then
                                Orders.ScfaRefreshPriority()
                            end
                        end
                    end,
                    custom = {
                        states = {
                            { text = "<LOC _Off>", key = false },
                            { text = "Auto", key = 'auto' },
                            { text = "<LOC _On>", key = true },
                        },
                    },
                })
                break
            end
        end
    end
end

-- Launcher-style menus (/scfa/lua/ui/game/tabs.lua, /scfa/lua/ui/lobby/changelog/changelogdialog.lua): the game's menu
-- and the lobby's patch notes in the launcher's look instead of FAF's. Auto by default, which is on except in a game
-- FAF's client started (/scfa/modules/lua/ui/fafstart.lua); after the target priority panel.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_launcher_menus') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_target_priority' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Launcher-style menus",
                    key = 'scfa_launcher_menus',
                    type = 'toggle',
                    default = 'auto',
                    custom = {
                        states = {
                            { text = "<LOC _Off>", key = false },
                            { text = "Auto", key = 'auto' },
                            { text = "<LOC _On>", key = true },
                        },
                    },
                })
                break
            end
        end
    end
end

-- Launcher look (/scfa/modules/lua/ui/launcher/look.lua): Metal, the remastered interface's glass and light, or Modern,
-- rounded translucent panels; Auto (the default) is Metal. The menus are built again in the look chosen; after
-- Launcher-style menus. Not in the Android app, whose menus are always Modern.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_launcher_look') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_launcher_menus' then
                    at = index
                end
            end
            if at and import('/scfa/modules/lua/ui/launcher/look.lua').Choosable() then
                table.insert(items, at + 1, {
                    title = "Launcher look",
                    key = 'scfa_launcher_look',
                    type = 'toggle',
                    default = 'auto',
                    set = function(key, value, startup)
                        if startup then
                            return
                        end
                        import('/scfa/modules/lua/ui/launcher/look.lua').Choose(value)
                    end,
                    custom = {
                        states = {
                            { text = "Auto", key = 'auto' },
                            { text = "Metal", key = 'metal' },
                            { text = "Modern", key = 'modern' },
                        },
                    },
                })
                break
            end
        end
    end
end

-- Replay bar (/scfa/modules/lua/ui/game/replay_timeline.lua): how long it shows when a replay starts before it fades
-- out (it comes back with the mouse at the screen's bottom), 0 for hidden from the start, or never hidden. After the
-- remastered UI look.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_replay_bar_seconds') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_ui_remaster' then
                    at = index
                end
            end
            if at then
                local states = {}
                for seconds = 0, 10 do
                    table.insert(states, { text = seconds == 0 and "Hidden from the start" or (seconds .. ' s'), key = seconds })
                end
                table.insert(states, { text = "Do not auto-hide", key = -1 })
                table.insert(items, at + 1, {
                    title = "Replay bar shows for",
                    key = 'scfa_replay_bar_seconds',
                    type = 'toggle',
                    default = 5,
                    custom = { states = states },
                })
                break
            end
        end
    end
end

-- Updated map pings (/scfa/modules/lua/ui/remaster/remaster.lua MapPings): the pings, their arrows and the named markers
-- in the updated look, or the game's own. Under the look it belongs to, which has to be on.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_ui_map_pings') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_ui_remaster' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Updated map pings",
                    key = 'scfa_ui_map_pings',
                    type = 'toggle',
                    default = true,
                    set = function(key, value, startup)
                        import('/scfa/modules/lua/ui/remaster/remaster.lua').OnPingsChosen(value, startup)
                    end,
                    locked = function(pending)
                        if pending and pending.scfa_ui_remaster == false then
                            return "Without Remastered UI look the game's own pings are shown (Options > Interface).", false
                        end
                        return nil
                    end,
                    custom = {
                        states = {
                            { text = "<LOC _Off>", key = false },
                            { text = "<LOC _On>", key = true },
                        },
                    },
                })
                break
            end
        end
    end
end

-- Replay results (/scfa/modules/lua/ui/launcher/replays.lua): who won, the rating changes and the game's length stay
-- hidden in the launcher's replay lists until asked for, so a replay can be watched (or streamed) without knowing
-- the end. After the replay bar's time.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_replay_hide_results') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_replay_bar_seconds' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Replay results",
                    key = 'scfa_replay_hide_results',
                    type = 'toggle',
                    default = 1,
                    custom = { states = { { text = "Hidden until shown", key = 1 }, { text = "Shown", key = 0 } } },
                })
                break
            end
        end
    end
end

-- Battle behind the launcher (/scfa/modules/lua/ui/launcher/battle.lua): AI armies fight on a small map behind
-- the launcher's pages. Off gives the menu movie back. After Reduce motion.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_menu_battle') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_reduce_motion' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Battle behind the launcher",
                    key = 'scfa_menu_battle',
                    type = 'toggle',
                    default = true,
                    set = function(key, value, startup)
                        if startup then
                            return
                        end
                        local launcher = import('/scfa/modules/lua/ui/launcher/launcher.lua').Current()
                        if not launcher then
                            return
                        end
                        local Battle = import('/scfa/modules/lua/ui/launcher/battle.lua')
                        if not value then
                            if Battle.InBattle() or Battle.Loading() then
                                -- Defer one frame so optionsLogic finishes saving preferences before ExitGame runs.
                                ForkThread(function()
                                    WaitSeconds(0)
                                    local now = import('/scfa/modules/lua/ui/launcher/launcher.lua').Current()
                                    local b = import('/scfa/modules/lua/ui/launcher/battle.lua')
                                    if now and (b.InBattle() or b.Loading()) then
                                        b.Leave('ShowPage', { now.page })
                                    end
                                end)
                            end
                        elseif launcher.MaybeStartBattle then
                            -- optionsLogic saves preferences right after item.set returns, so wait a frame before
                            -- Battle.MayStart() reads the new value.
                            ForkThread(function()
                                WaitSeconds(0)
                                local now = import('/scfa/modules/lua/ui/launcher/launcher.lua').Current()
                                if now and now.MaybeStartBattle then
                                    now:MaybeStartBattle()
                                end
                            end)
                        end
                    end,
                    custom = {
                        states = {
                            { text = "<LOC _On>", key = true },
                            { text = "<LOC _Off>", key = false },
                        },
                    },
                })
                break
            end
        end
    end
end

-- Updates of this engine (/scfa/modules/lua/ui/launcher/updates.lua): on, a new release downloads by itself
-- and installs when the game closes; off, the launcher only says one is out. After the battle behind the launcher.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_auto_update') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_menu_battle' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Update automatically",
                    key = 'scfa_auto_update',
                    type = 'toggle',
                    default = true,
                    custom = {
                        states = {
                            { text = "<LOC _On>", key = true },
                            { text = "<LOC _Off>", key = false },
                        },
                    },
                })
                break
            end
        end
    end
end

-- The battle's sound (/scfa/modules/lua/ui/launcher/battle.lua): off, the battle behind the launcher is silent
-- (its weapons, explosions, voices and music); on, it plays them. Inserted after the update toggle, which goes
-- under the battle behind the launcher too, so this one ends right under the battle.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_menu_battle_sound') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_menu_battle' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Battle sound",
                    key = 'scfa_menu_battle_sound',
                    type = 'toggle',
                    default = false,
                    custom = {
                        states = {
                            { text = "<LOC _On>", key = true },
                            { text = "<LOC _Off>", key = false },
                        },
                    },
                })
                break
            end
        end
    end
end

-- The launcher's own music (launcher.lua, Launcher:SetMusic): the music volume is one for the launcher and for games, so
-- without this nobody could have a quiet launcher and music in a game. Right under that volume.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_menu_music') then
            local at = nil
            for index, item in items do
                if item.key == 'music_volume' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Launcher music",
                    key = 'scfa_menu_music',
                    type = 'toggle',
                    default = true,
                    set = function(key, value, startup)
                        -- At the start there is no launcher yet, and it reads the option itself.
                        local launcher = not startup and
                            import('/scfa/modules/lua/ui/launcher/launcher.lua').Current()
                        if launcher then
                            launcher:SetMusic(value)
                        end
                    end,
                    custom = {
                        states = {
                            { text = "<LOC _On>", key = true },
                            { text = "<LOC _Off>", key = false },
                        },
                    },
                })
                break
            end
        end
    end
end

-- FAF's "Scale strategic icons" sets only ui_StrategicIconScale, so a missile in flight (nukes, anti-nukes,
-- tactical missiles) kept its small icon beside the enlarged unit icons (issue #798). The option now sizes
-- projectile icons too, at start and on Apply; the console can still set ui_ProjectileIconScale in between.
do
    local items = options.ui and options.ui.items
    for _, item in items or {} do
        if item.key == 'strat_icon_scale' and not item.scfaScalesProjectiles then
            local fafSet = item.set
            item.scfaScalesProjectiles = true
            item.set = function(key, value, startup)
                if fafSet then
                    fafSet(key, value, startup)
                end
                local scale = tonumber(value)
                if scale and scale > 0 then
                    ConExecute("ui_ProjectileIconScale " .. tostring(scale))
                end
            end
        end
    end
end

-- Life bars only on units that need one (ui_LifebarOnlyDamaged), after FAF's own two life bar options; off, as the
-- original shows a bar on every unit.
do
    local items = options.ui and options.ui.items
    if items and not HasOptionKey(items, 'gui_lifebar_only_damaged') then
        local entry = {
            title = "Show Lifebars Only When Damaged",
            key = 'gui_lifebar_only_damaged',
            type = 'toggle',
            default = 0,
            tip = "Units at full health show no bars under them. Damage, a damaged or recharging shield, work "
                .. "in progress and low fuel still show, and so do the names of units.",
            set = function(key, value, startup)
                -- A missing or malformed preference takes the default (off).
                ConExecute("ui_LifebarOnlyDamaged " .. (value == 1 and '1' or '0'))
            end,
            custom = {
                states = {
                    { text = "<LOC _Off>", key = 0 },
                    { text = "<LOC _On>", key = 1 },
                },
            },
        }
        local position = table.getn(items) + 1
        for index, item in ipairs(items) do
            if item.key == 'show_attached_unit_lifebars' or item.key == 'gui_render_enemy_lifebars' then
                position = index + 1
            end
        end
        table.insert(items, position, entry)
    end
end

-- Keep these in FAF's per-profile options so Apply, Revert and Defaults work like other controls.
-- The new launcher groups them with the existing menu settings on its own tab.
do
    local items = options.ui and options.ui.items
    local function Toggle(key, title, tip, default)
        if items and not HasOptionKey(items, key) then
            table.insert(items, {
                key = key, title = title, tip = tip, type = 'toggle', default = default,
                custom = { states = {
                    { text = '<LOC _On>', key = true },
                    { text = '<LOC _Off>', key = false },
                } },
            })
        end
    end
    Toggle('scfa_menu_toasts', 'Menu notification pop-ups',
        'Show pop-ups in the corner of the launcher. The bell still keeps notices when this is off.', true)
    if rawget(_G, 'FafOnline_DesktopNotice') then
        Toggle('scfa_menu_desktop', 'Windows notifications',
            'Show alerts when another app has focus. Message text stays in scfa-re. Requires the network tray icon.', true)
    end
    Toggle('scfa_menu_match_sound', 'Match found sound',
        'Play a chime when matchmaking finds a game, even when the launcher is minimised.', true)
    Toggle('scfa_menu_room_alerts', 'Lobby alerts',
        'Play a sound and notify me when a player joins or leaves my lobby, and when it is full.', true)
    Toggle('scfa_menu_message_notices', 'Private messages and mentions',
        'Notify me about direct messages and chat mentions outside the conversation I am reading.', true)
    Toggle('scfa_menu_party_notices', 'Party invitations',
        'Notify me when someone invites me to join a matchmaking party.', true)
    Toggle('scfa_menu_friend_notices', 'Friend status changes',
        'Notify me when friends come online or go offline.', true)
    Toggle('scfa_menu_ice_debug', 'Auto-open ICE debug panel',
        'Show network connections and the log when a multiplayer lobby opens. Press Ctrl+Shift+F11 to toggle the panel.', false)
    if items and not HasOptionKey(items, 'scfa_menu_ice_scale') then
        local sizes = { { text = 'Match interface size', key = 0 } }
        for _, percent in ipairs({50, 75, 90, 100, 110, 125, 150, 175, 200, 250, 300}) do
            table.insert(sizes, { text = percent .. '%', key = percent })
        end
        table.insert(items, {
            key = 'scfa_menu_ice_scale',
            title = 'ICE debug panel size',
            quantity = 'size',
            tip = 'Resize the network panel, including text and buttons. The panel shrinks if needed to fit the window.',
            type = 'toggle',
            default = 0,
            custom = { states = sizes },
        })
    end
    Toggle('scfa_lobby_rotate_invitations', 'Invite players in my game title',
        'While you host in the classic lobby, add a short invitation after your title in the game list, a different one each minute. Your own title comes back before the game starts.', false)
    Toggle('scfa_lan_files', 'Share the map and sim mods over LAN',
        'In a LAN game, players who lack the map or a sim mod get it from this computer while you host, and you get them from the host when you join.', true)
end

-- Discord (issue #561, the engine's Discord status, moho/app/OnlineLauncher.cpp UpdateDiscord): the FAF game the
-- player hosts, waits in or plays shows on their Discord profile, and friends may join an open one from there. Both
-- on unless turned off; after the update toggle.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_discord_status') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_auto_update' then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Show my game in Discord",
                    key = 'scfa_discord_status',
                    type = 'toggle',
                    default = true,
                    custom = {
                        states = {
                            { text = "<LOC _On>", key = true },
                            { text = "<LOC _Off>", key = false },
                        },
                    },
                })
                table.insert(items, at + 2, {
                    title = "Friends may join from Discord",
                    key = 'scfa_discord_join',
                    type = 'toggle',
                    default = true,
                    custom = {
                        states = {
                            { text = "<LOC _On>", key = true },
                            { text = "<LOC _Off>", key = false },
                        },
                    },
                })
                break
            end
        end
    end
end

-- Steam (issue #560, the engine's Steam status, moho/app/SteamStatus.cpp): Steam shows the player in Supreme Commander:
-- Forged Alliance, counts the time played, and its overlay draws over the game. Both on unless turned off; after the
-- Discord toggles. The engine reads them at start (the overlay only then) and the status again each second.
do
    for _, tab in options do
        local items = type(tab) == 'table' and tab.items
        if items and not HasOptionKey(items, 'scfa_steam_status') then
            local at = nil
            for index, item in items do
                if item.key == 'scfa_discord_join' or (not at and item.key == 'scfa_auto_update') then
                    at = index
                end
            end
            if at then
                table.insert(items, at + 1, {
                    title = "Show my game in Steam",
                    key = 'scfa_steam_status',
                    type = 'toggle',
                    default = true,
                    custom = {
                        states = {
                            { text = "<LOC _On>", key = true },
                            { text = "<LOC _Off>", key = false },
                        },
                    },
                })
                table.insert(items, at + 2, {
                    title = "Steam overlay",
                    key = 'scfa_steam_overlay',
                    type = 'toggle',
                    default = true,
                    custom = {
                        states = {
                            { text = "<LOC _On>", key = true },
                            { text = "<LOC _Off>", key = false },
                        },
                    },
                })
                break
            end
        end
    end
end

-- Distant 3D sounds (`snd_DistantSounds`): 3D sounds stay audible at any zoom, still only where the
-- player has explored (`snd_CheckLOS`), fading to the chosen level at a distance; 0 keeps the original.
-- Local audio only. Older executables must neither show this option nor receive an unknown command
-- when preferences are applied at startup.
do
    local command = 'snd_DistantSounds'
    local function Supported()
        local kind = type(ConTextMatches)
        if kind ~= 'function' and kind ~= 'cfunction' then
            return false
        end
        local ok, matches = pcall(ConTextMatches, command)
        if not ok or type(matches) ~= 'table' then
            return false
        end
        for _, name in ipairs(matches) do
            if name == command then
                return true
            end
        end
        return false
    end

    local sound = options and options.sound
    if Supported() and sound and sound.items and not HasOptionKey(sound.items, 'snd_DistantSounds') then
        table.insert(sound.items, {
            title = "<LOC options_distant_sounds_title>Distant 3D Sounds Min Volume",
            tip = "Keeps battle sounds audible when the camera is zoomed out or far away, in areas you have explored. "
                .. "Sounds play at full volume up close and fade to this level at a distance, in place of each sound's own fade. "
                .. "0: the original game's fades, and sounds beyond the camera's range are not played.",
            key = 'snd_DistantSounds',
            type = 'slider',
            default = 0,
            set = function(key, value, startup)
                -- A missing or malformed preference takes the default (off).
                value = tonumber(value) or 0
                if value < 0 or value > 100 then
                    value = 0
                end
                ConExecute(command .. " " .. tostring(value / 100))
            end,
            custom = {
                min = 0,
                max = 100,
                inc = 5,
            },
        })
    end
end

-- Touch screens (issue #480, docs/playing/TOUCH_CONTROLS.md): how the fingers play where the game takes a touch screen's fingers
-- itself (Touch_Screen), first on the Gameplay tab: the touch scheme Griff, Griff with what is being tried out in it, a
-- finger as the mouse, or SDL's own mouse of the first finger. A change holds at once; Griff's pieces in FAF's UI come
-- with the next game.
do
    local items = options.gameplay and options.gameplay.items
    if items and not HasOptionKey(items, 'touch_scheme') and rawget(_G, 'Touch_Screen') and Touch_Screen() then
        local german = string.lower(tostring(rawget(_G, '__language') or 'us')) == 'de'
        table.insert(items, 1, {
            title = german and "Touch-Steuerung" or "Touch controls",
            key = 'touch_scheme',
            type = 'toggle',
            default = 'griff',
            tip = german and ("Griff zeichnet Routen vom Griff aus. Beim Befehlsrad ziehst du direkt von einer "
                .. "ausgewählten Einheit. Tippe auf die Einheitenkarte rechts oder drücke Strg + mittlere Maustaste "
                .. "für Befehle. Info zeigt die Einheitendaten. Griff Enhanced bietet zusätzliche Gesten wie "
                .. "Lasso und Routen aus Gruppenkreisen. Im Mausmodus ist Halten ein Rechtsklick.")
                or "Command wheel: drag from a selected unit for a route. Tap the selection card or press Ctrl + "
                .. "middle mouse for orders, Info for stats. Griff: drag from the handle for a route. A tap "
                .. "selects or orders, and the rail at the top left has Box and Plus. Griff Enhanced: Griff with what "
                .. "is still being tried out: a drag from a group's circle gives that group a route, a building's plan "
                .. "shows above the finger that rests, a rested finger drags a waypoint, and a tap beside an enemy or "
                .. "a wreck means it. A finger as the mouse: a tap clicks, a held finger is the right button, two "
                .. "fingers move the camera. Off: the first finger is a plain mouse.",
            set = function(key, value, startup)
                local mode = import('/scfa/modules/lua/ui/griff/griffmode.lua')
                Touch_SetScheme(mode.Set(value))
                if not startup and rawget(_G, 'ForkThread') then
                    ForkThread(function()
                        WaitSeconds(0)
                        import('/scfa/modules/lua/ui/uiscale.lua').OnWindowResized()
                    end)
                end
            end,
            custom = {
                states = {
                    { text = "Griff", key = 'griff' },
                    { text = "Griff - Command wheel", key = 'griff_radial' },
                    { text = "Griff Enhanced", key = 'griff_enhanced' },
                    { text = "A finger as the mouse", key = 'mouse' },
                    { text = "<LOC _Off>", key = 'off' },
                },
            },
        })
    end
end

-- Windowed Menu & Lobby: switches to windowed mode in the launcher, main menu, and lobby,
-- restoring Primary Adapter when a real match starts.
do
    local video = options and options.video
    if video and video.items then
        local adapter
        for _, item in video.items do
            if item.key == 'primary_adapter' and item.set then
                adapter = item
                break
            end
        end
        -- Wrapped after the loop: older builds didn't close a local captured inside a loop at `break`, so oldSet, taken
        -- inside the loop, became whatever the next loop put in its place.
        if adapter then
            local oldSet = adapter.set
            adapter.set = function(key, value, startup)
                oldSet(key, value, startup)
                if not startup then
                    import('/scfa/modules/lua/ui/windowedmenu.lua').OnPrimaryAdapterChanged(value)
                end
            end
        end

        if not HasOptionKey(video.items, 'windowed_menu') then
            local position = table.getn(video.items) + 1
            for index, item in video.items do
                if item.key == 'lock_fullscreen_cursor_to_window' then
                    position = index + 1
                    break
                end
            end
            table.insert(video.items, position, {
                title = "Windowed Menu & Lobby",
                key = 'windowed_menu',
                type = 'toggle',
                default = 0,
                tip = "Automatically switches to windowed mode in the menu and lobby, restoring your Primary Adapter display mode when a match starts.",
                set = function(key, value, startup)
                    import('/scfa/modules/lua/ui/windowedmenu.lua').OnOptionSet(value, startup)
                end,
                custom = {
                    states = {
                        { text = "<LOC _Off>", key = 0 },
                        { text = "<LOC _On>", key = 1 },
                    },
                },
            })
        end
    end
end

-- Glass (/scfa/modules/lua/ui/remaster/glasslevel.lua): how solid the glass of the updated look is, for the windows and
-- menus and for the battle's panels, and for each group of battle panels in place of that. A group of its own, after
-- the rows that follow Remastered UI look. The battle's rows wait for that look; a change shows while it is made.
do
    local items = options.ui and options.ui.items
    if items and HasOptionKey(items, 'scfa_ui_remaster') and not HasOptionKey(items, 'scfa_glass_windows') then
        local at, passed = nil, false
        for index, item in items do
            if item.key == 'scfa_ui_remaster' then
                passed = true
            elseif passed and not at and item.type == 'header' then
                at = index
            end
        end
        at = at or table.getn(items) + 1
        local function Add(row)
            table.insert(items, at, row)
            at = at + 1
        end
        local function Row(part, title, type, default, custom)
            local function Level()
                return import('/scfa/modules/lua/ui/remaster/glasslevel.lua')
            end
            Add({
                title = title,
                key = 'scfa_glass_' .. part,
                type = type,
                default = default,
                custom = custom,
                update = function(control, value)
                    Level().Choose(part, value)
                end,
                set = function(key, value, startup)
                    Level().Choose(part, value)
                end,
                cancel = function()
                    Level().Restore(part)
                end,
                locked = part ~= 'windows' and function(pending)
                    if pending.scfa_ui_remaster == false then
                        return 'The battle panels have glass only with Remastered UI look on (Options > Interface).'
                    end
                    return nil
                end or nil,
            })
        end
        Add({ title = 'Glass', type = 'header', key = '', default = '', scfaAdvancedHeader = true, scfaGroup = 'glass' })
        Row('windows', 'Glass opacity: windows and menus', 'slider', 70, { min = 0, max = 100, inc = 5 })
        Row('hud', 'Glass opacity: battle interface', 'slider', 70, { min = 0, max = 100, inc = 5 })
        for _, group in {
            { 'bar', 'Glass: bottom bar' },
            { 'resources', 'Glass: mass and energy' },
            { 'map', 'Glass: map buttons and minimap' },
            { 'unit', 'Glass: unit info' },
            { 'score', 'Glass: score and top menu' },
        } do
            local states = { { text = 'As the battle interface', key = 'hud' } }
            for _, level in { 0, 15, 30, 50, 70, 85, 100 } do
                table.insert(states, { text = level .. ' %', key = level })
            end
            Row(group[1], group[2], 'toggle', 'hud', { states = states })
        end
    end
end

-- Arrange the interface (/scfa/modules/lua/ui/hud/editor.lua): a button, not a value. A press of it calls `update` with
-- 0 in every options window, as FAF's dialog does; any other value is one that a cancel or a reset puts back. First on the
-- Interface tab, under its first header.
do
    local items = options.ui and options.ui.items
    if items and not HasOptionKey(items, 'scfa_hud_arrange') and rawget(_G, 'moho')
        and rawget(moho.control_methods, 'SetPlacement') then
        table.insert(items, items[1] and items[1].type == 'header' and 2 or 1, {
            title = "Arrange the interface",
            key = 'scfa_hud_arrange',
            type = 'button',
            default = false,
            tip = "Gives each part of the match's interface a place and a size of its own: drag it, and pull its corner to "
                .. "make it larger or smaller. In a match the game goes on meanwhile, and what you change shows at once; in "
                .. "the menus the parts are shown over a still map. Each layout of the interface keeps its own arrangement.",
            update = function(control, value)
                if value == 0 then
                    import('/scfa/modules/lua/ui/hud/editor.lua').OpenFromOptions()
                end
            end,
            custom = { text = "Arrange" },
        })
    end
end

-- A phone's browser gets the engine's releases (ScfaUpdate_System's `app`): nothing downloads by itself there. Last, as
-- the Discord and Steam options above find their place behind this one.
do
    local system = rawget(_G, 'ScfaUpdate_System') and ScfaUpdate_System()
    for _, tab in system and system.app and options or {} do
        local items = type(tab) == 'table' and tab.items or {}
        for index = table.getn(items), 1, -1 do
            if items[index].key == 'scfa_auto_update' then
                table.remove(items, index)
            end
        end
    end
end

-- Added in our engine implementation (issue #712): saved old defaults of the engine's opt-in options become the new
-- ones once per profile (/scfa/modules/lua/ui/fafstart.lua, MigrateSavedDefaults). Here for readers of the profile
-- before any GetCurrent; the hook of optionslogic.lua's GetCurrent does it again on the table GetCurrent saves.
do
    local ok, why = pcall(function()
        local Prefs = import('/lua/user/prefs.lua')
        -- without a profile nothing is saved, and FAF's Prefs would answer with the defaults of the options loading here
        local saved = GetPreference('profile.current') and Prefs.GetFromCurrentProfile('options')
        if import('/scfa/modules/lua/ui/fafstart.lua').MigrateSavedDefaults(saved) then
            Prefs.SetToCurrentProfile('options', saved)
            SavePreferences()
        end
    end)
    if not ok then
        WARN('scfa-re options: the saved defaults were not updated: ' .. tostring(why))
    end
end
