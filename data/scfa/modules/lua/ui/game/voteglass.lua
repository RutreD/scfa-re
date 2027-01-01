-- Remastered UI look (Options > Interface): a vote under the top menu as the design draws it (social.js recallVote(),
-- saveVote()): a glass panel with the title, a line on what is asked, one block a voter (the recall: the game says how
-- many voted yes and no, not who) or the voters by name with their answers (the save), the player's own buttons while
-- they can answer, and the time left as a light that shrinks to the middle.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local UIUtil = import('/lua/ui/uiutil.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local UI = import('/scfa/modules/lua/ui/core/ui.lua')

local P = Vector.Parts
local N = P.N
local Argb = Glass.Argb

local kWidth, kTop = 420, 126
local shown = {} -- the panels on screen, by kind ('recall', 'save')

local function Skin()
    return Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
end

-- Where a kind's panel goes: the recall under the top menu, the save under it or under the recall.
local function TopOf(kind)
    if kind == 'save' and shown.recall and shown.recall.height then
        return kTop + shown.recall.height + 14
    end
    return kTop
end

--- Closes `kind`'s panel.
function Close(kind)
    local entry = shown[kind]
    if not entry then
        return
    end
    shown[kind] = nil
    import('/scfa/modules/lua/ui/launcher/anim.lua').Leave(entry.panel)
    if kind == 'recall' and shown.save then
        shown.save.Place()
    end
end

--- The panel of `kind` on screen (tests), or nil.
function Current(kind)
    return shown[kind]
end

--- Shows `kind`'s panel from `spec`:
---   title, line                       the head and the line under it
---   blocks = { count, yes, no }       one block a voter (the recall), or
---   rows = { { name, answer } }       the voters by name, answer 'yes', 'no' or '' (the save)
---   buttons = { { label, onClick, red, width } }  the player's answer, while they can give it (120 wide)
---   timer = { start, duration, system }  game seconds (or the system clock's with `system`): the light under it
---                                     shrinks from `start` to `start + duration`
--- Building the same kind again replaces it in place.
function Show(kind, spec)
    local old = shown[kind]
    local panel
    if old then
        panel = old.panel
        old.canvas.Clear(old.list)
    else
        local frame = GetFrame(0)
        panel = Group(frame)
        panel.Depth:Set(function() return frame.Depth() + 3900 end)
        panel:DisableHitTest()
    end
    local canvas = old and old.canvas or Glass.Canvas(panel, Skin())
    local T = canvas.T
    local list = old and old.list or {}
    local entry = { panel = panel, canvas = canvas, list = list, spec = spec }
    shown[kind] = entry

    local W, L, Rr = kWidth, 22, kWidth - 22
    local rows = spec.rows and table.getn(spec.rows) or 0
    local H = 66 + 30
    if spec.blocks then H = H + 22 + 22 end
    if rows > 0 then H = H + rows * 28 + 8 end
    if spec.buttons and table.getn(spec.buttons) > 0 then H = H + 56 end
    if spec.timer then H = H + 30 else H = H + 14 end
    entry.height = H

    entry.Place = function()
        local frame = GetFrame(0)
        local px = Glass.Px()
        local top = TopOf(kind)
        panel.Left:Set(function() return frame.Left() + math.floor(frame.Width() / 2 - W / 2 * px) end)
        panel.Top:Set(function() return frame.Top() + math.floor(top * px) end)
        panel.Width:Set(math.floor(W * px))
        panel.Height:Set(math.floor(H * px))
    end
    entry.Place()
    if not old then
        canvas.Open(W, H)
        import('/scfa/modules/lua/ui/launcher/anim.lua').PanelIn(panel)
    end
    if kind == 'recall' and shown.save then
        shown.save.Place()
    end

    -- the window as nodes of the interface layer's glass look (ui.lua Glass), in drawing order
    local nodes = {
        { 'glass', w = W, h = H, cut = 10 },
        { 'picture', key = 'vframe', depth = 1, at = { x = -12, y = -12, w = W + 24, h = H + 24 }, body = function()
            local d = P.Box(0, 0, W, H, 10)
            return P.Glass(d, 0.92) .. P.Coat(d, 0.42) .. P.Wash(T, d, 18, 0.18) ..
                P.Tube(T, d, 1.3, 0.8)
        end },
        { 'area', depth = 2, at = { x = 0, y = 0, w = W, h = H }, on = function(event) return event.Type == 'ButtonPress' end },
        { 'text', text = spec.title or '', size = 21, color = 'fff4fbfc', face = 'title', align = 'middle',
            at = { x = W / 2, y = 34 } },
    }
    local function Add(node)
        table.insert(nodes, node)
    end
    local tw = Glass.WidthChars(spec.title) * 21 * 0.3 + 30
    Add({ 'picture', key = 'vtitle', depth = 5, at = { x = 18, y = 20, w = W - 36, h = 16 }, body = function()
        return P.HoloTitle(T, W / 2, 34 - 21 * 0.34, W - 60, tw)
    end })
    Add({ 'text', text = spec.line or '', size = 14, color = Argb(T.text), align = 'middle', at = { x = W / 2, y = 70 } })

    local yy = 86
    if spec.blocks then
        local count = math.max(1, spec.blocks.count or 1)
        local yes, no = spec.blocks.yes or 0, spec.blocks.no or 0
        local gap = 6
        local bw = (Rr - L - (count - 1) * gap) / count
        local by = yy
        Add({ 'picture', key = 'vblocks', depth = 6, at = { x = L - 1, y = by - 1, w = Rr - L + 2, h = 16 }, body = function()
            local s = ''
            for i = 0, count - 1 do
                local k = i < yes and 'y' or (i < yes + no and 'n' or '')
                s = s .. '<path d="' .. P.Box(L + i * (bw + gap), by, bw, 14, 3) .. '" fill="#' ..
                    (k == 'y' and T.glow or (k == 'n' and 'ff5a4a' or '04080a')) .. '" fill-opacity="' ..
                    (k ~= '' and '.8' or '.6') .. '" stroke="#' .. (k == 'y' and T.core or (k == 'n' and 'ffb0a6' or T.dim)) ..
                    '"/>'
            end
            return s
        end })
        Add({ 'text', text = string.format(LOC('<LOC scfa_vote_0001>%d yes · %d no · %d to answer'), yes, no,
            math.max(0, count - yes - no)), size = 12.5, color = Argb(T.soft), align = 'middle', at = { x = W / 2, y = yy + 36 } })
        yy = yy + 50
    end
    if rows > 0 then
        yy = yy + 14
        for _, row in spec.rows do
            local answer = row.answer or ''
            Add({ 'text', text = row.name or '', size = 14.5, color = 'fff1f6f7', face = true, at = { x = L, y = yy + 4 } })
            Add({ 'text', text = answer == 'yes' and LOC('<LOC scfa_vote_0002>agreed') or
                (answer == 'no' and LOC('<LOC scfa_vote_0003>said no') or LOC('<LOC scfa_vote_0004>waiting')), size = 13,
                color = answer == 'yes' and Argb(T.glow) or (answer == 'no' and 'ffff7a6a' or Argb(T.soft)), face = true,
                align = 'end', at = { x = Rr, y = yy + 4 } })
            yy = yy + 28
        end
        yy = yy - 10
    end
    if spec.buttons and table.getn(spec.buttons) > 0 then
        local total = 0
        for _, b in spec.buttons do
            total = total + (b.width or 120) + 20
        end
        local x = W / 2 - (total - 20) / 2
        for _, button in spec.buttons do
            local b = button
            local bw = b.width or 120
            Add({ 'button', label = b.label, size = 17, onClick = function() b.onClick() end,
                look = { rim = b.red and 'ff5a4a' or nil, c = 8, inset = 6, color = b.red and 'ffffd2cb' or 'ffeef8fa' },
                at = { x = x, y = yy, w = bw, h = 40 } })
            x = x + bw + 20
        end
        yy = yy + 56
    end
    local tx0, tx1, ty, pad = L, Rr, yy + 12, 8
    if spec.timer then
        Add({ 'picture', key = 'vtrack', depth = 5, at = { x = tx0 - 1, y = ty - 1, w = tx1 - tx0 + 2, h = 3 }, body = function()
            return '<path d="M' .. N(tx0) .. ' ' .. N(ty) .. 'H' .. N(tx1) .. '" stroke="#' .. T.dim ..
                '" stroke-width="1.6" opacity=".6"/>'
        end })
        -- the light, drawn once at full width; the part shown shrinks to the middle
        Add({ 'picture', id = 'light', key = 'vlight', depth = 6,
            at = { x = tx0 - pad, y = ty - pad, w = tx1 - tx0 + 2 * pad, h = 2 * pad }, body = function()
            return P.Tube(T, 'M' .. N(tx0) .. ' ' .. N(ty) .. 'H' .. N(tx1), 2, 1)
        end })
    end
    local made = UI.Glass(canvas, list, nodes)

    if spec.timer then
        local light = made.light
        local full = tx1 - tx0 + 2 * pad
        local start, duration = spec.timer.start or 0, math.max(1, spec.timer.duration or 1)
        local Now = spec.timer.system and GetSystemTimeSeconds or GetGameTimeSeconds
        local function Left()
            return math.max(0, math.min(1, 1 - (Now() - start) / duration))
        end
        local px = Glass.Px()
        local cx = (tx0 + tx1) / 2
        light.OnFrame = function(self)
            local left = Left()
            local half = (tx1 - tx0) / 2 * left + pad
            local l = panel.Left() + math.floor((cx - half) * px)
            local r = panel.Left() + math.ceil((cx + half) * px)
            self.Left:Set(l)
            self.Width:Set(math.max(1, r - l))
            self:SetUV(0.5 - half / full, 0, 0.5 + half / full, 1)
            if left <= 0 then
                self:Hide()
                self:SetNeedsFrameUpdate(false)
            end
        end
        light:OnFrame()
        light:SetNeedsFrameUpdate(true)
    end
    return entry
end
