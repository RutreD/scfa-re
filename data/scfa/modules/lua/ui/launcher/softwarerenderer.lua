-- Added in our engine implementation: a notice when the processor draws the picture, as no graphics card of this computer
-- has a driver for the renderer (GetRenderFeatures().gpu.software, src/moho/render/RenderFeatures.cpp). Such a game is
-- many times slower than the same computer could be with a card, and nothing else on the screen says why.

local Prefs = import('/lua/user/prefs.lua')
local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')

local kTold = 'scfa_software_renderer_told'

--- Once: again only after a start on a graphics card, as when an update of the system took the driver away.
function Tell(launcher)
    local features = rawget(_G, 'GetRenderFeatures')
    local info = features and features() or {}
    if not info.gpu then
        return false -- no graphics device yet
    end
    local software = info.gpu.software == true
    if software == (Prefs.GetFromCurrentProfile(kTold) == true) then
        return false
    end
    Prefs.SetToCurrentProfile(kTold, software)
    if rawget(_G, 'SavePreferences') then
        SavePreferences()
    end
    if not software then
        return false
    end
    launcher.notify:Add('graphics', T('The processor draws the picture'), T('That makes the game slow. Click to read why.'),
        function()
            Widgets.Message(launcher.root, T('The processor draws the picture'),
                T('The game found no graphics card with a %s driver in this computer, so the processor draws the picture. ' ..
                    'That is many times slower, on the lowest settings too. With a graphics card that has such a driver ' ..
                    'the game runs far better.', info.api == 'vulkan' and 'Vulkan' or 'Direct3D'))
        end)
    return true
end
