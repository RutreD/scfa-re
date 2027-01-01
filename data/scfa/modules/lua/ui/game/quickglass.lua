-- Remastered UI look (Options > Interface): FAF's confirmation dialog (UIUtil.QuickDialog: quit, exit, surrender,
-- an alliance offer, leaving a lobby) as a glass window. FAF's dialog stays underneath as it is (its text, its buttons'
-- clicks, Enter and Esc, what the caller gets back); only its frame is left out, and the glass plate and buttons are
-- drawn over it, each glass button pressing FAF's.

local Group = import('/lua/maui/group.lua').Group
local UIUtil = import('/lua/ui/uiutil.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')

local P = Vector.Parts
-- the design (confirm.js quickDialog()): the glass is FAF's own box; buttons 34 high, 10 from its bottom, 16 from its
-- sides, 12 apart, a lone one 150 wide in the middle
local kButtonHeight, kButtonGap, kSide, kBottom = 34, 12, 16, 10

--- Dresses `popup` (QuickDialog's result): `frames` are FAF's frame pieces made for it, `labels` its buttons' texts.
function Dress(popup, frames, labels)
    local content = popup.content
    local px = Glass.Px()
    local W, H = content.Width() / px, content.Height() / px
    -- inside FAF's group: its dialog takes the input (MakeInputModal), and the mouse then reaches only that group's
    -- controls, so glass buttons beside it would never be clicked
    local plate = Group(content)
    plate.Left:Set(function() return content.Left() end)
    plate.Top:Set(function() return content.Top() end)
    plate.Width:Set(math.floor(W * px))
    plate.Height:Set(math.floor(H * px))
    plate.Depth:Set(function() return content.Depth() - 5 end)
    plate:DisableHitTest()

    local skin = Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    local canvas = Glass.Canvas(plate, skin)
    canvas.Open(W, H)
    local T = canvas.T
    local list = {}
    canvas.Glass(W, H, 10)
    canvas.Picture(list, -20, -12, W + 40, H + 24, 1, 'qframe', function()
        local d = P.Box(0, 0, W, H, 10)
        return P.Glass(d, 0.92) .. P.Coat(d, 0.42) .. P.Wash(T, d, 18, 0.18) ..
            P.Tube(T, d, 1.3, 0.8) .. P.Bracket(T, -6, 14, H - 28, -1, 8) .. P.Bracket(T, W + 6, 14, H - 28, 1, 8)
    end)

    local buttons = {}
    for i, button in { content._button1, content._button2, content._button3 } do
        if button then
            table.insert(buttons, { button = button, label = labels[i] })
        end
    end
    local n = table.getn(buttons)
    if n > 0 then
        local bw = n == 1 and 150 or (W - 2 * kSide - (n - 1) * kButtonGap) / n
        local x = n == 1 and (W - bw) / 2 or kSide
        local y = H - kBottom - kButtonHeight
        for _, b in buttons do
            local button = b.button
            button:Hide()
            local size = n == 3 and 14 or 15
            local shown = canvas.Button(list, x, y, bw, kButtonHeight, LOC(b.label or ''), size, function()
                if not IsDestroyed(button) then
                    button:OnClick()
                end
            end, { c = 7, inset = 5, color = 'ffeef8fa' })
            -- a caller may change FAF's label later (its display settings question counts the seconds on the button)
            local label = button.label
            local SetText = label and label.SetText
            if SetText then
                label.SetText = function(self, text)
                    SetText(self, text)
                    if not IsDestroyed(shown) then
                        shown:SetText(text)
                    end
                end
            end
            x = x + bw + kButtonGap
        end
    end
    for _, piece in frames do
        piece:Hide()
    end
    popup._scfaGlass = plate
end
