-- Engine hook (data/scfa, appended to FAF's /lua/ui/game/unitview.lua, so this file's locals are FAF's).
--
-- Everything here sets a control only when it would change: the panel updates every frame while a unit is selected.
--
-- FAF's helper remembers the font it set on a text (its local setFonts) and sets it again when the text's font is not
-- that any more. A text given the design's font here updates that memory, so FAF doesn't put its own back every frame;
-- the text is handed back to FAF's font when it no longer has the design's. FAF versions without the memory set their
-- font each frame anyway.
local function FafFonts()
    local ok, fonts = pcall(function() return setFonts end)
    return ok and type(fonts) == 'table' and fonts or nil
end

local function KeepFafFont(control)
    local fonts = FafFonts()
    local set, font = fonts and fonts[control], control._font
    if set and font then
        set.familyName = font._family()
        set.pointSize = font._pointsize()
    end
end

-- FAF's font back on a text that had the design's, as FAF last asked for it.
local function GiveFafFont(control)
    local fonts = FafFonts()
    local set = fonts and fonts[control]
    if set then
        control:SetFont(set.family, set.size)
        KeepFafFont(control)
    end
end

-- The font a text was given here, and what it held right after (FAF's SetFont keeps the size scaled to the screen):
-- set again only for another request, or when something else has changed the font since.
local function SetFontIf(control, family, size)
    local font = control._font
    local was = rawget(control, '_scfaFontSet')
    if font and was and was.family == family and was.size == size and was.heldFamily == font._family() and
        was.heldSize == font._pointsize() then
        return false
    end
    control:SetFont(family, size)
    font = control._font
    if font then
        rawset(control, '_scfaFontSet', { family = family, size = size, heldFamily = font._family(),
            heldSize = font._pointsize() })
    end
    return true
end

-- Colours set here are remembered on the text; FAF's layouts may set colours, so the memory is dropped after each.
local function SetColorIf(control, color)
    if rawget(control, '_scfaColor') ~= color then
        rawset(control, '_scfaColor', color)
        control:SetColor(color)
    end
end

local function RemasterOn()
    local ok, Remaster = pcall(import, '/scfa/modules/lua/ui/remaster/remaster.lua')
    return ok and Remaster.Enabled()
end

-- Remastered UI look (Options > Interface): the unit view's "Idle" label in the design's amber (screens.js
-- unitview(): 13 pixels at UI scale 1.25, semi-bold, #ffd98a); its other action texts keep FAF's colour.
do
    local fafUpdateWindow = UpdateWindow
    local idle = nil
    function UpdateWindow(info)
        fafUpdateWindow(info)
        local on = RemasterOn()
        if ScfaPlaceName then
            ScfaPlaceName(on)
        end
        local text = controls and controls.actionText
        if not text then
            return
        end
        idle = idle or LOC('<LOC _Idle>')
        local designIdle = on and text:GetText() == idle
        if designIdle then
            if not rawget(text, '_scfaIdle') then
                rawset(text, '_scfaIdle', text.GetColor and text:GetColor() or UIUtil.fontColor)
            end
            SetColorIf(text, 'ffffd98a')
            if SetFontIf(text, UIUtil.bodyFont, 13 / 1.25) then
                KeepFafFont(text)
            end
        elseif rawget(text, '_scfaIdle') then
            SetColorIf(text, rawget(text, '_scfaIdle')) -- FAF's colour back for its other texts
            rawset(text, '_scfaIdle', nil)
            GiveFafFont(text)
        end
    end
end

-- Remastered UI look: the name and the health bar where the design has them (screens.js unitview(): the name's
-- baseline 25.5 under the panel's top, the bar 34 under it, 232 x 15, from 84 in), in the design's pixels. FAF's
-- detailed unit view (gui_detailed_unitview) puts the bar 25 under the top, into the name. Laid out again after each
-- of FAF's layouts; with the option off FAF's stays.
do
    local fafSetLayout = SetLayout
    function ScfaLayoutUnitView()
        -- FAF's layout may have set the texts' colours and fonts: set ours again
        if controls then
            for _, words in { controls.actionText, controls.vetTitle, controls.nextVet } do
                if type(words) == 'table' then
                    rawset(words, '_scfaColor', nil)
                end
            end
        end
        if controls and controls.name then
            rawset(controls.name, '_scfaNameFor', nil)
        end
        if not RemasterOn() or not controls or not controls.bg or not controls.healthBar then
            return
        end
        local px = import('/scfa/modules/lua/ui/remaster/glass.lua').Px()
        local bg, bar = controls.bg, controls.healthBar
        bar.Left:Set(function() return bg.Left() + math.floor(84 * px) end)
        -- FAF's bar picture keeps a pixel or two clear inside: the control is taller so its fill is the design's 15
        bar.Top:Set(function() return bg.Top() + math.floor(33 * px) end)
        bar.Width:Set(math.floor(232 * px))
        bar.Height:Set(math.floor(19 * px))
        -- the engineer's reclaimed mass and energy higher up: FAF's place leaves their numbers on the frame's edge
        local reclaim = controls.ReclaimGroup
        if reclaim then
            LayoutHelpers.AtLeftTopIn(reclaim, bg, 188, 48)
        end
        -- the shield's and the fuel's thin bars under it as wide as it
        for _, thin in { controls.shieldBar, controls.fuelBar } do
            if thin then
                thin.Left:Set(bar.Left)
                thin.Width:Set(bar.Width)
            end
        end
        -- the veterancy meter (screens.js unitviewVet): FAF's place and width, 5 pixels tall, rounded, a dark track
        -- with a dim rim and the faction's light as the fill
        local vet, box = controls.vetBar, rawget(_G, 'ScfaUi_Box')
        if vet and vet._bar and box then
            local skin = import('/lua/ui/uiutil.lua').GetCurrentSkinName() or 'uef'
            local T = import('/scfa/modules/lua/ui/remaster/vector.lua').Palette(skin)
            local w, h = math.max(4, math.floor(vet.Width())), math.max(3, math.floor(5 * px))
            vet.Height:Set(h)
            vet:SetTexture(box(w, h, h / 2, 'ff0b1114', '99' .. T.dim, 1))
            vet._bar:SetTexture(box(w, h, h / 2, 'ff' .. T.glow))
        end
    end
    -- The name in the design's face (16 pixels, semi-bold) on the design's baseline. FAF sets it again on each update,
    -- smaller for a long name and lower down, into the bar; a long name here shrinks on the same baseline.
    local kFace = 'Exo 2 SemiBold'
    local kWordsFace = 'Exo 2 Bold'
    local kNameSize = 16 * 0.8
    local kWordsSize = 14 * 0.8
    -- The bars' words outlined (screens.js: a dark stroke round the white) and shadowed, bold, so the values read over
    -- the fill: eight dark copies a pixel off each way and a shadow below right, under them, with their text and their
    -- hidden state; hidden with the option off.
    local kRound = { { 1, 2, 'b3000000' }, { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { -1, -1 }, { 1, 1 }, { -1, 1 },
        { 1, -1 } }
    local function Outline(words, on)
        if not words then
            return
        end
        local copies = rawget(words, '_scfaOutline')
        if not copies then
            if not on then
                return
            end
            copies = {}
            for _, o in kRound do
                local dx, dy = o[1], o[2]
                local t = UIUtil.CreateText(words:GetParent(), '', 10, UIUtil.bodyFont)
                t:DisableHitTest()
                t:SetColor(o[3] or 'ff041204')
                t:SetDropShadow(false)
                t.Left:Set(function() return words.Left() + dx end)
                t.Top:Set(function() return words.Top() + dy end)
                t.Depth:Set(function() return words.Depth() - 1 end)
                table.insert(copies, t)
            end
            rawset(words, '_scfaOutline', copies)
        end
        local shown = on and not words:IsHidden()
        local text = shown and words:GetText()
        for _, t in copies do
            if shown then
                SetFontIf(t, kWordsFace, kWordsSize)
                if t:GetText() ~= text then
                    t:SetText(text)
                end
                if t:IsHidden() then
                    t:Show()
                end
            elseif not t:IsHidden() then
                t:Hide()
            end
        end
    end
    -- A bar's words back to FAF's face (its CreateText size) and colour, with the option off.
    local function GiveFafWords(words, size)
        if not words then
            return
        end
        if rawget(words, '_scfaFontSet') then
            rawset(words, '_scfaFontSet', nil)
            local fonts = FafFonts()
            if fonts and fonts[words] then
                GiveFafFont(words)
            else
                words:SetFont(UIUtil.bodyFont, size)
            end
        end
        if rawget(words, '_scfaColor') then
            rawset(words, '_scfaColor', nil)
            words:SetColor(UIUtil.fontColor)
        end
    end
    -- The stat column's values (13 pixels) and the veterancy meter's title and count (11.5), set once per control.
    local function Face(words, size, color)
        if words and rawget(words, '_scfaFace') ~= size then
            rawset(words, '_scfaFace', size)
            words:SetFont(kFace, size * 0.8)
        end
        if words and color then
            SetColorIf(words, color)
        end
    end
    -- The title band's middle below the panel's top: the frame's top line lands 10 design pixels less 3 screen pixels
    -- down (measured at UI scale 1 and 1.5), the band below it is 23 tall (vector.lua Unit). And where the bars' fill
    -- has its middle, as a share of the bar's height (the drawing's fill starts 3 of 20 pixels down, ends 2 up).
    local function BandMiddle(px)
        return 21.5 * px - 2
    end
    local kFillMiddle = 10.5 / 20
    -- How far below a text's top its capitals' middle is: an interface face's capitals end on the baseline (the
    -- engine gives it Arial's line box with the capitals on Arial's), and Exo 2's are 0.69 of its size tall.
    local function CapsMiddle(words)
        local size = words._font and words._font._pointsize() or 12
        return words.FontAscent() - size * 0.69 / 2
    end
    -- The name's size worked out again only when its text, its width, its font (FAF set its own) or the scale changed.
    local function PlaceName(name, bg, px)
        local font = name._font
        local text, width = name:GetText(), name.Width()
        local key = text .. '|' .. width .. '|' .. px
        if rawget(name, '_scfaNameFor') ~= key or not font or font._family() ~= kFace then
            rawset(name, '_scfaNameFor', key)
            local size = kNameSize
            SetFontIf(name, kFace, size)
            local advance = name.TextAdvance()
            if advance > 0 and width < advance then
                size = kNameSize * width / advance
                SetFontIf(name, kFace, size)
            end
            KeepFafFont(name)
            rawset(name, '_scfaNameSize', size)
        end
        local inset = math.floor(BandMiddle(px) - CapsMiddle(name) + 0.5)
        if rawget(name, '_scfaNameTop') ~= inset or name.Top() ~= bg.Top() + inset then
            rawset(name, '_scfaNameTop', inset)
            name.Top:Set(function() return bg.Top() + inset end)
        end
    end
    -- A bar's words with their capitals' middle on the middle of the bar's fill (FAF centres the text's box, which
    -- leaves the digits a pixel high); `Faf(words, bar)` puts FAF's placement back with the option off.
    local function CentreWords(words, bar, on, Faf)
        if not words or not bar then
            return
        end
        if not on then
            if rawget(words, '_scfaWordsTop') then
                rawset(words, '_scfaWordsTop', nil)
                Faf(words, bar)
            end
            return
        end
        local offset = math.floor(bar.Height() * kFillMiddle - CapsMiddle(words) + 0.5)
        if rawget(words, '_scfaWordsTop') ~= offset or words.Top() ~= bar.Top() + offset then
            rawset(words, '_scfaWordsTop', offset)
            words.Top:Set(function() return bar.Top() + offset end)
        end
    end
    -- The shield as a bar like the health's, right under it and 15 design pixels tall, with its numbers on it, in the
    -- room FAF gives its 2-unit bar and the line of numbers under that. FAF's layout sets the thin bar again, so the
    -- height is checked on each update; FAF's bar and line come back with the option off.
    local function ShieldBar(on)
        local bar, health = controls and controls.shieldBar, controls and controls.healthBar
        if not bar or not health then
            return
        end
        local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
        if on then
            local height = math.floor(15 * import('/scfa/modules/lua/ui/remaster/glass.lua').Px())
            if not rawget(bar, '_scfaTall') or bar.Height() ~= height then
                rawset(bar, '_scfaTall', true)
                bar.Top:Set(function() return health.Bottom() end)
                bar.Height:Set(height)
                -- the numbers now stand on the bar, which FAF made after them: over it (their outline one under them)
                local words = controls.shieldText
                if words then
                    words.Depth:Set(function() return bar.Depth() + 2 end)
                end
            end
        elseif rawget(bar, '_scfaTall') then
            rawset(bar, '_scfaTall', nil)
            LayoutHelpers.Below(bar, health)
            LayoutHelpers.SetHeight(bar, 2)
            local words = controls.shieldText
            if words then
                local parent = words:GetParent()
                words.Depth:Set(function() return parent.Depth() + 1 end)
            end
        end
        CentreWords(controls.shieldText, bar, on, function(words, shieldBar)
            LayoutHelpers.CenteredBelow(words, shieldBar, 0)
        end)
    end
    function ScfaPlaceName(on)
        if on == nil then
            on = RemasterOn()
        end
        local name, bg = controls and controls.name, controls and controls.bg
        Outline(controls and controls.health, on)
        Outline(controls and controls.shieldText, on)
        CentreWords(controls and controls.health, controls and controls.healthBar, on, function(words, bar)
            import('/lua/maui/layouthelpers.lua').AtVerticalCenterIn(words, bar)
        end)
        ShieldBar(on)
        if not on then
            GiveFafWords(controls and controls.health, 14)
            GiveFafWords(controls and controls.shieldText, 13)
        end
        if not on or not name or not bg then
            if name and rawget(name, '_scfaNameFor') then
                rawset(name, '_scfaNameFor', nil)
                GiveFafFont(name)
            end
            return
        end
        local px = import('/scfa/modules/lua/ui/remaster/glass.lua').Px()
        PlaceName(name, bg, px)
        -- the bars' words: 14 pixels, bold, white
        for _, words in { controls.health, controls.shieldText } do
            if words then
                SetFontIf(words, kWordsFace, kWordsSize)
                SetColorIf(words, 'ffffffff')
            end
        end
        for _, group in controls.statGroups or {} do
            Face(group.value, 13)
        end
        local skin = import('/lua/ui/uiutil.lua').GetCurrentSkinName() or 'uef'
        local T = import('/scfa/modules/lua/ui/remaster/vector.lua').Palette(skin)
        Face(controls.vetTitle, 11.5, 'ff' .. T.soft)
        Face(controls.nextVet, 11.5, 'ffdfe8ea')
    end
    function SetLayout(layout)
        fafSetLayout(layout)
        ScfaLayoutUnitView()
    end
    local fafSetupUnitViewLayout = SetupUnitViewLayout
    function SetupUnitViewLayout(mapGroup, orderControl)
        fafSetupUnitViewLayout(mapGroup, orderControl)
        ScfaLayoutUnitView()
    end
end

-- The compact rollover also follows selections without a mouse. The wheel
-- has its own explicit Info button. Outside it, FAF owns the frame as usual.
if rawget(_G, 'Touch_Screen') and Touch_Screen() then
    local mode = import('/scfa/modules/lua/ui/griff/griffmode.lua')
    local originalCreate = CreateUI
    function CreateUI()
        originalCreate()
        local bg = controls.bg
        local update = bg and bg.OnFrame
        if update then
            bg.OnFrame = function(self, delta)
                if mode.running then
                    if self:GetAlpha() > 0 then
                        self:SetAlpha(0, true)
                    end
                else
                    return update(self, delta)
                end
            end
        end
    end
end
