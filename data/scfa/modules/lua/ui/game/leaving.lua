-- Added in our engine implementation: what the player sees while a game they left takes long to stop, because its
-- simulation is in a long beat or a script of a mod never comes back (WldSessionControl.cpp, StopSimStep). The engine
-- calls Update once a frame from the first second on, and once more when the simulation has stopped.

local screen = false

local kOffer = 10 -- seconds until the panel offers to end the program
local kWidth, kHeight = 760, 230
local kUnits = 0.8 -- the design's pixels are screen pixels at UI scale 1.25

local function T(text)
    return import('/scfa/modules/lua/ui/launcher/lang.lua').T(text)
end

--- The panel's title and the line under it after `seconds`.
function Words(seconds)
    if seconds < kOffer then
        return T('Leaving the game'), T('Its simulation finishes the last step.')
    end
    return T('Leaving the game'),
        T('Its simulation still runs. After two minutes the program ends with an error report.')
end

local function Close()
    LOG('LEAVING: the player closes the program')
    ExitApplication()
end

-- The dark cover that takes every click and key: the game's own dialogs and hotkeys are over.
local function Cover()
    local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
    local frame = GetFrame(0)
    local root = import('/lua/maui/bitmap.lua').Bitmap(frame)
    LayoutHelpers.FillParent(root, frame)
    root.Depth:Set(frame:GetTopmostDepth() + 1)
    root:SetSolidColor('c0020507')
    root.HandleEvent = function() return true end
    root:AcquireKeyboardFocus(true)
    AddInputCapture(root) -- a dialog that still stands must not take the clicks; ends with the cover
    GetCursor():Show()
    return root
end

local function Glass(root)
    local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
    local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
    local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
    local panel = import('/lua/maui/group.lua').Group(root, 'glass leaving panel')
    LayoutHelpers.SetDimensions(panel, kWidth * kUnits, kHeight * kUnits)
    LayoutHelpers.AtCenterIn(panel, GetFrame(0)) -- not in the cover: a bitmap's width is its picture's
    panel.Depth:Set(function() return root.Depth() + 5 end)
    local skin = Frame.Faction('uef')
    Frame.Attach(panel, 'holo', skin, 0)
    local canvas, list = Glass.Canvas(panel, skin), {}
    return {
        title = canvas.Text(list, kWidth / 2, 62, '', 24, 'fff4fbfc', 'title', 'middle'),
        words = canvas.Text(list, kWidth / 2, 108, '', 18, Glass.Argb(canvas.T.soft), false, 'middle'),
        Offer = function()
            canvas.Button(list, kWidth / 2 - 140, 146, 280, 50, T('Close the program'), 20, Close)
        end,
    }
end

local function Plain(root)
    local UIUtil = import('/lua/ui/uiutil.lua')
    local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
    local title = UIUtil.CreateText(root, '', 24, UIUtil.titleFont)
    LayoutHelpers.AtCenterIn(title, GetFrame(0), -40)
    local words = UIUtil.CreateText(root, '', 16, UIUtil.bodyFont)
    LayoutHelpers.AtCenterIn(words, GetFrame(0))
    return {
        title = title,
        words = words,
        Offer = function()
            local button = UIUtil.CreateButtonStd(root, '/scx_menu/small-btn/small', T('Close the program'), 16, 2)
            LayoutHelpers.AtCenterIn(button, GetFrame(0), 60)
            button.OnClick = Close
        end,
    }
end

local function Build()
    local root = Cover()
    local made = false
    if rawget(_G, 'ScfaUi_Svg') ~= nil then
        local ok, glass = pcall(Glass, root)
        if ok then
            made = glass
        else
            WARN('LEAVING: ' .. tostring(glass))
            root:AbandonKeyboardFocus()
            root:Destroy()
            root = Cover()
        end
    end
    made = made or Plain(root)
    made.root = root
    return made
end

--- `seconds` is how long the simulation has taken to stop so far; below 0 it has, and the panel goes.
function Update(seconds)
    if seconds < 0 then
        if screen and not IsDestroyed(screen.root) then
            screen.root:AbandonKeyboardFocus()
            screen.root:Destroy()
        end
        screen = false
        return
    end
    if not screen or IsDestroyed(screen.root) then
        screen = Build()
        LOG('LEAVING: the simulation takes long to stop, the panel shows')
    end
    local title, words = Words(seconds)
    if screen.said ~= words then
        screen.said = words
        screen.title:SetText(title)
        screen.words:SetText(words)
    end
    if seconds >= kOffer and not screen.offered then
        screen.offered = true
        screen.Offer()
    end
end
