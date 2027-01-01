-- scfa-re: independent launcher and HUD scales. Retail uses one scale for both.
-- menu_scale sizes pre-game controls. menu_text_scale is an absolute font scale
-- (zero follows the controls). ui_scale still sizes the match and replay HUD.
--
-- FAF's Lua reads `ui_scale` once, when /lua/maui/layouthelpers.lua loads, into a local of that module (and of
-- effecthelpers.lua and hotstats.lua). Most layout helpers read that local when a position is computed (AtLeftIn,
-- Below, a bitmap's width), not when the control is built, so a new scale reaches them when every computed position
-- is worked out again: `Apply` sets the new scale, marks every computed value of every control dirty, and in a game
-- runs the HUD's layout pass again (what the layout key does), for the sizes the layouts set once. The hooks of
-- layouthelpers.lua and text.lua make fixed sizes and font sizes computed values, so they follow too, and that of
-- grid.lua keeps the size a grid's items were given.
--
-- "Interface size follows the display" (ui_scale_auto): ui_scale follows the nearest step for the display the game
-- window is on (Windows' Scale setting: 150 % gives 1.5), at startup and whenever it changes (the engine calls
-- uimain.lua's OnDisplayScaleChanged). It starts on for players whose `ui_scale` is unset or 100 %, and goes off when
-- the player picks another scale by hand. On a touch screen it follows at two thirds (MatchScale).
--
-- The window can be too small for the HUD at the chosen scale (1280x720 at UI Scale 2: the economy panel, the
-- top-centre tabs and the score panel overlap, and the HUD fills the top third). The layout then uses the largest
-- step the window fits (`FitScale`), and goes back to the chosen one when the window grows again; `ui_scale` keeps the
-- player's choice.
--
-- All of that is for an engine without `ScfaUi_InterfaceSize` and for touch screens. Elsewhere the engine enlarges the
-- interface (issue #1113): Lua's own factor stays 1, the root frame is as many units wide as fit into the window, and
-- whatever a mod or an old dialog writes into a control is enlarged with the rest.
--
-- Engine functions are looked up with rawget: FAF's Lua errors on reading a global that doesn't exist.

local Prefs = import('/lua/user/prefs.lua')

--- The steps FAF's options screen offers for `ui_scale`. A touch screen has larger ones too (options.lua adds them
--- there): a phone's 1080 or 1440 lines are 65 to 75 mm of glass and its system's scale is 2.5 to 4, so at 200 % the
--- HUD and the launcher would be smaller the sharper the phone (issue #667).
Steps = { 0.8, 1.0, 1.25, 1.5, 1.75, 2.0 }
local onTouch = rawget(_G, 'Touch_Screen') and Touch_Screen()
if onTouch then
    for _, step in { 2.25, 2.5, 3.0, 3.5, 4.0 } do
        table.insert(Steps, step)
    end
end

--- The step nearest `scale`; the smaller one when it lies half way.
function Nearest(scale)
    local best = 1.0
    local bestDistance = nil
    for _, step in Steps do
        local distance = math.abs(step - scale)
        if bestDistance == nil or distance < bestDistance - 0.0001 then
            best = step
            bestDistance = distance
        end
    end
    return best
end

--- The scale of the display the game window is on, or nil on an engine without `GetDisplayScale`.
function DisplayScale()
    local get = rawget(_G, 'GetDisplayScale')
    if not get then
        return nil
    end
    local ok, scale = pcall(get)
    if ok and type(scale) == 'number' and scale > 0 then
        return scale
    end
    return nil
end

--- The match's step for a display of the scale `display`. A touch screen is held in the hands and its glass is small:
--- at its system's scale, made for reading, FAF's panels left a phone's map a strip in the middle. At two thirds of it
--- a build button is still 6 mm, as wide as a fingertip's touch.
local TOUCH_MATCH = 2 / 3
local function MatchScale(display)
    return Nearest(onTouch and display * TOUCH_MATCH or display)
end

local function Options()
    return Prefs.GetFromCurrentProfile('options') or {}
end

-- The launcher can run over a live background battle. SessionIsActive alone
-- cannot distinguish its controls from a player's HUD.
local inMenu = true
local inScore = false
local textFactor = 1

function FontSize(points)
    return type(points) == 'number' and points * textFactor or points
end

--- The room FAF's stock HUD needs at UI Scale 1, in pixels. Width: the top-centre tabs (180 wide) sit in the middle,
--- the economy panel ends 338 from the left edge and the score panel starts 338 from the right, so the row fits from
--- 2 x (338 + 90) = 856, plus a margin. Height: the score panel (down to 263) above the construction panel (138 tall)
--- on the right, plus a margin. Measured on FAF's HUD at 1920x1080 (issue #465); both grow with the scale.
HudWidth = 860
HudHeight = 410

--- How many pixels of the window the engine draws a unit of the interface with (ScfaUi_InterfaceSize, issue #1113),
--- whatever the resolution of the picture is: given `pixels`, it does so from here on. Nil where the sizes are
--- multiplied here: with the engine's `ui_EngineUnits` off, and on a touch screen, whose wheel and gestures count in
--- pixels.
local function EngineSize(pixels)
    local size = not onTouch and rawget(_G, 'ScfaUi_InterfaceSize')
    if not size then
        return nil
    end
    if pixels then
        return size(pixels)
    end
    return size()
end

--- Whether `ui_EngineUnits` was switched since the sizes were set: the engine or this module has to let go of them.
local function Switched(factor)
    local size = not onTouch and rawget(_G, 'ScfaUi_InterfaceSize')
    if not size then
        return false
    end
    local pixels, enlarges = size()
    return enlarges == false or (enlarges and factor ~= 1)
end

--- How many pixels a unit of the interface has: 1 where the sizes are multiplied here.
function PixelsPerUnit()
    return EngineSize() or 1
end

--- As PixelsPerUnit, in pixels of the picture, for what the engine draws into it: the signs and lines on the map.
function PicturePixelsPerUnit()
    local size = not onTouch and rawget(_G, 'ScfaUi_InterfaceSize')
    if not size then
        return 1
    end
    local pixels, _, picture = size()
    return picture or pixels or 1
end

--- The size of the first head's root frame in pixels, or nil before the UI layer exists.
local function WindowSize()
    local getFrame = rawget(_G, 'GetFrame')
    if not getFrame then
        return nil
    end
    local ok, frame = pcall(getFrame, 0)
    if not ok or not frame then
        return nil
    end
    local okW, width = pcall(function() return frame.Width() end)
    local okH, height = pcall(function() return frame.Height() end)
    if okW and okH and type(width) == 'number' and type(height) == 'number' and width > 0 and height > 0 then
        local pixels = PixelsPerUnit()
        return width * pixels, height * pixels
    end
    return nil
end

--- The scale the layout uses for the `chosen` UI Scale in a window of `width` x `height`: the chosen one when the HUD
--- fits, else the largest step that fits, else (a window smaller than the smallest step allows) the scale that fits.
function FitScale(chosen, width, height)
    if not width or not height then
        return chosen
    end
    local fit = math.min(width / HudWidth, height / HudHeight)
    if chosen <= fit then
        return chosen
    end
    local best = nil
    for _, step in Steps do
        if step <= fit and step <= chosen and (best == nil or step > best) then
            best = step
        end
    end
    return best or fit
end

--- The layout scale for the `chosen` UI Scale in the current window.
function Effective(chosen)
    return FitScale(chosen, WindowSize())
end

-- FAF's score screen is made for a window of 1024 x 768 units, about twice the HUD's room: its graph was a strip and its
-- texts lay over each other on a phone, and at 200 % in a 1920x1080 window.
local kScoreWidth, kScoreHeight = 1024, 768

--- The layout scale of the score screen: `scale`, or the one that fits the current window.
local function ScoreScale(scale)
    local width, height = WindowSize()
    return width and math.min(scale, width / kScoreWidth, height / kScoreHeight) or scale
end

-- Writes one option of the current profile. Nothing without a profile: FAF's SetToCurrentProfile errors then.
local function SetOption(key, value)
    if not Prefs.GetCurrentProfile() then
        return
    end
    local options = Options()
    if options[key] == value then
        return
    end
    options[key] = value
    Prefs.SetToCurrentProfile('options', options)
    -- Saved at once, as the options screen saves, so a crash doesn't lose it.
    local save = rawget(_G, 'SavePreferences')
    if save then
        save()
    end
end

--- Whether a profile that never had the choice starts following the display: when its `ui_scale` is unset or 100 %,
--- the size nobody has to pick.
function FollowsByDefault()
    local scale = Options().ui_scale
    return scale == nil or scale == 1.0
end

--- Whether `ui_scale` follows the display.
function FollowsDisplay()
    local follow = Options().ui_scale_auto
    if follow == nil then
        return FollowsByDefault()
    end
    return follow == true
end

--- The profile's `ui_scale`; before it has one (a first start, whose launcher makes the profile), the display's.
local function GameScale()
    local scale = Options().ui_scale
    if scale then
        return scale
    end
    local display = DisplayScale()
    return display and MatchScale(display) or 1
end

--- The layout scale a match gets in the current window, in the frame's own count: what the menus show of its interface
--- is measured by it.
function OfMatch()
    return Effective(GameScale()) / PixelsPerUnit()
end

--- The menus' scale: the profile's `menu_scale`; before it has one the display's where the match follows it, else the
--- match's. The profile is a file the player can edit: anything but a number counts as unset.
local function MenuScale()
    local scale = tonumber(Options().menu_scale)
    if scale then
        return scale
    end
    local display = FollowsDisplay() and DisplayScale()
    return display and Nearest(display) or GameScale()
end

-- Keep the wheel and the build bar legible on a high-resolution tablet. The profile's scale stays unchanged.
local function WheelScale(gameScale, follows)
    if not onTouch or Options().touch_scheme ~= 'griff_radial' or not (follows or FollowsDisplay()) then
        return gameScale
    end
    local width, height = WindowSize()
    if not width then return gameScale end
    return math.max(gameScale, Nearest(math.min(width / 1460, height / 850, 2.5)))
end

local function ScreenScale(gameScale)
    if not inMenu then
        local scale = Effective(inScore and gameScale or WheelScale(gameScale))
        return inScore and ScoreScale(scale) or scale, 1
    end
    local scale = Effective(MenuScale())
    local text = tonumber(Options().menu_text_scale) or 0
    -- Percentages are absolute. Keep text within the fixed-height menu rows.
    return scale, text > 0 and math.min(text / scale, 1.5) or 1
end

--- The size a match has where it follows this display: smaller than the display's own scale in a window without the
--- room for that. Nil while no scale is known. The options name it beside "On".
function FollowedScale()
    local display = DisplayScale()
    return display and Effective(WheelScale(MatchScale(display), true))
end

--- The default `ui_scale` for this display (used for option defaults).
function DefaultGameScale()
    local display = DisplayScale()
    return display and MatchScale(display) or 1
end

--- The default `menu_scale` for this display (used for option defaults and freshly created profiles).
function DefaultMenuScale()
    local display = DisplayScale()
    return display and Nearest(display) or 1
end

--- Seed a profile once from its current scale, before the options screen fills in
--- defaults: at startup, and when a first start has made its profile (launcher.lua).
--- Game and menu choices are independent afterwards.
function Seed()
    local options = Options()
    if options.ui_scale_auto == nil then
        SetOption('ui_scale_auto', FollowsByDefault())
    end
    if FollowsDisplay() then
        local display = DisplayScale()
        if display then
            SetOption('ui_scale', MatchScale(display))
        end
    end
    if options.menu_scale == nil then
        SetOption('menu_scale', MenuScale())
    end
end

-- Whether a profile's sizes count in the display's pixels: true, or its saved resolution as long as it was not seen
-- enlarged.
local kOwnPixels = 'scfa_interface_own_pixels'

-- What the player chooses now is in them, and a smaller resolution enlarges it no more (OnPictureFitted).
local function CountInOwnPixels()
    if EngineSize() and Prefs.GetFromCurrentProfile(kOwnPixels) ~= true then
        Prefs.SetToCurrentProfile(kOwnPixels, true)
    end
end

--- Seeds a freshly created profile for the current display: overrides desktop option defaults (100 %) that
--- Prefs.CreateProfile's GetCurrent() may have written, so phones and HiDPI displays keep their scale.
function SeedNewProfile()
    if not Prefs.GetCurrentProfile() then
        return
    end
    CountInOwnPixels()
    SetOption('ui_scale_auto', true)
    local display = DisplayScale()
    if display then
        SetOption('ui_scale', MatchScale(display))
        SetOption('menu_scale', Nearest(display))
    elseif Options().menu_scale == nil then
        SetOption('menu_scale', 1)
    end
end

--- The layout scale the game starts with: what Lua multiplies its sizes by, 1 where the engine enlarges them.
function StartupScale()
    Seed()
    inMenu = not (rawget(_G, 'SessionIsActive') and SessionIsActive())
    local scale
    scale, textFactor = ScreenScale(GameScale())
    return EngineSize(scale) and 1 or scale
end

local layoutFields = { 'Left', 'Top', 'Right', 'Bottom', 'Width', 'Height' }

-- Marks one lazy var dirty when it is computed, so it is worked out again with the new scale. Slot 4 is the compute
-- function in FAF's lazyvar.lua.
local function Recompute(var)
    if type(var) == 'table' then
        local compute = rawget(var, 4)
        if compute then
            var:SetFunction(compute)
        end
    end
end

local function Refresh(control)
    -- A grid's items first (the hook of grid.lua): the grid's own size, worked out next, says how many of them show.
    local items = rawget(control, '_itemSize')
    if items then
        control:ScaleItems()
    end
    for _, field in layoutFields do
        Recompute(rawget(control, field))
    end
    local font = rawget(control, '_font')
    if type(font) == 'table' then
        Recompute(rawget(font, '_pointsize'))
    end
    -- ApplyFunction calls the function with the control itself, then with each of its children.
    control:ApplyFunction(function(child)
        if child ~= control then
            Refresh(child)
        end
    end)
    if items and not control:IsHidden() then
        control:EndBatch() -- a hidden grid lays its items out when it is shown
    end
end

-- FAF's panels that slide out of the window when collapsed, with the control whose shown state says where it is and
-- the function that collapses it. A layout pass anchors each one in the window again, also a collapsed one: an
-- observer's economy panel in a replay (collapsed by gamemain.lua at the start) came back empty after a UI Scale
-- change, and after FAF's layout key.
local collapsiblePanels = {
    { file = '/lua/ui/game/economy.lua', group = 'GUI', panel = 'bg', collapse = 'ToggleEconPanel' },
    { file = '/lua/ui/game/score.lua', group = 'controls', panel = 'bg', collapse = 'ToggleScoreControl' },
    { file = '/lua/ui/game/multifunction.lua', group = 'controls', panel = 'bg', collapse = 'ToggleMFDPanel' },
    { file = '/lua/ui/game/objectives2.lua', group = 'controls', panel = 'bg', collapse = 'ToggleObjectives' },
    { file = '/lua/ui/game/controlgroups.lua', group = 'controls', panel = 'container', collapse = 'ToggleControlGroups' },
    { file = '/lua/ui/game/avatars.lua', group = 'controls', panel = 'avatarGroup', collapse = 'ToggleAvatars' },
}

--- The collapsible panels whose collapse arrow is checked, with their modules.
local function CollapsedPanels()
    local collapsed = {}
    for _, entry in collapsiblePanels do
        -- only a module the game interface has loaded: importing these in the menus' Lua state would build parts of
        -- a game's interface there
        local modules = rawget(_G, '__modules')
        local module = modules and modules[entry.file]
        local group = module and rawget(module, entry.group)
        local arrow = group and rawget(group, 'collapseArrow')
        if arrow and not IsDestroyed(arrow) and arrow:IsChecked() then
            table.insert(collapsed, { entry = entry, module = module, group = group })
        end
    end
    return collapsed
end

--- Collapses again each panel of `collapsed` that the layout pass left shown in the window.
local function CollapseAgain(collapsed)
    for _, item in collapsed do
        local panel = rawget(item.group, item.entry.panel)
        local collapse = rawget(item.module, item.entry.collapse)
        if panel and not IsDestroyed(panel) and not panel:IsHidden() and collapse then
            collapse(false)
        end
    end
end

--- Fades the unit view's ability frame with the unit view again. A layout pass makes that frame anew (SetBG in FAF's
--- unitview_*.lua layouts) at full opacity, while the unit view stays faded out when nothing is selected or under the
--- cursor, and its frame handler fades only when the opacity changes: an observer saw an empty frame at the bottom of
--- the window after a UI Scale change.
local function FadeUnitViewAgain()
    local modules = rawget(_G, '__modules')
    local module = modules and modules['/lua/ui/game/unitview.lua']
    local controls = module and rawget(module, 'controls')
    local bg = controls and rawget(controls, 'bg')
    if bg and not IsDestroyed(bg) and bg:GetAlpha() < 1 then
        bg:SetAlpha(bg:GetAlpha(), true)
    end
end

--- Runs `work` (a layout pass) so that the panels that were collapsed stay collapsed and a faded unit view stays
--- faded. FAF's layout key (SetCurrentLayout, hooked in /scfa/lua/ui/uiutil.lua) runs its pass through this too.
function KeepHud(work)
    local collapsed = CollapsedPanels()
    work()
    CollapseAgain(collapsed)
    FadeUnitViewAgain()
end

-- FAF's orders panel hides itself in the five frames after a layout pass (orders.lua, CreateControls): units selected
-- by then left it hidden.
local ORDERS_HIDE = 5

-- The units that lost the selection to a layout pass, until they have it again, and how many passes there were.
local kept = false
local passes = 0

--- Runs `work` (a layout pass, a resize) with the selection cleared, as FAF's layout key does, and selects the same
--- units again some frames later. The construction panel rebuilds for a selection change seen on a later frame (clearing
--- and selecting again in one frame is no change to it), so it is laid out anew for the window's size and scale.
--- Panels that were collapsed stay collapsed, and a faded unit view stays faded.
function KeepSelection(work)
    local selected = GetSelectedUnits()
    if selected and table.getn(selected) > 0 then
        kept = selected
        SelectUnits(nil)
    end
    KeepHud(work)
    passes = passes + 1
    if not kept then
        return
    end
    local pass = passes
    ForkThread(function()
        WaitFrames(ORDERS_HIDE + 1)
        if pass ~= passes then
            return -- a resize that changes the scale runs a second pass, which selects them
        end
        local units = kept
        kept = false -- before the units are asked, so a match that ended meanwhile leaves none behind
        local alive = {}
        for _, unit in units do
            if not IsDestroyed(unit) and not unit:IsDead() then
                table.insert(alive, unit)
            end
        end
        local now = GetSelectedUnits()
        if table.getn(alive) > 0 and not (now and table.getn(now) > 0) then
            SelectUnits(alive)
        end
    end)
end

-- A game's interface is up (not the menus, not the loading screen). Only then is gamemain.lua's layout pass run;
-- importing gamemain.lua in the menus' Lua state would build parts of a game's interface there.
local function GameUiActive()
    return SessionIsActive() and not WorldIsLoading()
end

-- What the main menu shows, as the hook of /lua/ui/menus/main.lua reports it.
local mainMenuVisible = false
local optionsFromMainMenu = false

--- The main menu shows (true after it is built or shown again, false when it hides for another screen).
function SetMainMenuVisible(visible)
    mainMenuVisible = visible
end

--- The options screen was opened from the main menu (until the menu shows again).
function SetOptionsFromMainMenu(fromMenu)
    optionsFromMainMenu = fromMenu
end

-- The main menu works out some sizes once (menus/main.lua: its height from the first button, its column's top where
-- the slide-in stopped), so after a scale change it is built again, as a fresh start at that scale builds it. Only
-- when it, or the options opened from it, is what shows: behind a lobby or the replays a rebuild would close them.
local function RebuildMainMenu()
    -- FAF's options dialog, left open by its Apply button, closes first: built again under it, its next opening would
    -- find the tab of a dialog that is gone (its hook, /scfa/lua/ui/dialogs/options.lua; issue #729).
    local opened, Dialog = pcall(import, '/lua/ui/dialogs/options.lua')
    if opened and Dialog.ScfaWhenClosed and Dialog.ScfaWhenClosed(RebuildMainMenu) then
        return true
    end
    -- Over the launcher's battle (loading or running under it) the launcher updates in place without killing the battle.
    local Battle = import('/scfa/modules/lua/ui/launcher/battle.lua')
    if Battle.Loading() then
        return true
    end
    if SessionIsActive() then
        return Battle.RebuildLauncher()
    end
    if not (mainMenuVisible or optionsFromMainMenu) then
        return false
    end
    local start = rawget(_G, 'EngineStartFrontEndUI')
    if not start then
        return false
    end
    LOG('UI scale: building the main menu again')
    optionsFromMainMenu = false
    start()
    return true
end

--- Added in our engine implementation (issue #729): the menus or the launcher's battle show, not a match.
function InMenu()
    return inMenu
end

--- Added in our engine implementation (issue #729): the menus are built again for a new language, as after a scale
--- change: FAF's main menu or the options opened from it, or the launcher over its battle.
function RebuildMenus()
    -- While the battle loads, the launcher is built over it once it has loaded, and takes the new language up then.
    if import('/scfa/modules/lua/ui/launcher/battle.lua').Loading() then
        return true
    end
    return RebuildMainMenu()
end

--- Added in our engine implementation (issue #729): whether RebuildMenus can build what shows again, now or once the
--- launcher's screen over it closes. Not in a match, nor on a screen over FAF's main menu (a lobby, the replays).
function CanRebuildMenus()
    local Battle = import('/scfa/modules/lua/ui/launcher/battle.lua')
    if Battle.Loading() then
        return true
    end
    if SessionIsActive() then
        return Battle.InBattle()
    end
    return mainMenuVisible or optionsFromMainMenu
end

-- Set the factors before building a new screen. Refreshing or rebuilding the
-- previous screen here would re-enter the launcher while starting a match.
local function SetFactors(gameScale)
    local scale, factor = ScreenScale(gameScale)
    local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
    -- The launcher can already be at this scale while the gesture layer still uses the previous match's.
    if onTouch and not inMenu and not inScore and rawget(_G, 'Touch_SetHud') then
        Touch_SetHud(scale)
    end
    local before = (EngineSize() or 1) * LayoutHelpers.GetPixelScaleFactor()
    if math.abs(before - scale) < 0.0001 and textFactor == factor and
        not Switched(LayoutHelpers.GetPixelScaleFactor()) then
        return false
    end
    textFactor = factor
    LOG('UI scale: ' .. (inMenu and 'menu' or 'game') .. ' layout=' .. scale .. ' text=' .. scale * factor)
    if EngineSize(scale) then
        scale = 1 -- the engine enlarges every size, also those that a mod writes into a control itself
    end
    LayoutHelpers.SetPixelScaleFactor(scale)
    -- vector shapes (Bitmap:SetShapes) read the scale in the engine, so they follow without being set again
    if rawget(_G, 'ScfaUi_ShapeScale') then
        ScfaUi_ShapeScale(scale)
    end
    -- the panel frames and their glass are sized by the scale: they are looked at in the next frame
    if rawget(_G, 'ScfaUi_QuietFrames') then
        ScfaUi_QuietFrames(true)
    end
    -- A display scale can arrive while the game starts, before the UI layer exists (a Retina display reports 2.0
    -- then): GetNumRootFrames raises until it does. The interface built later reads the layout factor set above,
    -- and effecthelpers.lua, which needs a root frame to load, reads the profile's ui_scale when it first does.
    if not pcall(GetNumRootFrames) then
        return
    end
    local EffectHelpers = import('/lua/maui/effecthelpers.lua')
    if rawget(EffectHelpers, 'SetPixelScaleFactor') then
        EffectHelpers.SetPixelScaleFactor(scale)
    end
    if inScore then
        import('/lua/ui/dialogs/hotstats.lua').SetPixelScaleFactor(scale)
    end
    return true
end

function BeginScreen(menu)
    inMenu = menu
    inScore = false
    SetFactors(GameScale())
end

--- The match is over and its score screen comes.
function BeginScore()
    inScore = true
    SetFactors(GameScale())
end

--- The options window that is open stays on the screen (gamemenu.lua).
local function RefitOptions()
    -- only once it was loaded, as for the collapsible panels: none is open before
    local modules = rawget(_G, '__modules')
    local menu = modules and modules['/scfa/modules/lua/ui/game/gamemenu.lua']
    if menu then
        menu.RefitOptions()
    end
end

function Apply(scale)
    if not SetFactors(scale) then
        return false
    end
    for head = 1, GetNumRootFrames() do
        Refresh(GetFrame(head - 1))
    end

    if not inMenu and GameUiActive() then
        local UIUtil = import('/lua/ui/uiutil.lua')
        local gameMain = import('/lua/ui/game/gamemain.lua')
        KeepSelection(function()
            gameMain.SetLayout(UIUtil.currentLayout)
        end)
        RefitOptions()
    elseif not RebuildMainMenu() then
        RefitOptions() -- over a lobby, say, which stays as it is
    end
    return true
end

-- The options dialog saves both choices after their callbacks. Rebuild once,
-- using the launcher's return path if a background battle owns the screen.
local menuPending = false
function OnMenuChosen(key, value, startup)
    if startup then
        return
    end
    CountInOwnPixels()
    if not inMenu or menuPending then
        return
    end
    menuPending = true
    ForkThread(function()
        WaitSeconds(0)
        menuPending = false
        if inMenu then
            -- Apply in place over a loading or running background battle so changing menu scale does not tear it down.
            Apply(GameScale())
        end
    end)
end

--- Runs `compute` with the interface at `scale`.
local function At(scale, compute)
    local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
    local before = LayoutHelpers.GetPixelScaleFactor()
    LayoutHelpers.SetPixelScaleFactor(scale)
    local ok, value = pcall(compute)
    LayoutHelpers.SetPixelScaleFactor(before)
    if not ok then
        error(value, 0)
    end
    return value
end

-- Every computed value of `control` and what is in it stays worked out at `scale`, whatever the interface has.
local function KeepAt(control, scale)
    local function Keep(var)
        local compute = type(var) == 'table' and rawget(var, 4)
        if compute and compute ~= rawget(var, 'KeptCompute') then
            local kept = function() return At(scale, compute) end
            var:SetFunction(kept)
            rawset(var, 'KeptCompute', kept)
        end
    end
    control.KeptScale = scale
    for _, field in layoutFields do
        Keep(rawget(control, field))
    end
    local font = rawget(control, '_font')
    if type(font) == 'table' then
        Keep(rawget(font, '_pointsize'))
    end
    control:ApplyFunction(function(child)
        if child ~= control then
            KeepAt(child, scale)
        end
    end)
end

--- One of FAF's own dialogs, `width` x `height` units with one layout for every window: `build` makes it and returns its
--- control. In a window with fewer units (a phone's 880 x 410) it gets the smaller scale that fits and keeps it, as the
--- buttons at its edges were out of reach there.
function Fitted(width, height, build)
    local windowWidth, windowHeight = WindowSize()
    local scale = import('/lua/maui/layouthelpers.lua').GetPixelScaleFactor()
    local fit = windowWidth and math.min(windowWidth / width, windowHeight / height) / (EngineSize() or 1) or scale
    if scale <= fit then
        return build()
    end
    local dialog = At(fit, build)
    if dialog then
        KeepAt(dialog, fit)
    end
    return dialog
end

--- Runs `build`, which adds to `control` later: in a fitted dialog the new controls get the dialog's scale.
function AddFitted(control, build)
    local scale = rawget(control, 'KeptScale')
    if not scale then
        return build()
    end
    At(scale, build)
    KeepAt(control, scale)
end

--- The options screen's `set` of `ui_scale`: the player chose `scale`. Runs a frame later, after the options screen
--- has saved its table (which would overwrite a change made now).
function OnChosen(scale)
    ForkThread(function()
        WaitSeconds(0)
        CountInOwnPixels()
        if FollowsDisplay() then
            local display = DisplayScale()
            if display and MatchScale(display) ~= scale then
                SetOption('ui_scale_auto', false)
            end
        end
        Apply(scale)
    end)
end

--- The options screen's `set` of `ui_scale_auto`. Turned on together with a new UI Scale in one apply, following wins:
--- OnChosen's thread (forked first) turns it off for the hand-picked scale, and this one turns it on again.
function OnFollowChosen(follow)
    ForkThread(function()
        WaitSeconds(0)
        if follow then
            SetOption('ui_scale_auto', true)
            local display = DisplayScale()
            if display then
                local scale = MatchScale(display)
                SetOption('ui_scale', scale)
                Apply(scale)
            end
        end
    end)
end

--- The window was resized: the layout scale follows the room the HUD has. Returns whether the scale changed (the
--- interface was then laid out again for it).
function OnWindowResized()
    local changed = Apply(GameScale())
    if not changed then
        RefitOptions()
    end
    return changed
end

--- `ui_EngineUnits` was switched: the same size, by the other of the two.
function OnEngineUnitsChanged()
    Apply(GameScale())
end

-- The places of FAF's windows in the profile (/lua/maui/window.lua) count in pixels too, each under a name of its own.
local function MoveWindows(enlargement)
    for name, place in Prefs.GetCurrentProfile() do
        if type(place) == 'table' and tonumber(place.left) and tonumber(place.top) and tonumber(place.right)
            and tonumber(place.bottom) then
            for _, edge in {'left', 'top', 'right', 'bottom'} do
                place[edge] = math.floor(place[edge] * enlargement + 0.5)
            end
            Prefs.SetToCurrentProfile(name, place)
        end
    end
end

-- The picture as it was told last: its width, its height and how many times as large the window shows it.
local fitted

--- The picture is `width` x `height` now, and the window shows it `enlargement` times as large. Before issue #1113 that
--- enlarged the interface too: a size that the player chose at such a resolution is made so much larger, once, and the
--- windows go where they were. A size that follows the display goes on doing so.
function OnPictureFitted(width, height, enlargement)
    fitted = { width, height, enlargement }
    local seen = Prefs.GetFromCurrentProfile(kOwnPixels)
    if seen == true or not Prefs.GetCurrentProfile() or not EngineSize() then
        return
    end
    local options = Options()
    local saved = type(options.primary_adapter) == 'string' and options.primary_adapter or ''
    local _, _, savedWidth, savedHeight = string.find(saved, '^(%d+),(%d+)')
    local next = true
    -- FAF writes 1024,768,60 into each new profile: the display's own resolution.
    if savedWidth and saved ~= '1024,768,60' and (not seen or seen == saved) then
        if tonumber(savedWidth) ~= width or tonumber(savedHeight) ~= height or enlargement == 1 then
            next = saved -- still to be seen, if the display is another one some day
        elseif enlargement > 1 then
            if not FollowsDisplay() then
                SetOption('ui_scale', Nearest((tonumber(options.ui_scale) or 1) * enlargement))
                SetOption('ui_scale_auto', false)
            end
            local menu, text = tonumber(options.menu_scale), tonumber(options.menu_text_scale) or 0
            if menu then
                SetOption('menu_scale', Nearest(menu * enlargement))
            end
            if text > 0 then
                SetOption('menu_text_scale', Nearest(text * enlargement))
            end
            MoveWindows(enlargement)
        end
    end
    if next == seen then
        return
    end
    Prefs.SetToCurrentProfile(kOwnPixels, next)
    local save = rawget(_G, 'SavePreferences')
    if save then
        save()
    end
    Apply(GameScale())
end

--- Another profile is in use: its sizes were perhaps chosen before issue #1113 too.
function OnProfileUsed()
    if fitted then
        OnPictureFitted(unpack(fitted))
    end
end

--- The display scale changed (the window went to another display, or the system's scale changed).
function OnDisplayScaleChanged(display)
    if not FollowsDisplay() then
        return
    end
    local scale = MatchScale(display)
    SetOption('ui_scale', scale)
    if Apply(scale) or not inMenu then
        return
    end
    -- The menus have a size of their own and were not built again: an open Options page names the match's.
    local launcher = import('/scfa/modules/lua/ui/launcher/launcher.lua').Current()
    local page = launcher and launcher.page == 'options' and launcher.optionsView
    if page then
        if page:Changed() == 0 then
            page:Load()
        end
        page:Refresh()
    end
end
