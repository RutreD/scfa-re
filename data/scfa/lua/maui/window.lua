-- Engine hook (data/scfa, appended to FAF's /lua/maui/window.lua): each window, the chat's, its options', the
-- minimap's, is one the player opened, which no piece of the touch scheme Griff's may cover (issue #480,
-- /scfa/modules/lua/ui/griff/opened.lua): its own box, where its title and its borders for a resize lie. A window may
-- stay open the whole game, so Griff's rail moves beside one; not beside the chat's, which closes by itself, as the rail
-- would move back under a finger.
--
-- FAF saves a window's place in pixels. Where the engine enlarges the interface (uiscale.lua, issue #1113) a window
-- counts in units instead: its place is saved in pixels all the same, so FAF's own game and older builds read it too.
do
    local function PixelsPerUnit()
        return import('/scfa/modules/lua/ui/uiscale.lua').PixelsPerUnit()
    end

    --- Puts a window at a place in pixels, with a size in units.
    local function PutAt(window, left, top, width, height)
        local unit = window._pixelsPerUnit
        window.Left:Set(left / unit)
        window.Top:Set(top / unit)
        window.Right:Set(left / unit + width)
        window.Bottom:Set(top / unit + height)
    end

    --- The interface has another size: an open window stays where it is on the screen, and grows or shrinks there.
    local function KeepPlace(window)
        local was, now = window._pixelsPerUnit, PixelsPerUnit()
        if was ~= now and not IsDestroyed(window) then
            window._pixelsPerUnit = now
            PutAt(window, window.Left() * was, window.Top() * was, window.Width(), window.Height())
        end
    end

    local fafSave = Window.SaveWindowLocation
    Window.SaveWindowLocation = function(self)
        fafSave(self)
        local unit = self._pixelsPerUnit or PixelsPerUnit()
        local Prefs = import('/lua/user/prefs.lua')
        local place = unit ~= 1 and self._pref and Prefs.GetFromCurrentProfile(self._pref)
        if place then
            for _, edge in {'left', 'top', 'right', 'bottom'} do
                place[edge] = place[edge] * unit
            end
            Prefs.SetToCurrentProfile(self._pref, place)
        end
    end

    local fafInit = Window.__init
    Window.__init = function(self, ...)
        fafInit(self, unpack(arg))
        local unit = PixelsPerUnit()
        self._pixelsPerUnit = unit
        local place = unit ~= 1 and arg[8] and import('/lua/user/prefs.lua').GetFromCurrentProfile(arg[8])
        if place and place.left and place.top then
            local parent = arg[1]
            local width = place.width or (place.right - place.left) / unit
            local height = place.height or (place.bottom - place.top) / unit
            -- inside its parent, as FAF puts it: the place can come from a larger window
            PutAt(self, math.max(parent.Left(), math.min(place.left / unit, parent.Right() - width)) * unit,
                math.max(parent.Top(), math.min(place.top / unit, parent.Bottom() - height)) * unit, width, height)
        end
        -- FAF moves the window into its parent and saves the place whenever that one's size changes, which it also does
        -- with the interface's size.
        for _, side in {'Width', 'Height'} do
            local size = arg[1][side]
            local fafOnDirty = size.OnDirty
            size.OnDirty = function(var)
                KeepPlace(self)
                if fafOnDirty then
                    fafOnDirty(var)
                end
            end
        end
        if (rawget(_G, 'Touch_Screen') and Touch_Screen()) or (rawget(_G, 'Griff_Wanted') and Griff_Wanted()) then
            -- The name of its place in the prefs: chat_window_v2 in FAF now, chat_window before.
            local pref = string.lower(tostring(arg[8]))
            local chat = string.find(pref, '^chat_window') ~= nil
            local minimap = string.find(pref, 'minimap') ~= nil
            import('/scfa/modules/lua/ui/griff/opened.lua').Add(self, false, not chat, minimap)
            -- A finger on its title or a border takes it along at once, up and down too (src/moho/ui/TouchMenus.cpp).
            for _, name in {'TitleGroup', 'tl', 'tm', 'tr', 'ml', 'mr', 'bl', 'bm', 'br'} do
                if self[name] then
                    self[name].TouchHandle = true
                end
            end
        end
    end
end
