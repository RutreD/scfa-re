-- Remastered UI look (Options > Interface): FAF's input dialog in a game (a unit's new name, a marker's name) as the
-- design draws it (social.js inputDialog()): the title, the field with the words, how to leave it, Cancel and Ok. As
-- FAF's: Enter or Ok gives the words (an `onOk` that returns true keeps it open), Esc, Cancel or a click outside
-- leaves it.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local Edit = import('/lua/maui/edit.lua').Edit
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')

local P = Vector.Parts
local Argb = Glass.Argb

local kWidth, kHeight, kMiddle = 460, 202, 470
local current = false

--- The dialog on screen (tests), or false.
function Current()
    return current
end

local function Finish(dialog)
    if current ~= dialog then
        return
    end
    current = false
    dialog.edit.OnLoseKeyboardFocus = nil
    dialog.edit:AbandonFocus()
    import('/scfa/modules/lua/ui/launcher/anim.lua').Leave(dialog.root)
    if dialog.OnClosed then
        dialog.OnClosed()
    end
end

--- Closes the dialog as Cancel does.
function Cancel()
    local dialog = current
    if dialog then
        Finish(dialog)
        if dialog.onCancel then
            dialog.onCancel()
        end
    end
end

--- Opens the dialog: `title`, the words to start with, `onOk(words)` (true keeps it open), `onCancel()`. Returns it,
--- with `inputBox` (the field) and an `OnClosed` that runs once it is gone; false while another is open.
function Open(title, text, onOk, onCancel)
    if current then
        return false
    end
    local frame = GetFrame(0)
    local root = Group(frame)
    root.Depth:Set(frame:GetTopmostDepth() + 10)
    LayoutHelpers.FillParent(root, frame)
    local dim = Bitmap(root)
    dim:SetSolidColor('59000000')
    LayoutHelpers.FillParent(dim, root)
    dim.Depth:Set(function() return root.Depth() end)

    local W, H = kWidth, kHeight
    local panel = Group(root)
    local px = Glass.Px()
    panel.Left:Set(function() return frame.Left() + math.floor(frame.Width() / 2 - W / 2 * px) end)
    panel.Top:Set(function() return frame.Top() + math.floor(frame.Height() * kMiddle / 1080 - H / 2 * px) end)
    panel.Width:Set(math.floor(W * px))
    panel.Height:Set(math.floor(H * px))
    panel.Depth:Set(function() return root.Depth() + 2 end)
    panel:DisableHitTest()
    local skin = Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    local canvas = Glass.Canvas(panel, skin)
    canvas.Open(W, H)
    local T = canvas.T
    local parts = {}
    local L, Rr = 24, W - 24

    local dialog = { root = root, panel = panel, onCancel = onCancel }
    current = dialog

    canvas.Glass(W, H, 12)
    canvas.Picture(parts, -12, -12, W + 24, H + 24, 1, 'iframe', function()
        local d = P.Box(0, 0, W, H, 12)
        return P.Glass(d, 0.92) .. P.Coat(d, 0.42) .. P.Wash(T, d, 18, 0.18) ..
            P.Tube(T, d, 1.3, 0.8) .. '<path d="' .. P.Box(L, 60, Rr - L, 36, 5) .. '" fill="#04080a" fill-opacity=".75" ' ..
            'stroke="#' .. T.glow .. '" stroke-opacity=".7"/>'
    end)
    -- the panel takes its own clicks, so only a click outside it cancels
    canvas.Area(parts, 0, 0, W, H, 2, function(event) return event.Type == 'ButtonPress' end)
    title = LOC(title or '')
    canvas.Text(parts, W / 2, 34, title, 21, 'fff4fbfc', 'title', 'middle')
    canvas.Picture(parts, 18, 20, W - 36, 16, 5, 'ititle', function()
        return P.HoloTitle(T, W / 2, 34 - 21 * 0.34, W - 60, Glass.WidthChars(title) * 21 * 0.3 + 30)
    end)
    canvas.Text(parts, W / 2, 122, LOC('<LOC scfa_input_0001>Enter keeps it, Esc leaves it'), 13, Argb(T.soft), false,
        'middle')

    local edit = Edit(panel)
    dialog.edit, dialog.inputBox = edit, edit
    -- placed before the font, which measures the field
    canvas.Pin(edit, L + 12, 68, Rr - L - 24, 20)
    canvas.Depth(edit, 14)
    edit:SetFont(UIUtil.bodyFont, 16 * 0.8)
    edit:SetForegroundColor('fff1f6f7')
    edit:SetBackgroundColor('00000000')
    edit:SetHighlightForegroundColor('ff05090b')
    edit:SetHighlightBackgroundColor(Argb(T.glow))
    edit:SetCaretColor(Argb(T.core))
    edit:ShowBackground(false)
    edit:SetDropShadow(false)
    edit:SetMaxChars(64)
    if text then
        edit:SetText(text)
    end
    edit:AcquireFocus()
    edit.OnLoseKeyboardFocus = function(self)
        self:AcquireFocus()
    end

    local function Ok()
        if current ~= dialog then
            return
        end
        if not (onOk and onOk(edit:GetText())) then
            Finish(dialog)
        end
    end
    edit.OnEnterPressed = function(self, words)
        Ok()
        return true
    end
    edit.OnEscPressed = function(self, words)
        Cancel()
        return true
    end
    dim.HandleEvent = function(self, event)
        if event.Type == 'ButtonPress' then
            Cancel()
        end
        return true
    end

    canvas.Button(parts, L, 140, 150, 44, LOC('<LOC _Cancel>Cancel'), 18, function() Cancel() end,
        { c = 8, inset = 6, color = 'ffeef8fa' })
    canvas.Button(parts, Rr - 150, 140, 150, 44, LOC('<LOC _Ok>Ok'), 18, Ok, { c = 8, inset = 6, color = 'ffeef8fa' })
    -- the panel has its place already
    import('/scfa/modules/lua/ui/launcher/anim.lua').DialogIn(dim, panel, root, function() end)
    return dialog
end
