
-- Remastered UI look (Options > Interface): a button's hotkey label as the design's key cap: a dark cap with cut corners at the button's bottom right, edged in the key's colour, the key in
-- bold, drawn by the engine at the cap's size on the screen. Without the option, FAF's label as before.
do
    local OldAddLabel = addLabel
    function addLabel(control, parent, key)
        OldAddLabel(control, parent, key)
        local bg, text = control.hotbuildKeyBg, control.hotbuildKeyText
        local ok, Remaster = pcall(import, '/scfa/modules/lua/ui/remaster/remaster.lua')
        if not bg or not text or not ok or not Remaster.Enabled() or not rawget(_G, 'ScfaUi_Svg') then
            return
        end
        -- the design's sizes are screen pixels at UI scale 1.25, so a layout unit is 1.25 of them; the cap is 20 tall
        -- with a 15 pixel key, large enough to read on a unit's picture
        local label = tostring(key.key or '')
        local H, size = 20, 15
        local w = math.max(H, 9 + string.len(label) * 9.4)
        local scale = LayoutHelpers.GetPixelScaleFactor()
        local pw, ph = math.floor(w / 1.25 * scale + 0.5), math.floor(H / 1.25 * scale + 0.5)
        local colour = string.sub(string.lower(tostring(key.colour or 'fff2f7f8')), -6)
        local unit = 1.25 / scale -- design pixels per screen pixel
        local function N(v) return string.format('%.3f', v) end
        local c = 4
        local d = 'M' .. N(c) .. ' 0.5H' .. N(w - c) .. 'L' .. N(w - 0.5) .. ' ' .. N(c) .. 'V' .. N(H - c) .. 'L' ..
            N(w - c) .. ' ' .. N(H - 0.5) .. 'H' .. N(c) .. 'L0.5 ' .. N(H - c) .. 'V' .. N(c) .. 'Z'
        local svg = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="' .. N(-unit) .. ' ' .. N(-unit) .. ' ' ..
            N(w + 2 * unit) .. ' ' .. N(H + 2 * unit) .. '"><path d="' .. d .. '" fill="#07090b" fill-opacity=".94" ' ..
            'stroke="#' .. colour .. '" stroke-opacity=".6" stroke-width="1"/></svg>'
        local picture = ScfaUi_Svg(pw + 2, ph + 2, { svg })
        if not picture then
            return
        end
        bg:SetTexture(picture)
        LayoutHelpers.SetDimensions(bg, w / 1.25, H / 1.25)
        LayoutHelpers.AtRightBottomIn(bg, parent, -1 / 1.25, -1 / 1.25)
        text:SetFont(import('/scfa/modules/lua/ui/remaster/remaster.lua').BoldFont(), size / 1.25)
        LayoutHelpers.AtCenterIn(text, bg, 0, 0)
    end
end
