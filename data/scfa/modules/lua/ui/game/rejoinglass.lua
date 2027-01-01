-- Remastered UI look: what a player sees who takes their seat in a game back (/lua/ui/uimain.lua
-- UpdateRejoinScreen): the faction's loading picture, darkened, with one glass panel that says what goes on and how far
-- it is. While the map loads the loading screen (loadingglass.lua) says it instead, on the same picture, and this one is
-- away.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Prefs = import('/lua/user/prefs.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')

local langMod
local function T(text, ...)
    if langMod == nil then
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
    end
    if langMod then
        return langMod.T(text, unpack(arg))
    end
    return arg.n > 0 and string.format(text, unpack(arg)) or text
end

local kUnits = 0.8 -- the design's pixels are screen pixels at UI scale 1.25
local kWidth, kHeight = 760, 190
local kBar = kWidth - 100
local screen = false

--- The panel's title and the line under it for `stage`; the line has the share in it when there is a measure.
function Words(stage, progress)
    local percent = progress >= 0 and math.floor(progress * 100)
    if stage == 'connecting' then
        return T('Going back to your match'), T('Asking the other players for your seat')
    elseif stage == 'transfer' then
        return T('Going back to your match'), percent and T('Step 1 of 2: receiving the game, %d%%', percent) or
            T('Step 1 of 2: receiving the game')
    elseif stage == 'loading' then
        return T('Going back to your match'), T('Step 2 of 2: loading the map')
    elseif stage == 'spectating' then
        return LOC('<LOC rejoin_0014>Waiting for the game: spectators watch it with a delay'),
            LOC('<LOC rejoin_0015>It starts here by itself.')
    end
    return T('Going back to your match'), percent and T('Catching up, %d%%', percent) or
        T('Catching up')
end

--- Where the light is on the bar after `seconds` of a stage: its start and its length as shares of the bar. Without a
--- measure a short piece runs along it, which can't be read as a share.
function Light(progress, seconds)
    if progress >= 0 then
        return 0, math.min(1, progress)
    end
    return 0.85 * (0.5 - 0.5 * math.cos(seconds * 1.5)), 0.15
end

local function Build()
    local factions = import('/lua/factions.lua').Factions
    local faction = factions[Prefs.GetFromCurrentProfile('LoadingFaction')] or factions[1]
    local frame = GetFrame(0)
    local root = Bitmap(frame)
    LayoutHelpers.FillParent(root, frame)
    root.Depth:Set(frame:GetTopmostDepth() + 1)
    root:SetSolidColor('ff020507')
    root.HandleEvent = function() return true end
    local picture = Bitmap(root, UIUtil.UIFile(faction.loadingTexture or '/UEF_load.dds'))
    LayoutHelpers.FillParent(picture, root)
    picture.Depth:Set(function() return root.Depth() + 1 end)
    local dim = Bitmap(root)
    dim:SetSolidColor('9e020507')
    LayoutHelpers.FillParent(dim, root)
    dim.Depth:Set(function() return root.Depth() + 2 end)

    local panel = Group(root, 'glass rejoin panel')
    LayoutHelpers.SetDimensions(panel, kWidth * kUnits, kHeight * kUnits)
    LayoutHelpers.AtCenterIn(panel, frame)
    panel.Depth:Set(function() return root.Depth() + 5 end)
    local skin = Frame.Faction(faction.DefaultSkin)
    Frame.Attach(panel, 'holo', skin, 0)
    local canvas, list = Glass.Canvas(panel, skin), {}
    local T, px = canvas.T, Glass.Px()
    local made = { root = root }
    made.title = canvas.Text(list, kWidth / 2, 62, '', 24, 'fff4fbfc', 'title', 'middle')
    canvas.Solid(list, 50, 104.5, kBar, 3, 5, Glass.Argb(T.dim, 0.45))
    made.light = canvas.Solid(list, 50, 103, 1, 6, 6, Glass.Argb(T.glow))
    made.words = canvas.Text(list, kWidth / 2, 148, '', 19, Glass.Argb(T.soft), false, 'middle')
    made.Light = function(from, long)
        made.light.Left:Set(function() return panel.Left() + math.floor((50 + from * kBar) * px) end)
        made.light.Width:Set(math.max(1, math.floor(long * kBar * px)))
    end
    return made
end

local function Away()
    if screen and not IsDestroyed(screen.root) then
        screen.root:Destroy()
    end
    screen = false
end

local said = false

--- One line in the log for each step the player is shown, on this panel or the loading screen.
local function Say(stage)
    if said ~= stage then
        said = stage
        LOG('REJOIN: screen says ' .. stage .. ' (updated visuals)')
    end
end

--- `stage` is 'connecting', 'transfer', 'loading' or 'catchingUp' ('spectating': a live game's replay that hasn't begun
--- yet), with `progress` 0 to 1 or negative when there is no measure; '' takes the screen away.
function Update(stage, progress)
    if stage == '' then
        said = false
        Away()
        return
    end
    Say(stage)
    if stage == 'loading' and import('/scfa/modules/lua/ui/game/loadingglass.lua').Current() then
        Away()
        return
    end
    if not screen or IsDestroyed(screen.root) then
        screen = Build()
    end
    if screen.stage ~= stage then
        screen.stage, screen.since = stage, GetSystemTimeSeconds()
    end
    local title, words = Words(stage, progress)
    screen.title:SetText(title)
    screen.words:SetText(words)
    screen.Light(Light(progress, GetSystemTimeSeconds() - screen.since))
end

local failed = false

--- Update in any look, as the original game has no such screen to stay close to; `old`, the plain one, for the rest of a
--- rejoin once this one failed, so a player who comes back always sees what goes on.
function Show(stage, progress, old)
    if not failed and rawget(_G, 'ScfaUi_Svg') ~= nil then
        local ok, why = pcall(Update, stage, progress)
        if ok then
            return
        end
        failed = true
        WARN('REJOIN: ' .. tostring(why))
        pcall(Away)
    end
    old(stage, progress)
end
