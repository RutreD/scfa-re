-- Engine hook (data/scfa, mounted at /scfa): appended to FAF's /lua/ui/game/gameresult.lua, so its locals are FAF's.
--
-- Remastered UI look (Options > Interface): the player's own result is a banner in the middle with the way to the
-- score (/scfa/modules/lua/ui/game/noticeglass.lua) instead of the word on the menu tab. Everything else is FAF's:
-- other players' results are announced, the sounds, the game-over state and Score in the top menu.
-- In every look the results are kept for the score screen (ScfaResultOf).
do
    local Remaster = import('/scfa/modules/lua/ui/remaster/remaster.lua')
    local fafDoGameResult = DoGameResult
    local scfaResults = {}

    -- The first word of the sim's string ("victory 10").
    local function Word(full)
        local condPos = string.find(full, ' ')
        return condPos and string.sub(full, 1, condPos - 1) or full
    end

    --- How the match ended for an army: 'victory', 'defeat', 'draw', or nil while it has no result. The first one
    --- counts. The winner of a match is out of the game as well (FAF makes everybody an observer), so that says nothing.
    function ScfaResultOf(armyIndex)
        return scfaResults[armyIndex]
    end

    local function Result(armyIndex, full)
        -- FAF's handler gets the sim's whole string, as it cuts it itself
        local result = Word(full)
        if armyIndex ~= GetFocusArmy() or result == 'score' or announced[armyIndex] then
            return fafDoGameResult(armyIndex, full)
        end
        announced[armyIndex] = true

        local victory = result == 'victory'
        if victory then
            PlaySound(Sound({ Bank = 'Interface', Cue = 'UI_END_Game_Victory' }))
        else
            PlaySound(Sound({ Bank = 'Interface', Cue = 'UI_END_Game_Fail' }))
        end

        local tabs = import('/lua/ui/game/tabs.lua')
        tabs.OnGameOver()
        local score = import('/lua/ui/dialogs/score.lua')
        local function OpenScore()
            UIUtil.QuickDialog(GetFrame(0),
                "<LOC EXITDLG_0003>Are you sure you'd like to exit?",
                '<LOC _Yes>', function()
                    score.CreateDialog(victory)
                end,
                '<LOC _No>', nil,
                nil, nil,
                true,
                { escapeButton = 2, enterButton = 1, worldCover = true })
        end
        if result == 'draw' then
            -- a draw has no banner of its own: FAF's word on the tab
            tabs.TabAnnouncement('main', LOC(MyArmyResultStrings[result]))
        else
            import('/scfa/modules/lua/ui/game/noticeglass.lua').Result(victory, OpenScore)
        end
        tabs.AddModeText('<LOC _Score>', OpenScore)
    end

    function DoGameResult(armyIndex, result)
        local word = Word(result)
        if word ~= 'score' and not scfaResults[armyIndex] then
            scfaResults[armyIndex] = word
        end
        if not Remaster.Enabled() then
            return fafDoGameResult(armyIndex, result)
        end
        local ok, why = pcall(Result, armyIndex, result)
        if not ok then
            WARN('game result: ' .. tostring(why))
        end
    end
end
