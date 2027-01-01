-- Engine hook (data/scfa, mounted by the engine at /scfa and registered as a hook directory): appended to
-- /lua/ui/help/tooltips.lua.
--
-- The options screen shows Tooltips['options_<key>'] when the mouse is over an option; the hook of
-- /lua/options/options.lua adds five options, so their texts go here (the Graphics API's and the card's in the block
-- below, from launcher/optionhelp.lua, with why they need a restart). FAF's Lua may carry them already (issue #327,
-- FAForever/fa#7372); an entry that is there is left as FAF wrote it, unless the blocks after it replace it (each says
-- why).

do
    local entries = {
        options_display_monitor = {
            title = "Display",
            description = "The display the game goes full screen on, with Primary Adapter set to a resolution or to Borderless window. Automatic keeps the display the window is on. Alt+Enter switches between a window and full screen. The command line can choose too: /monitor <number>, /borderless, /position <x> <y>.",
        },
        options_replay_keyframe_budget = {
            title = "<LOC OPTIONS_REPLAY_KEYFRAME_BUDGET_TITLE>Replay keyframe cache (MB)",
            description = "<LOC OPTIONS_REPLAY_KEYFRAME_BUDGET_DESCRIPTION>Disk space a replay may use for its saved positions, in the replay_keyframes folder next to the game, or in scfa_replay_keyframes in the system's temporary folder when the game's folder can't be written. Over this, the oldest are thinned out, and moving far back takes longer. Cleared when the next replay starts.",
        },
        options_replay_keyframe_spacing = {
            title = "<LOC OPTIONS_REPLAY_KEYFRAME_SPACING_TITLE>Replay keyframe spacing (seconds)",
            description = "<LOC OPTIONS_REPLAY_KEYFRAME_SPACING_DESCRIPTION>Game time between a replay's saved positions. Closer ones make moves shorter and use more of the cache. The background preparation takes a new value from the next replay.",
        },
        options_replay_keyframe_prepare = {
            title = "<LOC OPTIONS_REPLAY_KEYFRAME_PREPARE_TITLE>Replay background preparation",
            description = "<LOC OPTIONS_REPLAY_KEYFRAME_PREPARE_DESCRIPTION>A hidden low-priority copy of the game saves positions ahead of a replay you watch, so a first jump forward can load one. Off saves CPU, and jumps forward play through the game instead.",
        },
        options_windowed_menu = {
            title = "Windowed Menu & Lobby",
            description = "Automatically switches to windowed mode in the menu and lobby, restoring your Primary Adapter display mode when a match starts.",
        },
        options_share_factory_assist = {
            title = "Factory Assist Orders",
            description = "Allow factories to issue assist orders for produced units (target assistance or ground rally point). "
                .. "Assisting another factory as the first command copies its build queue; queuing with Shift makes "
                .. "produced units assist it.",
        },
        options_share_factory_assist_disable_queue_copy = {
            title = "Factory Assist: Skip Build Queue Copy",
            description = "With Factory Assist Orders enabled, assisting another factory as the first command makes produced "
                .. "units assist it instead of copying its build queue.",
        },
        options_splat_budget_tier = {
            title = 'Ground splat limit',
            description = 'Maximum ground splats drawn in each view, including tread marks. '
                .. 'At Medium/High fidelity: Original 2,499; Enhanced 10,000; Very high 25,000; Extreme 50,000. '
                .. 'At Low fidelity: 249; 1,000; 2,500; 5,000. '
                .. 'Applies after pressing Apply or OK, without restarting. '
                .. 'Higher limits use more memory and rendering time. Marks can still disappear when the selected limit '
                .. 'or available memory is exceeded. This does not change splat lifetime or every type of decal.',
        },
        options_assist_construction_orders = {
            title = "Assist Construction Orders",
            description = "Allow engineers to assist queued or unbuilt building blueprints by right-clicking them directly, "
                .. "or by issuing an explicit Repair order on the blueprint.",
        },
        options_allied_intel_ranges = {
            title = "Allied Intel Range Rings",
            description = "Controls whether allied Radar, Sonar, Omni, and Counter-Intel rings are merged into range overlays (Off, Buildings only, or All units).",
        },
        options_reclaim_prop_zoom = {
            title = "Reclaim Prop Selection Zoom",
            description = "Camera zoom threshold below which props (trees, rocks, wrecks) can be picked for reclaim. Default: 150.",
        },
    }
    -- Added in our engine implementation: an entry added here shows the option's title and help from
    -- launcher/optionhelp.lua in the player's language where that has them, read when the tooltip is shown; its own
    -- text otherwise.
    local function Translatable(optionKey, entry)
        return setmetatable({}, {
            __index = function(_, field)
                if field ~= 'title' and field ~= 'description' then
                    return entry[field]
                end
                local ok, help = pcall(import, '/scfa/modules/lua/ui/launcher/optionhelp.lua')
                local own = nil
                if ok and type(help) == 'table' then
                    if field == 'description' then
                        own = help.Translated and help.Translated(optionKey)
                    else
                        own = help.Title and help.Title(optionKey)
                    end
                end
                return own or entry[field]
            end,
        })
    end
    for key, entry in entries do
        if not Tooltips[key] then
            Tooltips[key] = Translatable(string.sub(key, 9), entry) -- the key without 'options_'
        end
    end
end

-- The interface scale applies without a restart and can follow the display (hook of /lua/options/options.lua): FAF's
-- own text for UI Scale says it needs a restart, so it is replaced.
--
-- Added in our engine implementation (issue #729): the language now applies at once outside a match, and the options
-- that still need a restart say why. Their help is read from launcher/optionhelp.lua in the language in use when it is
-- shown, so FAF's options screen and the launcher both show it translated, also right after a language change.
do
    local function OwnHelp(key, title)
        return setmetatable({ title = title }, {
            __index = function(_, field)
                if field == 'description' then
                    local ok, help = pcall(import, '/scfa/modules/lua/ui/launcher/optionhelp.lua')
                    return ok and help.Help(key) or nil
                end
            end,
        })
    end
    Tooltips.options_graphics_api = OwnHelp('graphics_api', "<LOC OPTIONS_GRAPHICS_API_TITLE>Graphics API")
    Tooltips.options_graphics_adapter = OwnHelp('graphics_adapter', "Graphics card")
    Tooltips.options_secondary_adapter = OwnHelp('secondary_adapter', "<LOC OPTIONS_0147>Secondary Adapter")
    Tooltips.options_selectedlanguage = OwnHelp('selectedlanguage', "<LOC OPTIONS_0007>Language selection")
    -- Issue #798: the options hook makes this option scale missiles in flight too; FAF's text doesn't say so.
    Tooltips.options_strat_icon_scale =
        OwnHelp('strat_icon_scale', "<LOC OPTIONS_STRATEGIC_ICON_SCALE_TITLE>Scale strategic icons")
    -- Added in our engine implementation (issue #712): the engine's interface options, Auto among them.
    Tooltips.options_scfa_ui_remaster = OwnHelp('scfa_ui_remaster', "Remastered UI look")
    Tooltips.options_scfa_ui_map_pings = OwnHelp('scfa_ui_map_pings', "Updated map pings")
    Tooltips.options_scfa_target_priority = OwnHelp('scfa_target_priority', "Target priority panel")
    Tooltips.options_scfa_launcher_menus = OwnHelp('scfa_launcher_menus', "Launcher-style menus")
    -- FAF's text names three choices; the options hook offers two (MSDF fonts, Original) and the remastered look's rule.
    Tooltips.options_interface_text = OwnHelp('interface_text', "<LOC OPTIONS_INTERFACE_TEXT_TITLE>Interface text")
    local function LangTip(title, description)
        return setmetatable({}, {
            __index = function(_, field)
                if field ~= 'title' and field ~= 'description' then
                    return nil
                end
                local ok, Lang = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
                local value = field == 'title' and title or description
                return (ok and type(Lang) == 'table' and Lang.T) and Lang.T(value) or value
            end,
        })
    end
    Tooltips.options_menu_scale = LangTip(
        "Pre-game menu size",
        "Resizes the game browser, menus and lobby. Text follows this size by default."
    )
    Tooltips.options_menu_text_scale = LangTip(
        "Pre-game text size",
        "Sets the text size in menus and the lobby, up to 150% of the menu size to fit the rows."
    )
    Tooltips.options_ui_scale = LangTip(
        "Interface size",
        "Resizes the interface in matches and replays. Choosing a different size overrides display scaling."
    )
    if not Tooltips.options_ui_scale_auto then
        Tooltips.options_ui_scale_auto = LangTip(
            "Interface size follows the display",
            "The in-game interface follows the display scale when you move between monitors."
        )
    end
end
