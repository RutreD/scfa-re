-- Remastered UI look (Options > Interface): FAF's save and load dialogs as the design draws them (windows.js saveWin()):
-- the saved games with their owner and time, sorted by a click on a heading, the name to write or load, Delete, Cancel
-- and Save or Load. The list is savelist.lua's; what a choice does stays FAF's (/lua/ui/dialogs/saveload.lua): it gets
-- the same file record. Its dialog for replays (/lua/ui/dialogs/replay.lua) is this window with the files of type
-- 'Replay'.

local Dragger = import('/lua/maui/dragger.lua').Dragger
local Edit = import('/lua/maui/edit.lua').Edit
local FilePicker = import('/lua/ui/controls/filepicker.lua')
local Prefs = import('/lua/user/prefs.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local GlassWin = import('/scfa/modules/lua/ui/game/glasswin.lua')
local SaveList = import('/scfa/modules/lua/ui/savelist.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')

local P = Vector.Parts
local Argb = Glass.Argb

local kWidth, kHeight = 900, 740
local kRows, kRow = 8, 48
local kLeft, kTop = 36, 92
local kListTop = kTop + 34 -- the first row
local current = false

--- The window on screen (tests), or false.
function Current()
    return current
end

--- Takes down a window that failed while it was built, so the original dialog can stand in for it.
function Abandon()
    if current then
        current.Abandon()
        current = false
    end
end

local function Error()
    PlaySound(Sound({ Cue = 'UI_Menu_Error_01', Bank = 'Interface' }))
end

--- Opens it over `over`. `callback(fileInfo, root, kill)` runs on Save or Load and calls `kill(cancelled)` when it is done
--- with the window; `exitBehavior(cancelled)` runs as it goes. Returns the window's control, with FAF's `cancelButton`.
function Open(over, isLoad, callback, exitBehavior, fileType)
    fileType = fileType or 'SaveGame'
    local model = SaveList.Model(fileType, Prefs.GetCurrentProfile().Name, SaveList.Engine())
    local choice = isLoad and fileType ~= 'CampaignSave' -- FAF offers other profiles' files only here
    local view = { mine = true, sort = 'stamp', ascending = false, top = 0, list = {} }
    local Choose, Delete, Update

    local replay = fileType == 'Replay'
    local title = isLoad and '<LOC _Load_Game>Load Game' or '<LOC _Save_Game>Save Game'
    if replay then
        title = isLoad and '<LOC uireplay_0001>Replay' or '<LOC uireplay_0003>Save Replay'
    end
    local win = GlassWin.Open(over, kWidth, kHeight, title, {
        name = 'glass save dialog',
        onEnter = function() Choose() end,
        onCancel = function()
            if exitBehavior then
                exitBehavior(true)
            end
        end,
    })
    current = win
    win.view = view
    local root, canvas, fixed = win.root, win.canvas, win.fixed
    local OnDestroy = root.OnDestroy
    root.OnDestroy = function(self)
        if current == win then
            current = false
        end
        OnDestroy(self)
    end

    local function Pick(entry)
        model.Pick(entry, function(name) win.edit:SetText(name) end)
    end
    local function Kill(cancelled)
        win.Close(function()
            if exitBehavior then
                exitBehavior(cancelled or false)
            end
        end)
    end

    win.Later(function()
        local T = canvas.T
        local L, R = kLeft, kWidth - kLeft
        local listH = kRows * kRow + 12
        local xOwner, xDate = R - 390, R - 34

        canvas.Picture(fixed, L - 6, kListTop - 10, R - L + 12, listH + 4, 2, 'slist', function()
            return '<path d="' .. P.Box(L - 4, kListTop - 8, R - L + 8, listH, 8) ..
                '" fill="#04080a" fill-opacity=".62" stroke="#' .. T.dim .. '" stroke-opacity=".4"/>'
        end)

        -- The headings: a click sorts by it, a second one turns the order round.
        local heads = {}
        local function Head(field, label, x, w, align)
            local text = canvas.Text(fixed, x, kTop + 14, LOC(label), 13.5, Argb(T.glow), true, align)
            local ax = align == 'end' and x + 6 or x - 14
            local arrows = {}
            for i, up in { true, false } do
                local d = up and 'l4 -5l4 5z' or 'l4 5l4 -5z'
                local y = up and kTop + 12 or kTop + 7
                arrows[i] = canvas.Picture(fixed, ax - 1, kTop + 4, 12, 12, 6, 'sarrow', function()
                    return '<path d="M' .. P.N(ax) .. ' ' .. P.N(y) .. d .. '" fill="#' .. T.core .. '"/>'
                end)
                arrows[i]:Hide()
            end
            local head = { field = field, text = text, arrows = arrows }
            head.area = canvas.Area(fixed, align == 'end' and x - w or x - 16, kTop - 6, w + 16, 28, 20, function(event)
                if head.off then
                    return
                end
                if event.Type == 'MouseEnter' then
                    text:SetColor('ffffffff')
                elseif event.Type == 'MouseExit' then
                    text:SetColor(Argb(T.glow))
                elseif event.Type == 'ButtonPress' or event.Type == 'ButtonDClick' then
                    if view.sort == field then
                        view.ascending = not view.ascending
                    else
                        view.sort, view.ascending = field, field ~= 'stamp'
                    end
                    Update(true)
                    return true
                end
            end)
            head.area._scfaLabel = field
            table.insert(heads, head)
        end
        Head('name', '<LOC _Name>Name', L + 12, 200)
        Head('owner', '<LOC tooltipui0147>Profile', xOwner, 150)
        Head('stamp', '<LOC Date>Date', xDate, 150, 'end')

        -- The rows: made once, filled again as the list scrolls.
        local rows = {}
        for i = 1, kRows do
            local y = kListTop + (i - 1) * kRow
            local w = R - L - 18
            local row = { looks = {} }
            local function Look(key, fill, alpha, stroke, line)
                local look = canvas.Picture(fixed, L - 1, y - 1, w + 2, kRow - 4, 4, 'srow' .. key, function()
                    return '<path d="' .. P.Box(L, y, w, kRow - 6, 5) .. '" fill="#' .. fill .. '" fill-opacity="' .. alpha ..
                        '" stroke="#' .. stroke .. '" stroke-opacity="' .. line .. '"/>'
                end)
                row.looks[key] = look
            end
            Look('plain', '04080a', '.32', T.dim, '.28')
            Look('over', T.glow, '.1', T.dim, '.7')
            Look('on', T.glow, '.2', T.core, '.95')
            row.name = canvas.Text(fixed, L + 14, y + 27, '', 16, 'ffeef4f5', true)
            row.owner = canvas.Text(fixed, xOwner, y + 27, '', 15, Argb(T.soft))
            row.date = canvas.Text(fixed, xDate, y + 27, '', 14, Argb(T.soft), false, 'end')
            function row.Paint()
                local entry = row.entry
                for key, look in row.looks do
                    look:SetHidden(not entry or key ~= (model.picked == entry and 'on' or (row.over and 'over' or 'plain')))
                end
                row.name:SetColor(model.picked == entry and 'ffffffff' or 'ffeef4f5')
            end
            function row.Set(entry)
                row.entry = entry
                win.Fit(row.name, entry and entry.name or '', (view.mine and xDate - 160 or xOwner) - L - 26)
                win.Fit(row.owner, entry and not view.mine and entry.owner or '', xDate - 160 - xOwner)
                row.date:SetText(entry and entry.date or '')
                row.Paint()
            end
            row.area = canvas.Area(fixed, L, y, w, kRow - 6, 20, function(event)
                if event.Type == 'MouseEnter' or event.Type == 'MouseExit' then
                    row.over = event.Type == 'MouseEnter'
                    row.Paint()
                elseif (event.Type == 'ButtonPress' or event.Type == 'ButtonDClick') and row.entry then
                    local clicks = Widgets.Clicks(event, win, row.entry.key)
                    if clicks == 2 then
                        Choose()
                    elseif clicks then
                        Pick(row.entry)
                        Update()
                    end
                    return true
                end
            end)
            rows[i] = row
        end
        win.rows = rows
        local empty = canvas.Text(fixed, (L + R) / 2, kListTop + listH / 2, LOC(replay and '<LOC scfa_save_0002>No replays' or
            '<LOC scfa_save_0001>No saved games'), 16,
            Argb(T.soft), false, 'middle')

        -- The scroll bar: a line as long as the share of the list in view.
        local bx, by, bh = R - 8, kListTop, listH - 16
        local track = canvas.Solid(fixed, bx, by, 2, bh, 4, Argb(T.dim, 0.5))
        local thumb = canvas.Solid(fixed, bx - 1, by, 4, bh, 5, Argb(T.glow))
        local function Most()
            return math.max(0, table.getn(view.list) - kRows)
        end
        local function ScrollTo(top)
            top = math.max(0, math.min(Most(), math.floor(top + 0.5)))
            if top ~= view.top then
                view.top = top
                Update()
            end
        end
        win.OnWheel = function(event)
            ScrollTo(view.top + (event.WheelRotation > 0 and -1 or 1))
            return true
        end
        local bar = canvas.Area(fixed, bx - 8, by, 18, bh, 21, function(event)
            if event.Type == 'ButtonPress' and Most() > 0 then
                local share = kRows / table.getn(view.list)
                local function At(mouseY)
                    local y = (mouseY - track.Top()) / math.max(1, track.Height())
                    ScrollTo((y - share / 2) * table.getn(view.list))
                end
                At(event.MouseY)
                local dragger = Dragger()
                dragger.OnMove = function(self, x, y)
                    if win.closed then
                        self:Destroy()
                    else
                        At(y)
                    end
                end
                PostDragger(root:GetRootFrame(), event.KeyCode, dragger)
                return true
            end
        end)

        -- "Show only my files", where FAF has it.
        local under = kListTop + listH + 22
        if choice then
            local switch
            switch = win.Switch(L, under, LOC('<LOC uifilepicker_0001>Show only my files'), function(on)
                view.mine = on
                switch.Set(on)
                if on and view.sort == 'owner' then
                    view.sort, view.ascending = 'stamp', false
                end
                Pick(false)
                Update(true)
            end)
            switch.Set(true)
            switch.area._scfaLabel = 'mine'
        end

        -- The name.
        local fy = kHeight - 156
        canvas.Text(fixed, L, fy, LOC('<LOC uifilepicker_0000>Filename'), 13.5, Argb(T.glow), true)
        local wrong = canvas.Text(fixed, R, fy, '', 13.5, 'ffff8a7c', false, 'end')
        canvas.Picture(fixed, L - 6, fy + 10, R - L + 12, 44, 4, 'sfield', function()
            return '<path d="' .. P.Box(L - 4, fy + 12, R - L + 8, 40, 6) .. '" fill="#04080a" fill-opacity=".85" stroke="#' ..
                T.core .. '" stroke-opacity=".8"/>'
        end)
        local edit = Edit(win.panel)
        win.edit = edit
        canvas.Pin(edit, L + 10, fy + 22, R - L - 20, 20)
        canvas.Depth(edit, 14)
        edit:SetFont(UIUtil.bodyFont, 17 * 0.8)
        edit:SetForegroundColor('ffffffff')
        edit:SetBackgroundColor('00000000')
        edit:SetHighlightForegroundColor('ff05090b')
        edit:SetHighlightBackgroundColor(Argb(T.glow))
        edit:SetCaretColor(Argb(T.core))
        edit:ShowBackground(false)
        edit:SetDropShadow(false)
        edit:SetMaxChars(FilePicker.maxFilenameSize)

        local function Say(code)
            win.wrong = code
            local message = code and FilePicker.errorMsg[code]
            wrong:SetText(message and LOCF(message, FilePicker.maxFilenameSize) or '')
        end
        edit.OnCharPressed = function(self, charcode)
            if FilePicker.IsCharInvalid(charcode) then
                Error()
                Say('invalidchars')
                return true
            end
            if STR_Utf8Len(self:GetText()) >= self:GetMaxChars() then
                Error()
                Say('toolong')
            else
                Say(nil)
            end
            return false
        end
        -- a typed name picks the row that has it
        edit.OnTextChanged = function(self, text)
            if model.Typed(text) then
                Update()
            end
        end
        edit.OnEnterPressed = function(self)
            Choose()
            return true -- keeps the words
        end
        edit.OnEscPressed = function(self)
            win.Cancel()
            return true
        end

        Update = function(again)
            if again then
                model.SortBy(view.sort, view.ascending)
                model.Mine(view.mine)
                view.list = model.list
                view.top = 0
            end
            view.top = math.max(0, math.min(Most(), view.top))
            for i, row in rows do
                row.Set(view.list[i + view.top])
            end
            for _, head in heads do
                head.off = head.field == 'owner' and view.mine
                head.text:SetHidden(head.off)
                head.arrows[1]:SetHidden(head.off or view.sort ~= head.field or not view.ascending)
                head.arrows[2]:SetHidden(head.off or view.sort ~= head.field or view.ascending)
            end
            local count = table.getn(view.list)
            empty:SetHidden(count > 0)
            local scrolls = Most() > 0
            track:SetHidden(not scrolls)
            thumb:SetHidden(not scrolls)
            if scrolls then
                bar:EnableHitTest()
                -- by the track, which keeps the window's scale (a window fitted to a small screen has its own)
                local share, at = kRows / count, view.top / count
                thumb.Top:Set(function() return track.Top() + math.floor(track.Height() * at) end)
                thumb.Height:Set(function() return math.floor(track.Height() * share) end)
            else
                bar:DisableHitTest()
            end
        end

        Choose = function()
            local code = not model.picked and FilePicker.IsFilenameInvalid(edit:GetText()) -- a file has a name that works
            Say(code)
            if code then
                Error()
                return
            end
            edit:AbandonFocus() -- a question it asks takes Enter and Esc
            ForkThread(callback, model.Chosen(edit:GetText()), root, Kill)
        end
        Delete = function()
            edit:AbandonFocus()
            if not model.picked then
                UIUtil.QuickDialog(root, '<LOC file_0002>You must select a file to delete first.', '<LOC _Ok>', nil, nil, nil,
                    nil, nil, true, { worldCover = false, enterButton = 1, escapeButton = 1 })
                return
            end
            local gone = model.picked
            UIUtil.QuickDialog(root, '<LOC file_0001>Are you sure you want to move this file to the recycle bin?',
                '<LOC _Yes>', function()
                    if gone.name == Prefs.GetFromCurrentProfile(fileType) then
                        Prefs.SetToCurrentProfile(fileType, nil)
                    end
                    model.Remove(gone)
                    if win.closed then
                        return
                    end
                    Pick(false)
                    Update(true)
                end, '<LOC _No>', nil, nil, nil, true, { worldCover = false, enterButton = 1, escapeButton = 2 })
        end
        win.Choose, win.Delete = function() Choose() end, function() Delete() end

        local y = kHeight - 76
        canvas.Button(fixed, L - 4, y, 150, 48, LOC('<LOC PROFILE_0006>Delete'), 18, function() Delete() end,
            { inset = 6, rim = 'ff5a4a', color = 'ffffb0a6' })
        canvas.Button(fixed, R - 412, y, 200, 48, LOC('<LOC _Cancel>Cancel'), 18, function() win.Cancel() end, { inset = 6 })
        canvas.Button(fixed, R - 200, y, 204, 48, LOC(isLoad and '<LOC uisaveload_0001>Load' or '<LOC uisaveload_0002>Save'), 18,
            function() Choose() end, { inset = 6 })

        Update(true)
        edit:SetText(Prefs.GetFromCurrentProfile(fileType) or '')
        edit:AcquireFocus()
    end)

    -- Delete removes the chosen file while the name isn't being typed, as in FAF's
    local HandleEvent = root.HandleEvent
    root.HandleEvent = function(self, event)
        if event.Type == 'KeyDown' and event.KeyCode == 127 then
            Delete()
            return true
        end
        return HandleEvent(self, event)
    end
    root.cancelButton = { OnClick = function() win.Cancel() end } -- FAF presses it when a cinematic starts
    LOG('SAVE DIALOG: open (updated visuals), ' .. table.getn(view.list) .. ' files')
    return root
end
