-- Remastered UI look (Options > Interface, option key scfa_ui_remaster: false, 'replay' or true; false by default, so
-- games and replays keep FAF's classic look until the player chooses it, issue #712, except in the Android app, where
-- it is on): the in-game interface drawn as vectors in one design. Every faction gets the same machined-metal parts; a
-- faction changes only the colour of the light. Panels keep their size and place, so the layouts don't change: the game
-- asks for its own textures, and a bitmap that gets one shows the design's drawing in its place (chrome.lua). With the
-- option off nothing here changes what the game draws.

local Prefs = import('/lua/user/prefs.lua')

-- The option's value (false, 'replay' or true), read once and then kept by OnChosen; nil until first read.
local chosen = nil

-- Whether `value` turns the visuals on in this session.
local function On(value)
    -- SessionIsReplay raises an error outside a game (the menus)
    return value == true or (value == 'replay' and SessionIsActive() and SessionIsReplay() == true)
end

--- The option's value before the player chooses: on in the Android app, whose interface is built around the look; off
--- elsewhere.
function Default()
    return import('/scfa/modules/lua/ui/launcher/look.lua').Platform() == 'android'
end

--- Whether the updated visuals are on.
function Enabled()
    if chosen == nil then
        chosen = Prefs.GetOption('scfa_ui_remaster')
        if chosen == nil then
            chosen = Default()
        end
    end
    return On(chosen)
end

-- Updated map pings (option key scfa_ui_map_pings, on by default): whether the look draws the map's pings and markers
-- too, or leaves them as the game has them. Read once and then kept by OnPingsChosen; nil until first read.
local pings = nil

--- Whether the map's pings and markers are drawn in the updated look: only while that look is on.
function MapPings()
    if pings == nil then
        pings = Prefs.GetOption('scfa_ui_map_pings') ~= false
    end
    return pings and Enabled()
end

-- The markers on the map take the look that is on now; the rings and arrows of a ping take it with the next one.
local function MarkersFollow()
    if SessionIsActive() and not WorldIsLoading() then
        local ok, why = pcall(function() import('/scfa/modules/lua/ui/remaster/markerlook.lua').ApplyAll() end)
        if not ok then
            WARN('scfa-re marker switch: ' .. tostring(why))
        end
    end
end

--- The options screen's `set` of scfa_ui_map_pings.
function OnPingsChosen(value, startup)
    pings = value ~= false
    if not startup then
        MarkersFollow()
    end
end

--- The design's bold face (Exo 2, packed into scfa-ui.nx2 under fonts/) when the archive has it, else the game's own.
--- FAF's /lua/ui/game/replay_timeline.lua calls this too (issue #712): keep its arguments and result.
function BoldFont()
    if DiskGetFileInfo('/scfa/fonts/Exo2-Bold.ttf') then
        return 'Exo 2 Bold'
    end
    return 'Arial Bold'
end

-- A game's interface is up (not the menus, not the loading screen).
local function GameUiActive()
    return SessionIsActive() and not WorldIsLoading()
end

--- The options screen's `set` of scfa_ui_remaster. At startup the value is only taken; chosen in a game or a replay,
--- the interface is skinned and laid out again, as the rotate-skin key does, with the panels' state kept. Runs a frame
--- later, after the options screen has saved its table.
function OnChosen(value, startup)
    -- the look draws interface text Smooth while it is on (interfacetext.lua)
    local InterfaceText = import('/scfa/modules/lua/ui/interfacetext.lua')
    if startup then
        chosen = value
        InterfaceText.Apply()
        return
    end
    ForkThread(function()
        WaitSeconds(0)
        local was = Enabled()
        chosen = value
        -- the panel frames and their glass follow the look: they are looked at in the next frame
        if rawget(_G, 'ScfaUi_QuietFrames') then
            ScfaUi_QuietFrames(true)
        end
        InterfaceText.Apply()
        if On(value) == was then
            return
        end
        if GameUiActive() then
            local UIUtil = import('/lua/ui/uiutil.lua')
            UIUtil.UpdateCurrentSkin({})
            -- the chat window takes its look when it is built
            local ok, why = pcall(function() import('/lua/ui/game/chat/ChatInterface.lua').ScfaReset() end)
            if not ok then
                WARN('scfa-re chat switch: ' .. tostring(why))
            end
            -- so does an open diplomacy window
            ok, why = pcall(function() import('/lua/ui/game/tabs.lua').ScfaReopenDiplomacy() end)
            if not ok then
                WARN('scfa-re diplomacy switch: ' .. tostring(why))
            end
            -- and the engine's busy box under the Diplomacy tab
            pcall(function() import('/lua/ui/game/tabs.lua').ScfaBusyAnchor() end)
            MarkersFollow()
        end
    end)
end
