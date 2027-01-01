-- Engine hook on /lua/SimCallbacks.lua (appended to FAF's file).
--
-- The changelog preview's Restart: the scene built again, only in a preview session. The launcher's background battle's
-- showcase: a unit the Units page asked to see in 3D (menubattle.lua), only in that battle.

Callbacks.ScfaPreviewRestart = function(data, units)
    local options = ScenarioInfo.Options or {}
    if type(options.ScfaPreview) == 'table' then
        import('/scfa/modules/lua/sim/unitpreview.lua').Restart()
    end
end

Callbacks.ScfaBattleShowcase = function(data, units)
    local options = ScenarioInfo.Options or {}
    if options.ScfaMenuBattle == true or options.ScfaMenuBattle == 'true' then
        import('/scfa/modules/lua/sim/menubattle.lua').Showcase(data)
    end
end

-- The benchmark's next scene (/scfa/modules/lua/sim/benchmark.lua), only in its own game.
Callbacks.ScfaBenchmark = function(data, units)
    local options = ScenarioInfo.Options or {}
    if options.ScfaBenchmark == true or options.ScfaBenchmark == 'true' then
        import('/scfa/modules/lua/sim/benchmark.lua').Show(data.scene)
    end
end
