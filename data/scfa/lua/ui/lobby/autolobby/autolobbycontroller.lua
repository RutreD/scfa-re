-- scfa-re hook of FAF's lua/ui/lobby/autolobby/autolobbycontroller.lua, the matchmaker's lobby. When the engine can't
-- start the game (LaunchFailed: the match's map isn't on this computer, the map has too few start spots), FAF's
-- controller only notes it in a debug line and tells the server 'Failed'; its status thread then says 'Ready' again
-- every two seconds, and the player sits on the connection screen while the other players' game waits for them. Here
-- the reason goes to the log and onto the screen, the status stays 'Failed', and the player can leave: in a match the
-- in-game launcher started, back to the launcher, which shows the reason too (FafOnline_MatchProblem); in a game
-- another client started, the game closes, which that client sees as the game ending.
--
-- The engine appends this file to FAF's (SCR_LuaDoFileConcat), so the file's locals (AutolobbyEngineStrings) are in
-- scope. If a later FAF file renames what this wraps, the guards leave FAF's behaviour as it is.

--- What the engine says (enginetext.lua) in the player's language.
local function ScfaSaid(text)
    local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/enginetext.lua')
    return ok and type(m) == 'table' and type(m.Say) == 'function' and m.Say(text) or text
end

do
    local Communications = rawget(getfenv(1), 'AutolobbyCommunications')
    -- FAF's Lua errors on reading an undefined name: a later file without this table leaves the reasons as keys.
    local _, engineStrings = pcall(function() return AutolobbyEngineStrings end)
    if Communications and Communications.LaunchFailed and Communications.CreateLaunchStatus then
        local fafLaunchFailed = Communications.LaunchFailed
        local fafCreateLaunchStatus = Communications.CreateLaunchStatus

        local langMod
        local function Lang()
            if langMod == nil then
                local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
                langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
            end
            return langMod or nil
        end
        local function T(text, ...)
            local m = Lang()
            if m then return m.T(text, unpack(arg)) end
            return arg.n > 0 and string.format(text, unpack(arg)) or text
        end

        --- The reason as words: the engine sends a key of FAF's strings (StartSpots) or a sentence of its own.
        local function ReasonText(reasonKey)
            local key = tostring(reasonKey or '')
            local text = (type(engineStrings) == 'table' and engineStrings[key]) or key
            local ok, localized = pcall(LOC, text)
            text = ok and localized or text
            if text == '' then
                text = T('the engine gave no reason')
            end
            return text
        end

        Communications.LaunchFailed = function(self, reasonKey)
            local said = ReasonText(reasonKey)
            local reason = ScfaSaid(said)
            WARN('LOBBY: the matchmaker game could not start: ' .. said)
            self.ScfaLaunchFailure = reason
            fafLaunchFailed(self, ScfaSaid(reasonKey))
            if rawget(_G, 'FafOnline_MatchProblem') then
                pcall(FafOnline_MatchProblem, said) -- logged there; the launcher translates it as it shows it
            end
            -- FAF's own file shows the reason and keeps the status Failed when it marks the launch failed (issue #712)
            if self.ScfaFailureDialog or rawget(self, 'LaunchFailure') ~= nil then
                return
            end
            local shown, why = pcall(function()
                local UIUtil = import('/lua/ui/uiutil.lua')
                self.ScfaFailureDialog = UIUtil.ShowInfoDialog(GetFrame(0),
                    T('The game could not start: %s\n\nThe other players\' game has started without you. Exit to leave the match.', reason),
                    '<LOC _Exit>Exit', function()
                        -- The lobby's connections close with it; then the way out (the launcher, or the game ends).
                        pcall(function()
                            import('/lua/ui/lobby/autolobby/autolobbyinterface.lua').GetSingleton():Destroy()
                        end)
                        if not IsDestroyed(self) then
                            pcall(self.Destroy, self)
                        end
                        ExitApplication()
                    end)
            end)
            if not shown then
                WARN('LOBBY: the launch failure dialog: ' .. tostring(why))
            end
        end

        -- Once the launch failed the status stays 'Failed', for the server and the other players, instead of 'Ready'.
        Communications.CreateLaunchStatus = function(self, connectionMatrix)
            if self.ScfaLaunchFailure then
                return 'Failed'
            end
            return fafCreateLaunchStatus(self, connectionMatrix)
        end
    else
        WARN('LOBBY: scfa-re autolobby hook: FAF\'s controller has no LaunchFailed/CreateLaunchStatus; left as it is')
    end
end

-- Carried players (issue #722, docs/network/CARRIED_PLAYERS_LOBBY.md): a matchmaker game has no player who sets options,
-- so the match's own game option ScfaCarriedPlayers, "On", turns the mode on, and ScfaOwnPrograms Crash Protection. FAF's controller puts the game options of
-- the command line into GameOptions, and the host's hold for every player. The host's game tells the engine as it starts
-- hosting, and every player's screen says who simulates and who is carried by whom, or, with the mode on, why every PC
-- simulates. FAF's controller launches five seconds after every player is ready, so the line is there before the start.
do
    local Communications = rawget(getfenv(1), 'AutolobbyCommunications')

    --- The engine's own methods are C functions, which this Lua's `type` names 'cfunction'.
    local function Callable(value)
        local kind = type(value)
        return kind == 'function' or kind == 'cfunction'
    end

    local function Try(step, ...)
        local ok, why = pcall(step, unpack(arg))
        if not ok then
            WARN('LOBBY: carried players in a matchmaker game: ' .. tostring(why))
        end
    end

    local function TellChoice(self)
        -- Not in a game on a server, which simulates itself.
        if Callable(self.SetCarriedPlayers) and not rawget(_G, 'ServerLobbySession') then
            self:SetCarriedPlayers(self.GameOptions.ScfaCarriedPlayers == 'On')
            if Callable(self.SetOwnPrograms) then -- Crash Protection
                self:SetOwnPrograms(self.GameOptions.ScfaOwnPrograms == 'On')
            end
        end
    end

    local function ShowPlan(self)
        if IsDestroyed(self) or not Callable(self.GetCarryPlan) then
            return
        end
        local screen = import('/lua/ui/lobby/autolobby/autolobbyinterface.lua').GetSingleton()
        if not screen or IsDestroyed(screen) then
            return
        end
        local plan = self:GetCarryPlan()
        local words = plan and plan.on and plan.text or ''
        local line = screen.ScfaCarryPlan
        if not line then
            if words == '' then
                return
            end
            local UIUtil = import('/lua/ui/uiutil.lua')
            line = UIUtil.CreateText(screen, '', 16, UIUtil.bodyFont)
            line:SetDropShadow(true)
            line:DisableHitTest()
            import('/lua/maui/layouthelpers.lua').CenteredBelow(line, screen.ConnectionMatrix, 16)
            screen.ScfaCarryPlan = line
        end
        line:SetText(ScfaSaid(words))
    end

    if Communications and Communications.Hosting then
        local fafHosting = Communications.Hosting
        Communications.Hosting = function(self)
            Try(TellChoice, self)
            fafHosting(self)
        end
        -- The engine calls it each time the host's plan changes.
        Communications.CarryPlanChanged = function(self)
            Try(ShowPlan, self)
        end
    else
        WARN('LOBBY: scfa-re autolobby hook: FAF\'s controller has no Hosting; its games have no carried players')
    end
end

-- A matchmaker game FAF's Java client started over GPGNet says it plays through the client's ICE adapter
-- (/scfa/modules/lua/ui/lobby/legacy_notice.lua). This file loads as the matchmaker's lobby is made; the notice goes
-- over the whole frame a moment later, once that lobby's screen is up.
-- Nothing here runs outside a legacy launch, and an error in it never reaches FAF's controller.
if rawget(_G, 'ScfaLegacyAdapterLink') == true then
    ForkThread(function()
        WaitSeconds(1)
        local noticed, why = pcall(function()
            import('/scfa/modules/lua/ui/lobby/legacy_notice.lua').Show()
        end)
        if not noticed then
            WARN('LOBBY: scfa-re autolobby hook: legacy launch notice: ' .. tostring(why))
        end
    end)
end
