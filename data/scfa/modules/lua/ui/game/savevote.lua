-- Multiplayer save vote (issue #575): a panel at the top of the game while a vote runs, the players who have to agree
-- with their answers, Yes / No for this player, and the result once the save is written or the vote ends. The engine
-- runs the vote (ScfaSave_Request, ScfaSave_Answer, ScfaSave_State); this file only shows it.
--
-- Issue #580: while a player has dropped out, the panel offers "Save and rehost": everyone still in the game agrees,
-- the game saves where it leaves the dropped players, and the host can go on from that save in a new lobby, where the
-- dropped players' seats are open to anyone.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local C = Theme.Colors
local Scale = Theme.Scale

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
--- What the engine says (enginetext.lua) in the player's language.
local function Said(text)
    local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/enginetext.lua')
    return ok and type(m) == 'table' and type(m.Say) == 'function' and m.Say(text) or text
end

local panel = false
local lastKey = ''
local resultUntil = 0
local polling = false

local function Has(name)
    local kind = type(rawget(_G, name))
    return kind == 'function' or kind == 'cfunction'
end

-- A ranked game is rated when it ends; one continued later as a custom game would leave its result open.
local function IsRanked()
    local info = SessionGetScenarioInfo()
    return info and info.Options and info.Options.Ranked and true or false
end

--- Whether this game can be saved by a vote, and why not.
function Available()
    if not Has('ScfaSave_Available') or not SessionIsMultiplayer() or SessionIsReplay() then
        return false, ''
    end
    if IsRanked() then
        return false, T("Ranked games can't be saved.")
    end
    local available, why = ScfaSave_Available()
    return available, Said(why)
end

local testYes = false     -- /savevotepress: the Save button on screen now
local testPressed = false -- /savevotepress: pressed in this vote already

-- Remastered UI look (Options > Interface): the vote in the design's glass panel (voteglass.lua, social.js saveVote()).
local function Remastered()
    local ok, on = pcall(function() return import('/scfa/modules/lua/ui/remaster/remaster.lua').Enabled() end)
    return ok and on
end

local function Votes()
    return import('/scfa/modules/lua/ui/game/voteglass.lua')
end

local voteTotal = 0 -- the longest time left seen in this vote: the timer's full length

local function Close()
    testYes = false
    if panel then
        panel:Destroy()
        panel = false
    end
    if Votes().Current('save') then
        Votes().Close('save')
    end
end

-- The press test (/savevotepress): presses `onClick` 3 s into each vote this player can answer.
local function PressTest(onClick, what)
    if HasCommandLineArg('/savevotepress') and not testPressed then
        testPressed = true
        ForkThread(function()
            WaitSeconds(3)
            if testYes then
                LOG('SAVE VOTE: test: pressing ' .. what)
                testYes.onClick(testYes)
            end
        end)
    end
end

local function BuildGlass(state)
    -- drawn again in place every second while the vote runs
    if panel then
        panel:Destroy()
        panel = false
    end
    local title = state.rehost and LOC('<LOC scfa_vote_0020>Save and rehost?') or LOC('<LOC scfa_vote_0021>Save the game')
    if state.phase == 'saving' then
        title = LOC('<LOC scfa_vote_0022>Saving the game')
    elseif state.phase == 'saved' then
        title = LOC('<LOC scfa_vote_0023>Game saved')
    elseif state.phase == 'failed' then
        title = LOC('<LOC scfa_vote_0024>No save')
    end
    local line = Said(state.text or '')
    if state.phase == 'voting' then
        line = line .. string.format(' · %d s', math.ceil(state.secondsLeft or 0))
    end
    local rows = {}
    for _, voter in state.voters or {} do
        table.insert(rows, { name = voter.isLocal and (voter.name .. ' ' .. LOC('<LOC scfa_chat_0005>(you)')) or voter.name,
            answer = voter.answer == 'yes' and 'yes' or (voter.answer == 'no' and 'no' or '') })
    end
    local spec = { title = title, line = line, rows = rows }
    testYes = false
    if state.canAnswer then
        local yes = { label = LOC('<LOC scfa_vote_0025>Save'), onClick = function() ScfaSave_Answer(true) end }
        spec.buttons = { yes, { label = LOC('<LOC _No>No'), red = true, onClick = function() ScfaSave_Answer(false) end } }
        testYes = { onClick = function() yes.onClick() end }
        PressTest(yes.onClick, 'Save')
    end
    if state.phase == 'voting' and state.secondsLeft then
        voteTotal = math.max(voteTotal, state.secondsLeft)
        spec.timer = { system = true, start = GetSystemTimeSeconds() - (voteTotal - state.secondsLeft), duration = voteTotal }
    else
        voteTotal = 0
    end
    Votes().Show('save', spec)
end

local function Line(parent, text, size, color, above, gap)
    local line = Theme.Paragraph(parent, size or 14, color or C.text)
    line.Left:Set(function() return parent.Left() + Scale(18) end)
    line.Right:Set(function() return parent.Right() - Scale(18) end)
    if above then
        line.Top:Set(function() return above.Bottom() + Scale(gap or 6) end)
    else
        LayoutHelpers.AtTopIn(line, parent, 14)
    end
    line:SetText(text or '')
    return line
end

local function Build(state)
    if Remastered() then
        return BuildGlass(state)
    end
    Close()
    local frame = GetFrame(0)
    local root = Group(frame, 'save vote')
    root.Depth:Set(function() return frame.Depth() + 900 end)
    root.Width:Set(Scale(380))
    LayoutHelpers.AtHorizontalCenterIn(root, frame)
    LayoutHelpers.AtTopIn(root, frame, 120)
    Theme.UseGameSkin()
    local back = Theme.Panel(root, C.panel, C.lineStrong)
    LayoutHelpers.FillParent(back, root)
    back.Depth:Set(function() return root.Depth() end)

    local title = state.rehost and T('Save and rehost?') or T('Save the game?')
    if state.phase == 'saving' then
        title = T('Saving the game')
    elseif state.phase == 'saved' then
        title = T('Game saved')
    elseif state.phase == 'failed' then
        title = T('No save')
    end
    local head = Line(root, title, 18, C.text)
    local textLine = Said(state.text or '')
    if state.phase == 'voting' then
        textLine = textLine .. string.format('  (%d s)', math.ceil(state.secondsLeft or 0))
    end
    local above = Line(root, textLine, 13, C.muted, head, 6)
    for _, voter in state.voters or {} do
        local mark = voter.answer == 'yes' and T('agreed') or (voter.answer == 'no' and T('said no') or T('waiting'))
        local color = voter.answer == 'yes' and C.good or (voter.answer == 'no' and C.bad or (C.muted))
        above = Line(root, (voter.isLocal and T('%s (you)', voter.name) or voter.name) .. ': ' .. mark, 13, color, above, 4)
    end

    local bottom = above
    testYes = false
    if state.canAnswer then
        local yes = Theme.Button(root, T('Save'), function() ScfaSave_Answer(true) end, 'primary', { width = 160, height = 36 })
        local no = Theme.Button(root, T('No'), function() ScfaSave_Answer(false) end, 'secondary', { width = 160, height = 36 })
        LayoutHelpers.AtLeftIn(yes, root, 18)
        yes.Top:Set(function() return above.Bottom() + Scale(12) end)
        LayoutHelpers.RightOf(no, yes, 12)
        bottom = yes
        testYes = yes
        -- Test switch: /savevotepress presses Save (its own click handler) 3 s into each vote this player can answer;
        -- the panel is drawn again every second, so it presses the one shown then.
        if HasCommandLineArg('/savevotepress') and not testPressed then
            testPressed = true
            ForkThread(function()
                WaitSeconds(3)
                if testYes then
                    LOG('SAVE VOTE: test: pressing Save')
                    testYes.onClick(testYes)
                end
            end)
        end
    end
    root.Height:Set(function() return bottom.Bottom() - root.Top() + Scale(14) end)
    panel = root
end

-- "Save and rehost" while a player has dropped out and no vote runs.
local function BuildDropped(names)
    if Remastered() then
        Close()
        local rehost = { label = LOC('<LOC scfa_vote_0026>Save and rehost'), width = 220, onClick = function() Request(true) end }
        Votes().Show('save', { title = LOC('<LOC scfa_vote_0027>Dropped out'),
            line = table.concat(names, ', ') .. ' ' .. LOC('<LOC scfa_vote_0028>dropped out of the game'),
            buttons = { rehost } })
        LOG('SAVE VOTE: offering save and rehost: ' .. table.concat(names, ', ') .. ' dropped out')
        if HasCommandLineArg('/savevotepress') then
            ForkThread(function()
                WaitSeconds(3)
                if Votes().Current('save') then
                    LOG('SAVE VOTE: test: pressing Save and rehost')
                    rehost.onClick()
                end
            end)
        end
        return
    end
    Close()
    local frame = GetFrame(0)
    local root = Group(frame, 'save and rehost')
    root.Depth:Set(function() return frame.Depth() + 900 end)
    root.Width:Set(Scale(380))
    LayoutHelpers.AtHorizontalCenterIn(root, frame)
    LayoutHelpers.AtTopIn(root, frame, 120)
    Theme.UseGameSkin()
    local back = Theme.Panel(root, C.panel, C.lineStrong)
    LayoutHelpers.FillParent(back, root)
    back.Depth:Set(function() return root.Depth() end)
    local head = Line(root, T('%s dropped out of the game', table.concat(names, ', ')), 16, C.text)
    local text = Line(root, T('Save the game here and go on in a new lobby, where anyone can take their seat.'), 12,
        C.muted, head, 6)
    local button = Theme.Button(root, T('Save and rehost'), function() Request(true) end, 'primary', { width = 200, height = 36 })
    LayoutHelpers.AtLeftIn(button, root, 18)
    button.Top:Set(function() return text.Bottom() + Scale(12) end)
    root.Height:Set(function() return button.Bottom() - root.Top() + Scale(14) end)
    panel = root
    LOG('SAVE VOTE: offering save and rehost: ' .. table.concat(names, ', ') .. ' dropped out')
    -- Test switch: /savevotepress presses the button (its own click handler) 3 s after the panel shows.
    if HasCommandLineArg('/savevotepress') then
        ForkThread(function()
            WaitSeconds(3)
            if panel == root then
                LOG('SAVE VOTE: test: pressing Save and rehost')
                button.onClick(button)
            end
        end)
    end
end

local function KeyOf(state)
    local key = (state.phase or '') .. '|' .. (state.text or '') .. '|' .. tostring(state.canAnswer) .. '|' ..
        math.ceil(state.secondsLeft or 0)
    for _, voter in state.voters or {} do
        key = key .. '|' .. voter.name .. voter.answer
    end
    return key
end

local function Poll()
    if not Has('ScfaSave_State') then
        return
    end
    local state = ScfaSave_State()
    local phase = state.phase or 'idle'
    local now = GetSystemTimeSeconds()
    if phase == 'idle' then
        local dropped = state.dropped or {}
        if table.getn(dropped) > 0 and Available() then
            local key = 'dropped|' .. table.concat(dropped, '|')
            if key ~= lastKey then
                lastKey = key
                BuildDropped(dropped)
            end
            return
        end
        Close()
        lastKey = ''
        testPressed = false
        return
    end
    if phase == 'saved' or phase == 'failed' then
        local key = KeyOf(state)
        if key ~= lastKey then
            resultUntil = now + (state.rehost and 30 or 8)
            lastKey = key
            Build(state)
            if phase == 'saved' and state.path ~= '' then
                LOG('SAVE VOTE: saved to ' .. state.path)
            end
        elseif now > resultUntil then
            Close()
        end
        return
    end
    -- An ask in a ranked game comes only from a changed UI: this player says no for them, so the vote fails.
    if phase == 'voting' and state.canAnswer and IsRanked() then
        ScfaSave_Answer(false)
        return
    end
    local key = KeyOf(state)
    if key ~= lastKey then
        lastKey = key
        Build(state)
    end
end

--- Starts watching the vote for this game's UI.
function Start()
    if polling or not Has('ScfaSave_State') or not SessionIsMultiplayer() then
        return
    end
    polling = true
    ForkThread(function()
        while polling do
            local ok, why = pcall(Poll)
            if not ok then
                WARN('SAVE VOTE: ' .. tostring(why))
            end
            WaitSeconds(0.25)
        end
    end)
end

--- Asks the other players (the game menu's Save entry); with `rehost`, to save and rehost without the players who
--- dropped out.
function Request(rehost)
    local ok, why = ScfaSave_Request(rehost and true or false)
    if not ok and why and why ~= '' then
        Build({ phase = 'failed', text = why, voters = {} })
        resultUntil = GetSystemTimeSeconds() + 6
        lastKey = 'request|' .. why
    end
    return ok
end
