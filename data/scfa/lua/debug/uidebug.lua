-- Engine hook (data/scfa, mounted at /scfa): appended to FAF's /lua/debug/uidebug.lua.
--
-- The key for the frames per second switches the engine's performance panel (moho/render/PerformancePanel.h). FAF's
-- counter took a mean of smoothed values in Lua with every frame.

--- Tells the engine how the interface looks: the colours of the player's faction and its font. Its scale the engine knows.
function StylePerformancePanel()
    local UIUtil = import('/lua/ui/uiutil.lua')
    local look = import('/scfa/modules/lua/ui/remaster/vector.lua').Palette(UIUtil.GetCurrentSkinName())
    ConExecute(string.format('ren_PerformancePanelStyle %s %s %s %s %s', look.glow, look.soft, look.text, look.tint,
        UIUtil.bodyFont()))
end

function ShowFPS()
    StylePerformancePanel()
    ConExecute('ren_PerformancePanel')
end
