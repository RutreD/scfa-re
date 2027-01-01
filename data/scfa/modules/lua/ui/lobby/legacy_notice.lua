-- The legacy launch's notice (docs/network/LEGACY_GPGNET.md). A game FAF's Java client started over GPGNet connects through
-- the client's ICE adapter, not the engine's own network, so its connection speed and performance aren't ours to
-- promise. A panel at the top of the lobby says so for kSeconds, or until the player closes it, once per game start.
-- The engine sets the global ScfaLegacyAdapterLink for such a start (src/moho/app/CScApp.cpp); elsewhere it is nil and
-- nothing shows.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local FlatPanel = import('/scfa/modules/lua/ui/controls/flat_panel.lua')
local FlatTextButton = import('/scfa/modules/lua/ui/controls/flat_text_button.lua').FlatTextButton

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
local function Mark(text) return text end

local kSeconds = 15

Title = Mark('Legacy launch through the FAF client\'s ICE adapter')
Lines = {
    Mark('This game connects through the FAF client\'s ICE adapter, not the engine\'s own network.'),
    Mark('Connection speed and game performance aren\'t guaranteed in this mode.'),
}

local shown = false
local panel = false

function Active()
    return rawget(_G, 'ScfaLegacyAdapterLink') == true
end

--- Whether the notice is on screen now.
function Visible()
    return panel and not IsDestroyed(panel) or false
end

function Close()
    if Visible() then
        panel:Destroy()
    end
    panel = false
end

--- Shows the notice over `parent` (FAF's lobby screen; the whole frame when nil). Once per game start, legacy only.
function Show(parent)
    if shown or not Active() then
        return false
    end
    parent = parent or GetFrame(0)
    if not parent or IsDestroyed(parent) then
        return false
    end
    shown = true
    LOG('scfa-re: legacy launch notice shown (the FAF client\'s ICE adapter runs this game\'s connections)')

    panel = FlatPanel.FlatPanel(parent, 'ScfaLegacyLaunchNotice')
    -- Over everything on screen now: our lobby screen takes the topmost depth when it is built, so the hooks show
    -- this a moment after the lobby's screens are up.
    panel.Depth:Set(GetFrame(0):GetTopmostDepth() + 10)
    LayoutHelpers.SetDimensions(panel, 640, 74)
    LayoutHelpers.AtHorizontalCenterIn(panel, parent)
    LayoutHelpers.AtTopIn(panel, parent, 14)

    local title = UIUtil.CreateText(panel, T(Title), 15, UIUtil.titleFont)
    title:SetColor('ffffc04d')
    title:DisableHitTest()
    LayoutHelpers.AtLeftTopIn(title, panel, 14, 8)
    title.Depth:Set(function() return panel.Depth() + 2 end)

    local above = title
    for _, line in Lines do
        local text = UIUtil.CreateText(panel, T(line), 12, UIUtil.bodyFont)
        text:SetColor('ffd8dde0')
        text:DisableHitTest()
        LayoutHelpers.Below(text, above, 3)
        text.Depth:Set(function() return panel.Depth() + 2 end)
        above = text
    end

    local close = FlatTextButton(panel, 'X', 14)
    LayoutHelpers.AtRightTopIn(close, panel, 6, 4)
    close.Depth:Set(function() return panel.Depth() + 3 end)
    close.OnClick = function()
        Close()
    end

    local shownPanel = panel
    ForkThread(function()
        WaitSeconds(kSeconds)
        if panel == shownPanel then
            Close()
        end
    end)
    return true
end
