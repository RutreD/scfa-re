-- The in-game menu in the launcher's look: FAF's own entries and actions (lua/ui/game/tabs.lua's menus and actions,
-- handed in by the tabs hook) as a dialog over the game instead of the tab's drop-down of textured buttons. Options
-- opens one of two windows: the design's glass one (optionsglass.lua), whether the remastered UI look is on or off, or
-- in the Modern look (always in the Android app) the launcher's options page (optionspage.lua). Key bindings opens
-- that page's Key bindings tab alone, in the same glass outside the Modern look. FAF's question dialogs ("Are you sure you'd like to quit?") stay as they are. /fafmenu keeps
-- FAF's own menu.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Look = import('/scfa/modules/lua/ui/launcher/look.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local Anim = import('/scfa/modules/lua/ui/launcher/anim.lua')
local WindowSpot = import('/scfa/modules/lua/ui/game/windowspot.lua')
local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T
local C = Theme.Colors
local Scale = Theme.Scale

local Remaster = import('/scfa/modules/lua/ui/remaster/remaster.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Backdrop = import('/scfa/modules/lua/ui/remaster/backdrop.lua')
local Opening = import('/scfa/modules/lua/ui/remaster/opening.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap

local current = false
local currentOptions = false

-- How each of FAF's actions looks here: the leaving ones in red, Close as a quiet one at the end.
local kDanger = { EndSPGame = true, EndMPGame = true, ExitSPGame = true, ExitMPGame = true }
local kIcons = { ScfaSaveVote = 'download', Save = 'download', Load = 'upload', LoadReplay = 'replays', Options = 'settings', KeyBindings = 'keyboard',
    Customiser = 'bell', ShowObj = 'info', ScfaShareLogs = 'upload', RestartGame = 'refresh', RestartReplay = 'refresh', RehostGame = 'refresh',
    EndSPGame = 'logout', EndMPGame = 'logout', ScfaExitToMenu = 'arrowLeft', ExitSPGame = 'close', ExitMPGame = 'close', Return = 'arrowLeft' }

--- A layer over the whole game, above its HUD and overlays (the unit preview's panel, chat), for one dialog: the
--- launcher's Modal sits 500 above its root, which in a game is under some of FAF's own controls.
local function Layer()
    local frame = GetFrame(0)
    local layer = Group(frame, 'game menu layer')
    LayoutHelpers.FillParent(layer, frame)
    layer.Width:Set(function() return layer.Right() - layer.Left() end)
    layer.Height:Set(function() return layer.Bottom() - layer.Top() end)
    local depth = math.max(frame.Depth() + 5000, frame:GetTopmostDepth() + 100)
    layer.Depth:Set(depth)
    layer:DisableHitTest()
    return layer
end

--- The interface's skin in this game, a faction's key.
local function CurrentSkin()
    return Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
end

--- The menu on screen (tests), or false.
function Current()
    return current
end

--- A button's height and the gap under it, in units, for `count` rows: 38 and 8, closer and then smaller when the
--- screen is too short for them all (a phone's 1080 lines hold 540 units at UI Scale 2), down to 30 and 4.
local function Rows(count)
    local _, height = Widgets.FrameUnits()
    local pitch = math.floor((height - 116) / count) -- the title and the panel's padding take 96, the screen's edges 20
    local gap = pitch >= 46 and 8 or 4
    return math.max(30, math.min(38, pitch - gap)), gap
end

--- Opens the menu with FAF's `entries` ({action, label, disableOnGameOver}, ...), running `actions[action]` on a
--- click; a second call closes it. onClose runs when it goes (the tab's button unchecks).
-- The remastered menu (Options > Interface > Remastered UI look): the same entries on glass buttons in a light glass
-- window, drawn from the design (remaster/frame.lua). Sizes in units: the design's pixels * 0.8.
local kGlass = { width = 332.8, top = 51.2, pitch = 54.4, button = 46.4, bottom = 67.2, side = 20 }
-- The design gives the title, the buttons' labels and Close Menu the game's own title face.
local kTitleFont = 'Zeroes Three'
local kTitleRise = 0.92 -- from its baseline to its top, in font sizes

-- Screen pixels per design pixel.
local function Px()
    return 0.8 * LayoutHelpers.GetPixelScaleFactor()
end

local function GlassButton(parent, label, danger, onClick)
    local skin = UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef'
    local base = danger and 'hbtn_red' or 'hbtn'
    local button = Group(parent)
    LayoutHelpers.SetDimensions(button, kGlass.width - 2 * kGlass.side, kGlass.button)
    button.Depth:Set(function() return parent.Depth() + 5 end)
    local frame = Frame.Attach(button, base, skin, 0)
    local text = UIUtil.CreateText(button, label, 16, kTitleFont)
    text:SetColor(danger and 'ffffb0a6' or 'fff6f07c')
    text:DisableHitTest()
    LayoutHelpers.AtHorizontalCenterIn(text, button)
    -- the label's baseline 36 design pixels down the 58 high button (metal.js hbtn)
    text.Top:Set(function() return button.Top() + math.floor((36 - 20 * kTitleRise) * Px()) end)
    text.Depth:Set(function() return button.Depth() + 3 end)
    button.enabled = true
    button.SetEnabled = function(self, on)
        self.enabled = on
        self:SetAlpha(on and 1 or 0.42, true)
    end
    button.HandleEvent = function(self, event)
        if not self.enabled then
            return true
        end
        if event.Type == 'MouseEnter' then
            if frame then frame:Set(base .. '_over') end
        elseif event.Type == 'MouseExit' then
            if frame then frame:Set(base) end
        elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
            PlaySound(Sound({ Cue = 'UI_Menu_MouseDown', Bank = 'Interface' }))
            onClick()
            return true
        end
        return false
    end
    return button
end

local function OpenRemastered(entries, actions, onClose, gameOver)
    local root = Layer()
    Anim.Attach(root)
    local listed = {}
    local close = nil
    for _, entry in entries do
        if entry.action == 'Return' then
            close = entry
        else
            table.insert(listed, entry)
        end
    end
    local count = table.getn(listed)
    local height = kGlass.top + (count - 1) * kGlass.pitch + kGlass.button + kGlass.bottom
    local cover = Widgets.Modal(root, kGlass.width, height, { bare = true, dim = '80020507',
        place = function(panel, rise)
            -- the design's window sits 3 design pixels below the middle (168 to 918 on 1080)
            panel.Left:Set(function() return root.Left() + math.floor((root.Width() - panel.Width()) / 2) end)
            panel.Top:Set(function()
                return root.Top() + math.floor((root.Height() - panel.Height()) / 2 + 3 * Px()) + rise
            end)
        end })
    local panel = cover.panel
    local menu = { cover = cover, buttons = {} }
    current = menu
    local skin = UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef'
    Frame.Attach(panel, 'menuwin', skin, 0)
    if rawget(_G, 'ScfaUi_Svg') then
        local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
        Glass.Canvas(panel, Frame.Faction(skin)).Open(panel.Width() / Glass.Px(), panel.Height() / Glass.Px())
    end

    local title = UIUtil.CreateText(panel, LOC('<LOC _Game_Menu>Game Menu'), 20, kTitleFont)
    title:SetColor('fff4fbfc')
    title:DisableHitTest()
    LayoutHelpers.AtHorizontalCenterIn(title, panel)
    title.Top:Set(function() return panel.Top() + math.floor((44 - 25 * kTitleRise) * Px()) end)
    title.Depth:Set(function() return panel.Depth() + 5 end)
    Opening.Unfold(title, 0.1)
    -- The lines beside the title (holoTitle), one vector picture 330 design pixels wide.
    if rawget(_G, 'ScfaUi_Svg') then
        local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
        local px = Px()
        local w, h = math.floor(338 * px), math.floor(18 * px)
        local tw = title.Width() / px / 2 + 22
        local path = Vector.Paint(Frame.Faction(skin), w, h, px,
            Vector.Parts.HoloTitle(Vector.Palette(Frame.Faction(skin)), 169, 9, 330, tw))
        if path then
            local lines = Bitmap(panel, path)
            lines:DisableHitTest()
            lines.Width:Set(w)
            lines.Height:Set(h)
            lines.Left:Set(function() return panel.Left() + math.floor((panel.Width() - w) / 2) end)
            lines.Top:Set(function() return panel.Top() + math.floor((44 - 25 * 0.34 - 9) * px) end)
            lines.Depth:Set(function() return panel.Depth() + 4 end)
            Opening.Unfold(lines, 0.1)
        end
    end

    local function Run(action)
        menu:Close()
        local run = actions[action]
        if run then
            local ok, why = pcall(run)
            if not ok then
                WARN('GAME MENU: ' .. tostring(action) .. ': ' .. tostring(why))
            end
        end
    end
    for i, entry in listed do
        local action = entry.action
        local button = GlassButton(panel, LOC(entry.label), kDanger[action], function() Run(action) end)
        button.action = action
        button.onClick = function() Run(action) end -- what a click runs (tests press it)
        LayoutHelpers.AtHorizontalCenterIn(button, panel)
        LayoutHelpers.AtTopIn(button, panel, kGlass.top + (i - 1) * kGlass.pitch)
        Opening.Unfold(button, 0.2 + 0.04 * (i - 1))
        button:SetEnabled(not (gameOver and entry.disableOnGameOver))
        table.insert(menu.buttons, button)
    end
    if close then
        local text = UIUtil.CreateText(panel, LOC(close.label), 12.8, kTitleFont)
        text:SetColor('ffcfe6ea')
        LayoutHelpers.AtHorizontalCenterIn(text, panel)
        -- its baseline 41 design pixels above the window's bottom
        text.Top:Set(function() return panel.Bottom() - math.floor((41 + 16 * kTitleRise) * Px()) end)
        text.Depth:Set(function() return panel.Depth() + 5 end)
        Opening.Unfold(text, 0.2 + 0.04 * table.getn(listed))
        text.action = 'Return'
        text.HandleEvent = function(self, event)
            if event.Type == 'MouseEnter' then
                self:SetColor('ffffffff')
            elseif event.Type == 'MouseExit' then
                self:SetColor('ffcfe6ea')
            elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
                Run('Return')
                return true
            end
            return false
        end
        table.insert(menu.buttons, text)
    end

    local closed = false
    function menu:Close()
        if current == menu then
            current = false
        end
        if closed then
            return
        end
        closed = true
        -- it fades out as drawn and takes no more clicks; gone once the fade ends
        Anim.Leave(root)
        if onClose then
            pcall(onClose)
        end
    end

    cover.Close = function() menu:Close() end
    LOG('GAME MENU: open (updated visuals), ' .. table.getn(entries) .. ' entries')
    return menu
end

function Open(entries, actions, onClose, gameOver)
    if current then
        current:Close()
        return false
    end
    Theme.UseGameSkin()
    if Remaster.Enabled() and Look.Metal() and Frame.Has('menuwin', UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName()) then
        return OpenRemastered(entries, actions, onClose, gameOver)
    end
    local root = Layer()
    Anim.Attach(root)
    local count = table.getn(entries)
    -- Two columns in a low window: as one, the rows FAF's menu has are too many for a finger's height.
    local columns = Theme.Low() and 2 or 1
    local width = columns == 1 and 344 or 300
    local perColumn = math.ceil(count / columns)
    local row, gap = Rows(perColumn)
    local cover = Widgets.Modal(root, 44 + columns * (width + 12), 96 + perColumn * (row + gap))
    local panel = cover.panel
    local menu = { cover = cover, buttons = {} }
    current = menu
    local title = Theme.Title(panel, T('Game menu'), 18, C.text)
    LayoutHelpers.AtLeftTopIn(title, panel, 28, 24)
    local before = nil
    for i, entry in entries do
        local action = entry.action
        local kind = kDanger[action] and 'danger' or (action == 'Return' and 'ghost' or 'secondary')
        local button = Theme.Button(panel, LOC(entry.label), function()
            menu:Close()
            local run = actions[action]
            if run then
                local ok, why = pcall(run)
                if not ok then
                    WARN('GAME MENU: ' .. tostring(action) .. ': ' .. tostring(why))
                end
            end
        end, kind, { width = width, height = row, icon = kIcons[action] })
        button.action = action
        LayoutHelpers.AtLeftIn(button, panel, 28 + math.floor((i - 1) / perColumn) * (width + 12))
        local above = math.mod(i - 1, perColumn) > 0 and before
        button.Top:Set(function() return above and (above.Bottom() + Scale(gap)) or (title.Bottom() + Scale(22)) end)
        button:SetEnabled(not (gameOver and entry.disableOnGameOver))
        table.insert(menu.buttons, button)
        before = button
    end

    local closed = false
    function menu:Close()
        if current == menu then
            current = false
        end
        if closed then
            return
        end
        closed = true
        Anim.Leave(root)
        if onClose then
            pcall(onClose)
        end
    end

    cover.Close = function() menu:Close() end
    LOG('GAME MENU: open, ' .. count .. ' entries')
    return menu
end

-- The options dialog's smallest size in units, and the preference that keeps where the player left it.
local kOptionsMinWidth, kOptionsMinHeight = 940, 460
local kOptionsPlace = 'scfa_options_window'

--- Where the options dialog opens, in units: the place saved last time, kept on the screen, or a large one in the
--- middle.
local function OptionsPlace()
    local width, height = Widgets.FrameUnits()
    local saved = GetPreference(kOptionsPlace)
    local w, h, left, top
    if type(saved) == 'table' and type(saved.width) == 'number' and type(saved.height) == 'number' and
        type(saved.left) == 'number' and type(saved.top) == 'number' then
        w, h, left, top = saved.width, saved.height, saved.left, saved.top
    else
        w, h = math.min(1400, width - 80), math.min(860, height - 60)
    end
    w = math.max(math.min(kOptionsMinWidth, width), math.min(w, width))
    h = math.max(math.min(kOptionsMinHeight, height), math.min(h, height))
    left = math.max(0, math.min(left or math.floor((width - w) / 2), width - w))
    top = math.max(0, math.min(top or math.floor((height - h) / 2), height - h))
    return w, h, left, top
end

-- The design's compact options window (optionsglass.lua), over the world as it is (a change of the light shows) and
-- still clickable around it; moved by its title band, resized by its edges, its place kept. Nil when it can't open.
local function OpenGlass(opts)
    local Glass = import('/scfa/modules/lua/ui/game/optionsglass.lua')
    local root = Layer()
    Anim.Attach(root)
    local w, h, left, top = Glass.Place()
    local spot = WindowSpot.New(w, h, left, top)
    local cover = Widgets.Modal(root, w, h, {
        see = true,
        bare = true,
        place = function(panel, rise)
            panel.Left:Set(root.Left() + spot.left)
            panel.Top:Set(root.Top() + spot.top + rise)
        end,
    })
    local panel = cover.panel
    Backdrop.Own(panel)
    local dialog = { cover = cover, opts = opts }
    currentOptions = dialog
    function dialog:Close(applied)
        if self.closed then
            return
        end
        self.closed = true
        if currentOptions == dialog then
            currentOptions = false
        end
        if not applied and self.view and self.view.Revert then
            pcall(self.view.Revert, self.view) -- live previews (volumes) go back
        end
        Anim.Leave(root)
        if self.opts.onClose then
            pcall(self.opts.onClose)
        end
    end
    cover.Close = function() dialog:Close() end
    local built, why = pcall(Glass.Build, panel, dialog)
    if not built then
        WARN('GAME MENU: the compact options failed: ' .. tostring(why))
        root:Destroy()
        currentOptions = false
        return nil
    end
    local minWidth, minHeight = Glass.MinUnits()
    local catcher = Widgets.Movable(panel, {
        header = function() return panel.Top() + math.floor(64 * 0.8 * LayoutHelpers.GetPixelScaleFactor()) end,
        minWidth = minWidth,
        minHeight = minHeight,
        onPlace = function(newLeft, newTop, newWidth, newHeight)
            WindowSpot.Move(spot, root, newLeft, newTop, newWidth, newHeight)
            dialog.Fit()
        end,
        onDone = function()
            Glass.Save(WindowSpot.Units(spot))
        end,
    })
    dialog.Refit = function()
        WindowSpot.Fit(spot, root, panel)
        dialog.Fit()
    end
    -- The bare panel takes no clicks of its own: the edges and the title band go to the mover, under the window's
    -- controls.
    catcher.Depth:Set(function() return panel.Depth() + 1 end)
    if opts.modal then
        UIUtil.MakeInputModal(root, nil, function() dialog:Close() end)
    end
    LOG('GAME MENU: options open (compact)')
    return dialog
end

--- Whether the game's Options and Key bindings open ours (OpenOptions) rather than the game's own dialogs: always on a
--- phone and with the remastered UI look on; with it off, wherever the game menu is ours (Launcher-style menus: Auto is
--- on except in a game FAF's client started, issue #712).
function OwnOptions()
    if HasCommandLineArg('/fafmenu') then
        return false
    end
    return Theme.Platform() == 'android' or Remaster.Enabled() or
        import('/scfa/modules/lua/ui/fafstart.lua').On('scfa_launcher_menus')
end

--- The game's options: the glass window, or in the Modern look the launcher's options page. `tab` 'keys' opens the
--- page's Key bindings: alone in the glass, or as the page's tab in the Modern look. The game stays
--- undimmed and clickable around it, so a graphics change shows behind it; it moves by its header and resizes by its
--- edges. In a low window it takes the screen and stays there.
function OpenOptions(tab, opts)
    if type(opts) == 'function' then
        opts = { onClose = opts }
    else
        opts = opts or {}
    end
    if currentOptions then
        currentOptions:Close()
    end
    if SessionIsActive() then
        Theme.UseGameSkin()
    end
    -- A low desktop window has it too, as long as its smallest size fits: the launcher's page is the Modern look's.
    if tab ~= 'keys' and Look.Metal() and rawget(_G, 'ScfaUi_Svg') and
        import('/scfa/modules/lua/ui/game/optionsglass.lua').Fits() then
        local dialog = OpenGlass(opts)
        if dialog then
            return dialog
        end
    end
    local root = Layer()
    Anim.Attach(root)
    local frameWidth, frameHeight = Widgets.FrameUnits()
    local low = Theme.Low() and not (Look.Metal() and frameWidth >= kOptionsMinWidth and frameHeight >= kOptionsMinHeight)
    local w, h, left, top = OptionsPlace()
    local spot = WindowSpot.New(w, h, left, top)
    -- The design's notched glass window with its title, when the engine can draw it and the look is Metal.
    local skin = CurrentSkin()
    local glass = not low and Look.Metal() and Frame.Has('holo', skin)
    local cover = low and Widgets.Modal(root, w, h) or Widgets.Modal(root, w, h, {
        see = true,
        bare = glass,
        place = function(panel, rise)
            panel.Left:Set(root.Left() + spot.left)
            panel.Top:Set(root.Top() + spot.top + rise)
        end,
    })
    local panel = cover.panel
    local dialog = { cover = cover, opts = opts }
    currentOptions = dialog
    local top = low and 10 or 24
    if glass then
        Frame.Attach(panel, 'holo', skin, 0)
        Backdrop.Own(panel)
        local title = UIUtil.CreateText(panel, tab == 'keys' and T('Key bindings') or LOC('<LOC _Options>Options'), 22,
            UIUtil.titleFont)
        title:SetColor('fff4fbfc')
        title:DisableHitTest()
        LayoutHelpers.AtHorizontalCenterIn(title, panel)
        LayoutHelpers.AtTopIn(title, panel, 20)
        title.Depth:Set(function() return panel.Depth() + 30 end)
        top = 58
    end
    local page = Group(panel, 'game options')
    LayoutHelpers.AtLeftTopIn(page, panel, low and 20 or 28, top)
    page.Right:Set(function() return panel.Right() - Scale(low and 20 or 28) end)
    page.Bottom:Set(function() return panel.Bottom() - Scale(low and 12 or 20) end)
    page.Width:Set(function() return page.Right() - page.Left() end)
    page.Height:Set(function() return page.Bottom() - page.Top() end)
    -- What the options page asks of the launcher: its root, and a screen for FAF's profile dialog.
    local host = {
        root = root,
        ownTitle = glass,
        only = Look.Metal() and tab == 'keys' and tab or nil,
        noProfile = opts.noProfile == true,
    }
    function host:OpenScreen(name, build)
        local screen = Group(root, 'game options ' .. name)
        LayoutHelpers.FillParent(screen, root)
        screen.Depth:Set(function() return cover.Depth() + 50 end)
        build(screen, function() screen:Destroy() end)
    end
    local OptionsPage = import('/scfa/modules/lua/ui/launcher/optionspage.lua')
    local built, why = pcall(OptionsPage.Build, host, page)
    if not built then
        WARN('GAME MENU: the options page failed: ' .. tostring(why))
        root:Destroy()
        currentOptions = false
        return false -- the caller opens the game's own dialog (tabs.lua)
    end
    local view = host.optionsView
    dialog.view = view
    local close = Theme.Button(panel, '', function() dialog:Close() end, 'ghost', { icon = 'close', width = 40 })
    LayoutHelpers.AtRightTopIn(close, panel, 12, low and 8 or 12)
    close.Depth:Set(function() return page.Depth() + 20 end)
    if tab and view and view.tabs then
        view.tab = tab
        view.top = 1
    end
    if view and view.Refresh then
        view:Refresh()
    end
    -- Moved by the band above the search field (the title and the tabs), resized by any edge or corner; the place is
    -- saved when the mouse is let go.
    if not low then
        Widgets.Movable(panel, {
            header = function()
                return view and view.search and view.search.Top() or (panel.Top() + Scale(80))
            end,
            minWidth = kOptionsMinWidth,
            minHeight = kOptionsMinHeight,
            onPlace = function(newLeft, newTop, newWidth, newHeight)
                local resized = newWidth ~= spot.width or newHeight ~= spot.height
                WindowSpot.Move(spot, root, newLeft, newTop, newWidth, newHeight)
                if resized and view and view.Refresh then
                    pcall(view.Refresh, view)
                end
            end,
            onDone = function()
                local keptLeft, keptTop, keptWidth, keptHeight = WindowSpot.Units(spot)
                SetPreference(kOptionsPlace, { left = keptLeft, top = keptTop, width = keptWidth, height = keptHeight })
                SavePreferences()
            end,
        })
    end
    dialog.Refit = function()
        if low then
            Widgets.FitModal(panel, w, h)
        else
            WindowSpot.Fit(spot, root, panel)
        end
        if view and view.Refresh then
            pcall(view.Refresh, view)
        end
    end
    -- The page repaints as the launcher's pages do (a few times a second).
    local since = 0
    cover:SetNeedsFrameUpdate(true)
    cover.OnFrame = function(self, delta)
        since = since + delta
        if since > 0.25 and view and view.Refresh and not dialog.closed then
            since = 0
            pcall(view.Refresh, view)
        end
    end

    function dialog:Close()
        if currentOptions == dialog then
            currentOptions = false
        end
        if self.closed then
            return
        end
        self.closed = true
        if view and view.Revert then
            pcall(view.Revert, view) -- live previews (volumes, the glass) go back; what was applied stays
        end
        Anim.Leave(root)
        if self.opts.onClose then
            pcall(self.opts.onClose)
        end
    end

    cover.Close = function() dialog:Close() end
    if opts.modal then
        UIUtil.MakeInputModal(root, nil, function() dialog:Close() end)
    end
    LOG('GAME MENU: options open' .. (tab and (', tab ' .. tab) or ''))
    return dialog
end

--- The options dialog on screen, or false.
function CurrentOptions()
    return currentOptions
end

--- The interface has another scale, or the game's window another size (uiscale.lua): the options on screen stay on it.
function RefitOptions()
    local options = CurrentOptions()
    if options and options.Refit and not options.closed and not IsDestroyed(options.cover) then
        options.Refit()
    end
end

--- Opens the options on screen again, in another look, the way they were opened: over the Profile Manager still
--- modal, and the manager waits for the new window to close.
function ReopenOptions(tab)
    local options = CurrentOptions()
    if not options then
        return false
    end
    local opts = options.opts
    options.opts = {} -- the old window's Close tells nobody
    return OpenOptions(tab, opts)
end
