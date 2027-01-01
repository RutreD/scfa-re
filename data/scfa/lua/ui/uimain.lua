-- Engine hook (data/scfa, mounted by the engine at /scfa and
-- registered as a hook directory): appended to /lua/ui/uimain.lua.
--
-- Issue #275: what the player taking a seat back sees. The engine calls these only
-- in a client started with /rejoin. Before the map loads there is no other screen,
-- while it loads this sits over the loading screen, and while the game so far runs
-- it covers the game, so nobody watches it run at full speed.
--
-- FAF's Lua may carry these screens itself (issue #327); its uimain.lua then defines
-- UpdateRejoinScreen and this block steps aside. Likewise Escape and the timeline. rawget on the
-- module: FAF's Lua errors on reading a global that doesn't exist.

if not rawget(getfenv(1), 'UpdateRejoinScreen') then
    local UIUtil = import("/lua/ui/uiutil.lua")
    local LayoutHelpers = import("/lua/maui/layouthelpers.lua")
    local Bitmap = import("/lua/maui/bitmap.lua").Bitmap
    local Group = import("/lua/maui/group.lua").Group
    local Movie = import("/lua/maui/movie.lua").Movie
    local Prefs = import("/lua/user/prefs.lua")

    local barWidth = 520
    -- A reload of this module keeps the screen that is up: while the new module loads, /lua/system/import.lua
    -- hands it the old one as `__moduleinfo.old`. Without that the old cover stayed on top and the next update made
    -- a second one over it.
    local screen = __moduleinfo.old and rawget(__moduleinfo.old, 'RejoinScreen') or false
    RejoinScreen = screen

    --- The game's loading screen as `LoadDialog` in gamemain.lua makes it, so the view doesn't
    --- change when the real one takes over for the map.
    local function CreateTransit(cover)
        local frame = GetFrame(0)
        local movieFile = '/movies/UEF_load.sfd'
        local color = 'FFbadbdb'
        local faction = import("/lua/factions.lua").Factions[Prefs.GetFromCurrentProfile('LoadingFaction')]
        if faction and faction.loadingMovie then
            movieFile = faction.loadingMovie
            color = faction.loadingColor
        end

        local movie = Movie(cover, movieFile)
        LayoutHelpers.FillParent(movie, frame)
        movie:Loop(true)
        movie:Play()

        local text = UIUtil.CreateText(movie, '::  ' .. LOC('<LOC LOAD_0000>IN TRANSIT') .. '  ::', 20, UIUtil.bodyFont)
        text:SetColor(color)
        text:SetDropShadow(true)
        LayoutHelpers.AtCenterIn(text, frame, 200)
        import("/lua/maui/effecthelpers.lua").Pulse(text, 1, 0, .8)
        return movie
    end

    local function CreateScreen()
        local frame = GetFrame(0)

        local cover = Bitmap(frame)
        cover.Depth:Set(frame:GetTopmostDepth() + 1)
        LayoutHelpers.FillParent(cover, frame)

        -- One panel above IN TRANSIT (centred 200 below the middle, on this screen and on the loading screen):
        -- the loading screen's tips run below IN TRANSIT, and this used to sit on top of them.
        local panel = Group(cover)
        panel.Depth:Set(function() return cover.Depth() + 10 end)
        LayoutHelpers.SetDimensions(panel, barWidth + 48, 60)
        LayoutHelpers.AtHorizontalCenterIn(panel, frame)
        -- The frame's edges reach about 40 past the panel: its bottom stays clear of IN TRANSIT's top (~190), and its
        -- top stays well below the middle, where the waiting and disconnect dialogs are centred.
        panel.Bottom:Set(function() return frame.Top() + 0.5 * frame.Height() + LayoutHelpers.ScaleNumber(138) end)
        cover.panel = panel

        -- The standard dialog frame, in the player's faction skin (FAF's popups use it); its nine-patch keeps the
        -- corners as drawn and stretches only the edges. Its edge textures sit outside the control.
        if UIUtil.CreateNinePatchStd then
            local background = UIUtil.CreateNinePatchStd(panel, '/scx_menu/lan-game-lobby/dialog/background/')
            -- The corners are 80 px: inset 40 across and 26 up and down, so the frame's middle keeps a positive
            -- height (8 of the panel's 60) and the frame reaches about 40 past the panel.
            LayoutHelpers.OffsetIn(background, panel, 40, 26, 40, 26)
            background.Depth:Set(function() return panel.Depth() - 1 end)
        end

        cover.text = UIUtil.CreateText(panel, '', 18, UIUtil.bodyFont)
        cover.text:SetColor(UIUtil.fontColor or 'FFbadbdb')
        cover.text:SetDropShadow(true)
        LayoutHelpers.AtHorizontalCenterIn(cover.text, panel)
        LayoutHelpers.AtTopIn(cover.text, panel, 10)

        -- The unit and lobby bars' skinned textures.
        cover.track = Bitmap(panel, UIUtil.SkinnableFile('/game/unit_bmp/bar-back_bmp.dds'))
        LayoutHelpers.SetDimensions(cover.track, barWidth, 10)
        LayoutHelpers.AtHorizontalCenterIn(cover.track, panel)
        cover.track.Top:Set(function() return cover.text.Bottom() + LayoutHelpers.ScaleNumber(10) end)

        cover.fill = Bitmap(cover.track, UIUtil.SkinnableFile('/game/unit_bmp/bar-01_bmp.dds'))
        LayoutHelpers.SetDimensions(cover.fill, 1, 10)
        LayoutHelpers.AtLeftTopIn(cover.fill, cover.track, 0, 0)

        return cover
    end

    local function StageText(stage, progress)
        -- No measure: the travelling block alone says it is under way.
        local percent = ''
        if progress >= 0 then
            percent = string.format(": %d%%", math.floor(progress * 100))
        end
        if stage == 'connecting' then
            return LOC("<LOC rejoin_0010>Reconnecting to the game")
        elseif stage == 'transfer' then
            return LOC("<LOC rejoin_0011>Reconnecting: receiving the game so far") .. percent
        elseif stage == 'loading' then
            return LOC("<LOC rejoin_0012>Rejoining the game: loading the map")
        end
        return LOC("<LOC rejoin_0013>Rejoining the game: catching up") .. percent
    end

    --- `stage` is 'connecting', 'transfer', 'loading' or 'catchingUp', with `progress`
    --- 0 to 1 or negative when there is no measure; '' takes the screen away.
    function UpdateRejoinScreen(stage, progress)
        if stage == '' then
            if screen and not IsDestroyed(screen) then
                screen:Destroy()
            end
            screen = false
            RejoinScreen = screen
            return
        end

        -- A new Lua state takes over between the loading screen and the game.
        if not screen or IsDestroyed(screen) then
            screen = CreateScreen()
            RejoinScreen = screen
        end

        if screen.stage != stage then
            screen.stage = stage
            screen.stageStart = GetSystemTimeSeconds()
            LOG('REJOIN: screen says ' .. stage)
            -- The loading screen is itself what's on show during the load.
            screen:SetSolidColor(stage == 'loading' and '00000000' or 'ff000000')
            if stage == 'loading' then
                if screen.transit then
                    screen.transit:Destroy()
                    screen.transit = false
                end
            elseif not screen.transit then
                screen.transit = CreateTransit(screen)
            end
        end

        screen.text:SetText(StageText(stage, progress))

        if progress >= 0 then
            LayoutHelpers.AtLeftTopIn(screen.fill, screen.track, 0, 0)
            LayoutHelpers.SetWidth(screen.fill, math.max(1, barWidth * progress))
        else
            -- No measure: a block that travels, so it can't be read as a percentage.
            local blockWidth = 60
            local travelled = math.mod(GetSystemTimeSeconds() - screen.stageStart, 3) / 3
            LayoutHelpers.AtLeftTopIn(screen.fill, screen.track, (barWidth - blockWidth) * travelled, 0)
            LayoutHelpers.SetWidth(screen.fill, blockWidth)
        end
    end

    function StartRejoinScreen()
        UpdateRejoinScreen('connecting', -1)
    end
end

-- Remastered UI look: the same screen on the design's glass (/scfa/modules/lua/ui/game/rejoinglass.lua), whoever's Lua
-- carries it. One more stage is ours: 'spectating', a live game opened with /replay whose first bytes, which come the
-- spectators' delay late, aren't here yet.
do
    local OldUpdateRejoinScreen = UpdateRejoinScreen
    local function Classic(stage, progress)
        OldUpdateRejoinScreen(stage, progress)
        local screen = stage == 'spectating' and rawget(getfenv(1), 'RejoinScreen')
        if screen and screen.text then
            screen.text:SetText(LOC("<LOC rejoin_0014>Waiting for the game: spectators watch it with a delay"))
        end
    end
    function UpdateRejoinScreen(stage, progress)
        import('/scfa/modules/lua/ui/game/rejoinglass.lua').Show(stage, progress, Classic)
    end
end

-- A window resize kept FAF's deselect (the construction panel lays itself out for the selection it had, so it went
-- wrong at the new size), but the same units are selected again right after, so the panel is built anew for them
-- and the player keeps the selection. When the new size changes the scale the HUD fits at, the interface is laid out
-- again at that scale (uiscale.lua's OnWindowResized).
do
    local OldOnApplicationResize = OnApplicationResize
    function OnApplicationResize(head, width, height)
        local UiScale = import('/scfa/modules/lua/ui/uiscale.lua')
        UiScale.KeepSelection(function()
            OldOnApplicationResize(head, width, height)
        end)
        if head == 0 or head == nil then
            UiScale.OnWindowResized()
            import('/scfa/modules/lua/ui/launcher/optionspage.lua').OnWindowResized()
            import('/scfa/modules/lua/ui/launcher/battle.lua').KeepHudHidden()
        end
    end
end

-- The engine calls this when the display scale of the game window changed (moved to another display, or the system's
-- scale setting changed): the interface follows it when the player lets it.
if not rawget(getfenv(1), 'OnDisplayScaleChanged') then
    function OnDisplayScaleChanged(scale)
        import('/scfa/modules/lua/ui/uiscale.lua').OnDisplayScaleChanged(scale)
    end
end

-- The engine calls this when its switch for who enlarges the interface changed, also from the command line, whose
-- commands run after the menus were made.
function OnEngineUnitsChanged()
    import('/scfa/modules/lua/ui/uiscale.lua').OnEngineUnitsChanged()
end

-- The engine calls this when the game's picture has another size, `enlargement` times smaller than the window shows it.
function OnPictureFitted(width, height, enlargement)
    import('/scfa/modules/lua/ui/uiscale.lua').OnPictureFitted(width, height, enlargement)
end

if not DiskGetFileInfo('/lua/ui/game/replay_timeline.lua') then
    local OldEscapeHandler = EscapeHandler
    function EscapeHandler()
        if not import('/scfa/modules/lua/ui/game/replay_timeline.lua').OnEscape() then
            OldEscapeHandler()
        end
    end
end

-- Esc, and Back on a phone, first closes our dialog or list on top, the newest of them: a profile, a lobby's map picker,
-- the game menu. Only with none open does it do what the screen under them wants of it: ask to exit, leave the lobby.
do
    local OldEscapeHandler = EscapeHandler
    function EscapeHandler()
        if not import('/scfa/modules/lua/ui/launcher/widgets.lua').CloseNewest() then
            OldEscapeHandler()
        end
    end
end

-- Added in our engine implementation (issue #796), server games: the game server keeps a player on their own army
-- when they ask to watch another one. In a game with cheats FAF's spawn menu asks when an army is picked in it, and
-- spawns for the picked army whatever the answer, so the player is told that what they spawn there isn't theirs.
-- Armies are numbered from 1; kept is 0 for an observer, whom the server keeps on no army.
if not rawget(getfenv(1), 'OnServerFocusRefused') then
    local lastShown = false
    function OnServerFocusRefused(asked, kept)
        LOG('Server game: the server keeps this player on army ' .. tostring(kept) .. ', not army ' .. tostring(asked))
        local info = SessionGetScenarioInfo()
        local cheats = info and info.Options and tostring(info.Options.CheatsEnabled) == 'true'
        if kept < 1 or not cheats then
            return
        end
        local now = GetSystemTimeSeconds()
        if lastShown and now - lastShown < 5 then
            return
        end
        lastShown = now
        local army = GetArmiesTable().armiesTable[asked]
        local name = army and (army.nickname or army.name) or tostring(asked)
        import('/lua/ui/game/textdisplay.lua').PrintToScreen({
            text = LOCF("<LOC server_game_0002>The game server keeps you on your own army. Units spawned for %s belong to %s.", name, name),
            size = 18,
            color = 'ffffd700',
            duration = 8,
            location = 'centertop',
        })
    end
end

-- Added in our engine implementation (issue #721): a player who doesn't simulate plays from one player's PC, and a
-- second PC that runs the same game checks what the first one shows. The engine calls this once for a pair of them that
-- differs: host is the player whose PC the view comes from, other the one whose PC says otherwise.
if not rawget(getfenv(1), 'OnServerHostsDiffer') then
    function OnServerHostsDiffer(host, other)
        LOG('Server game: the view from ' .. tostring(host) .. ' differs from what ' .. tostring(other) .. ' holds')
        import('/lua/ui/game/textdisplay.lua').PrintToScreen({
            text = LOCF("<LOC server_game_0003>You see the game of %s's PC. The one on %s's PC differs: one of the two is out of sync.", host, other),
            size = 18,
            color = 'ffffd700',
            duration = 12,
            location = 'centertop',
        })
    end
end

-- In a game on a game server the match goes on without a player who fell out of it, so no dialog opens: the others read
-- an announcement about it. `what` is 'lost' (the seat is kept for `seconds`; 0: no
-- time is told, as the host's own server starts their game again), 'returning', 'back' or 'gone'.
if not rawget(getfenv(1), 'OnServerPlayerAway') then
    function OnServerPlayerAway(name, what, seconds)
        local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T
        local title, body
        if what == 'lost' then
            title = T('%s lost the connection.', name)
            body = seconds > 0 and T('The match goes on, and the seat is kept for %s.',
                string.format('%d:%02d', math.floor(seconds / 60), math.mod(seconds, 60)))
                or T('The match goes on without them.')
        elseif what == 'returning' then
            title = T('%s is on the way back.', name)
        elseif what == 'back' then
            title = T('%s is back in the game!', name)
        else
            title = T('%s didn\'t come back in time.', name)
            body = T('The match goes on without them.')
        end
        LOG('Server game: told the player: ' .. title .. (body and ' ' .. body or ''))
        import('/lua/ui/game/announcement.lua').CreateAnnouncement(title, nil, body)
    end
end

-- The score screen is open, or the server sent the player's score history and it opens now. `stopped`: the match was
-- ended before it had a result, so an army that still stood hasn't won: the title is "Score".
local function ScoreScreenTakesOver(stopped)
    local data = import('/lua/ui/dialogs/hotstats.lua').scoreData
    local score = import('/lua/ui/dialogs/score.lua')
    if score.scoreScreenActive then
        return true
    end
    if data and data.interval and data.current and data.history then
        local army = GetArmiesTable().armiesTable[GetFocusArmy()]
        LOG('Server game: the server has gone quiet after sending the score; opening the score screen')
        local result = import('/lua/ui/game/gameresult.lua').ScfaResultOf(GetFocusArmy())
        local victory = army ~= nil and not army.outOfGame
        if result == 'victory' or result == 'defeat' then
            victory = result == 'victory'
        elseif result == 'draw' or (stopped and not (army and army.outOfGame)) then
            victory = nil
        end
        score.CreateDialog(victory)
        return true
    end
    return false
end

-- Issue #190: in a game on a game server, the engine calls this with true once the server has sent nothing for 3 s,
-- and with false when it is heard from again. A server sends a player's score history (Sync.ScoreAccum) when that
-- player's game is over: their defeat in a game whose defeated players leave, or the game's end. Then the score screen
-- opens, as it does for a lockstep player who leaves after their defeat. Otherwise the game's Connectivity dialog shows
-- the other players going quiet; with no other player connected it has nobody to show, so a message says it.
if not rawget(getfenv(1), 'OnServerGameQuiet') then
    local quietDialog = false
    function OnServerGameQuiet(quiet)
        if not quiet then
            if quietDialog then
                quietDialog:Destroy()
                quietDialog = false
            end
            return
        end
        if ScoreScreenTakesOver() then
            return
        end
        for _, client in GetSessionClients() do
            if client.connected and not client['local'] then
                return
            end
        end
        if not quietDialog then
            LOG('Server game: the server has gone quiet and no other player is connected; telling the player')
            quietDialog = import('/lua/ui/uiutil.lua').QuickDialog(GetFrame(0),
                "<LOC server_game_0001>No answer from the game server. The game goes on when it answers again.",
                "<LOC _Exit>Exit", function() quietDialog = false ExitGame() end,
                nil, nil, nil, nil, true, nil)
        end
    end
end

-- In a game on a game server, the engine calls this once, when that server is gone for good: it closed the game (`why`,
-- in its own words) or the link to it couldn't be won back (`why` is empty). `wayBack`: the launcher keeps the match, as
-- the server may still run it. The match stands still from here on, so all there is left is to leave it.
if not rawget(getfenv(1), 'OnServerGameLost') then
    local function WhatHappened(T, why, wayBack)
        if why == '' then
            local text = T('The connection to the game server is lost. This match can\'t go on here.')
            if wayBack then
                text = text .. ' ' .. T('If it is still running, the launcher shows you the way back.')
            end
            return text
        elseif why == 'the game is done' then
            return T('The match is over.')
        end
        local found, _, organiser = string.find(why, '^stopped by the organiser(.*)$')
        if found then
            local _, _, reason = string.find(organiser, '^: (.+)$')
            return reason and T('The organiser has ended this match: %s', reason)
                or T('The organiser has ended this match.')
        end
        return T('The game server is gone. This match can\'t go on.')
    end
    function OnServerGameLost(why, wayBack)
        OnServerGameQuiet(false) -- its message says that the game goes on when the server answers
        import('/lua/ui/dialogs/disconnect.lua').DestroyDialog()
        local stopped = why ~= '' and why ~= 'the game is done'
        local withScore = ScoreScreenTakesOver(stopped)
        if withScore and not stopped then
            return -- the match ended as matches do
        end
        local text = WhatHappened(import('/scfa/modules/lua/ui/launcher/lang.lua').T, why, wayBack)
        LOG('Server game: told the player: ' .. text)
        local QuickDialog = import('/lua/ui/uiutil.lua').QuickDialog
        if withScore then
            -- Over the score screen, which opens in the next frames and has its own way out.
            ForkThread(function()
                WaitSeconds(1)
                QuickDialog(GetFrame(0), text, "<LOC _Ok>OK", nil, nil, nil, nil, nil, true, nil)
            end)
            return
        end
        QuickDialog(GetFrame(0), text, "<LOC _Exit>Exit", function() ExitGame() end, nil, nil, nil, nil, true, nil)
    end
end

-- Escape while a game loads asks whether to leave it (/scfa/modules/lua/ui/game/leaveload.lua).
do
    local OldEscapeHandler = EscapeHandler
    function EscapeHandler()
        local ok, took = pcall(function()
            return import('/scfa/modules/lua/ui/game/leaveload.lua').OnEscape()
        end)
        if not ok then
            WARN('LOADING: Escape: ' .. tostring(took))
        end
        if not (ok and took) then
            OldEscapeHandler()
        end
    end
end
